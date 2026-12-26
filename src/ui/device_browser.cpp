// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/device_browser.hpp"

#include "lina/ui/command_palette.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <utility>

namespace lina::ui {

namespace {

/// A bundle by its file name; an LV2 plugin by the whole URI.
QString shortName(const std::string &location) {
  if (location.starts_with('/')) {
    return QString::fromStdString(
        std::filesystem::path(location).filename().string());
  }
  return QString::fromStdString(location);
}

bool isInstrument(const DeviceOffer &offer) {
  return offer.device.role == model::DeviceRole::Instrument;
}

} // namespace

void PluginOffers::setCatalog(const engine::PluginCatalog &catalog) {
  offers_.clear();
  for (const engine::PluginInfo &plugin : catalog.plugins) {
    // The engine plays the first of those with the same identity.
    if (catalog.find(plugin.descriptor) != &plugin) {
      continue;
    }
    model::Device device;
    device.role = plugin.role;
    device.plugin = plugin.descriptor;
    offers_.push_back({
        .device = std::move(device),
        .name = QString::fromStdString(plugin.descriptor.name),
        .vendor = QString::fromStdString(plugin.descriptor.vendor),
        .format = QString::fromStdString(plugin.descriptor.format),
    });
  }
}

std::vector<DeviceOffer> BuiltInOffers::offers() const {
  std::vector<DeviceOffer> offers;
  for (engine::BuiltInDevice &each : playback_->builtInDevices()) {
    model::Device device;
    device.role = each.role;
    device.plugin = std::move(each.descriptor);
    const QString name = QString::fromStdString(device.plugin.name);
    const QString vendor = QString::fromStdString(device.plugin.vendor);
    offers.push_back({
        .device = std::move(device),
        .name = name,
        .vendor = vendor,
        .format = DeviceBrowser::tr("Built-in"),
    });
  }
  return offers;
}

DeviceBrowser::DeviceBrowser(QObject *parent)
    : QAbstractListModel(parent), sources_{&plugins_} {}

void DeviceBrowser::addSource(const DeviceOfferSource &source) {
  sources_.push_back(&source);
  refresh();
}

void DeviceBrowser::setCatalog(const engine::PluginCatalog &catalog) {
  const auto current = currentIdentity();
  plugins_.setCatalog(catalog);
  failed_ = catalog.failed;
  readOffers();
  rebuild(current);
  Q_EMIT scanChanged();
}

void DeviceBrowser::refresh() {
  const auto current = currentIdentity();
  readOffers();
  rebuild(current);
}

void DeviceBrowser::readOffers() {
  offers_.clear();
  for (const DeviceOfferSource *source : sources_) {
    std::ranges::copy(source->offers(), std::back_inserter(offers_));
  }
  std::ranges::stable_sort(
      offers_, [](const DeviceOffer &a, const DeviceOffer &b) {
        if (isInstrument(a) != isInstrument(b)) {
          return isInstrument(a);
        }
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
      });
}

DeviceBrowser::Identity DeviceBrowser::identityOf(const Row &row) const {
  if (row.failed) {
    const engine::FailedPlugin &plugin = failed_.at(row.index);
    return {
        .failed = true,
        .format = plugin.format,
        .identifier = plugin.location,
    };
  }
  const model::PluginDescriptor &plugin = offers_.at(row.index).device.plugin;
  return {
      .failed = false,
      .format = plugin.format,
      .identifier = plugin.identifier,
  };
}

std::optional<DeviceBrowser::Identity> DeviceBrowser::currentIdentity() const {
  return currentRow_ < 0
             ? std::nullopt
             : std::optional(
                   identityOf(rows_.at(static_cast<std::size_t>(currentRow_))));
}

void DeviceBrowser::rebuild(const std::optional<Identity> &current) {
  const int before = count();
  beginResetModel();
  rows_.clear();
  const auto matches = [this](const QStringList &texts) {
    return matchScore(texts.join(QLatin1Char(' ')), query_).has_value();
  };
  for (std::size_t index = 0; index < offers_.size(); ++index) {
    const DeviceOffer &offer = offers_.at(index);
    if (matches({offer.name, offer.vendor, offer.format})) {
      rows_.push_back({.failed = false, .index = index});
    }
  }
  for (std::size_t index = 0; index < failed_.size(); ++index) {
    const engine::FailedPlugin &plugin = failed_.at(index);
    if (matches({
            shortName(plugin.location),
            QString::fromStdString(plugin.format),
        })) {
      rows_.push_back({.failed = true, .index = index});
    }
  }
  const auto same = std::ranges::find_if(rows_, [&](const Row &row) {
    return current && identityOf(row) == *current;
  });
  if (same != rows_.end()) {
    currentRow_ = static_cast<int>(same - rows_.begin());
  } else {
    currentRow_ = before == 0 && !rows_.empty() ? 0 : -1;
  }
  endResetModel();
  if (count() != before) {
    Q_EMIT countChanged();
  }
  Q_EMIT currentRowChanged();
}

void DeviceBrowser::setCurrentRow(int row) {
  if (row != currentRow_ && row >= 0 && row < count()) {
    currentRow_ = row;
    Q_EMIT currentRowChanged();
  }
}

void DeviceBrowser::step(int steps) {
  if (count() > 0) {
    setCurrentRow(std::clamp(currentRow_ + steps, 0, count() - 1));
  }
}

const DeviceOffer *DeviceBrowser::offerAt(int row) const {
  if (row < 0 || row >= count()) {
    return nullptr;
  }
  const Row &found = rows_.at(static_cast<std::size_t>(row));
  return found.failed ? nullptr : &offers_.at(found.index);
}

void DeviceBrowser::setQuery(const QString &query) {
  if (query != query_) {
    query_ = query;
    rebuild(std::nullopt);
    setCurrentRow(0);
    Q_EMIT queryChanged();
  }
}

// --- Scanning ---

void DeviceBrowser::setScans(PluginScans *scans) {
  scans_ = scans;
  Q_EMIT scanChanged();
}

void DeviceBrowser::scan(const engine::ScanRequest &request) {
  if (scans_ != nullptr && !scanning_) {
    scans_->start(request);
  }
}

void DeviceBrowser::cancelScan() {
  if (scans_ != nullptr && scanning_ && !stopping_) {
    stopping_ = true;
    scans_->cancel();
    Q_EMIT scanChanged();
  }
}

void DeviceBrowser::scanStarted() {
  scanning_ = true;
  stopping_ = false;
  progress_ = {};
  Q_EMIT scanChanged();
}

void DeviceBrowser::scanProgressed(const engine::ScanProgress &progress) {
  progress_ = progress;
  Q_EMIT scanChanged();
}

void DeviceBrowser::scanEnded(const engine::PluginCatalog &catalog) {
  scanning_ = false;
  stopping_ = false;
  setCatalog(catalog);
}

QString DeviceBrowser::scanText() const {
  if (stopping_) {
    return tr("Stopping the scan…");
  }
  if (scanning_) {
    return progress_.total == 0 ? tr("Looking for plugins…")
                                : tr("Scanning %1 of %2: %3")
                                      .arg(progress_.done)
                                      .arg(progress_.total)
                                      .arg(shortName(progress_.current));
  }
  const auto found = plugins_.offers().size();
  return failed_.empty() ? tr("Plugins found: %1").arg(found)
                         : tr("Plugins found: %1, failed: %2")
                               .arg(found)
                               .arg(failedCount());
}

// --- The list ---

int DeviceBrowser::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : count();
}

QVariant DeviceBrowser::data(const QModelIndex &index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const Row &row = rows_.at(static_cast<std::size_t>(index.row()));
  if (row.failed) {
    const engine::FailedPlugin &plugin = failed_.at(row.index);
    switch (role) {
    case Qt::DisplayRole:
    case NameRole:
      return shortName(plugin.location);
    case VendorRole:
      return QString();
    case FormatRole:
      return QString::fromStdString(plugin.format);
    case SectionRole:
      return tr("Failed");
    case ReasonRole:
      return QString::fromStdString(plugin.reason);
    default:
      return {};
    }
  }
  const DeviceOffer &offer = offers_.at(row.index);
  switch (role) {
  case Qt::DisplayRole:
  case NameRole:
    return offer.name;
  case VendorRole:
    return offer.vendor;
  case FormatRole:
    return offer.format;
  case SectionRole:
    return isInstrument(offer) ? tr("Instruments") : tr("Audio Effects");
  case ReasonRole:
    return QString();
  default:
    return {};
  }
}

QHash<int, QByteArray> DeviceBrowser::roleNames() const {
  return {
      {NameRole, "name"},       {VendorRole, "vendor"}, {FormatRole, "format"},
      {SectionRole, "section"}, {ReasonRole, "reason"},
  };
}

} // namespace lina::ui
