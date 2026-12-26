// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_DEVICE_BROWSER_HPP
#define LINA_UI_DEVICE_BROWSER_HPP

#include "lina/bridge/playback.hpp"
#include "lina/engine/plugin_catalog.hpp"
#include "lina/engine/plugin_scanner.hpp"
#include "lina/model/track.hpp"

#include <QAbstractListModel>
#include <QString>
#include <QtQmlIntegration/qqmlintegration.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lina::ui {

/// A device that can be added to a track.
struct DeviceOffer {
  /// What is added: a device without an identity.
  model::Device device;
  QString name;
  QString vendor;
  /// What kind of thing it is, as shown: a plugin's format, or "Built-in".
  QString format;

  friend bool operator==(const DeviceOffer &, const DeviceOffer &) = default;
};

/// Where the browser's devices come from: installed plugins (PluginOffers)
/// and LINA's own devices (BuiltInOffers).
class DeviceOfferSource {
public:
  DeviceOfferSource() = default;
  DeviceOfferSource(const DeviceOfferSource &) = delete;
  DeviceOfferSource &operator=(const DeviceOfferSource &) = delete;
  DeviceOfferSource(DeviceOfferSource &&) = delete;
  DeviceOfferSource &operator=(DeviceOfferSource &&) = delete;
  virtual ~DeviceOfferSource() = default;

  [[nodiscard]] virtual std::vector<DeviceOffer> offers() const = 0;
};

/// The plugins a scan found.
class PluginOffers final : public DeviceOfferSource {
public:
  void setCatalog(const engine::PluginCatalog &catalog);
  [[nodiscard]] std::vector<DeviceOffer> offers() const override {
    return offers_;
  }

private:
  std::vector<DeviceOffer> offers_;
};

/// LINA's own devices, which are there without a scan.
class BuiltInOffers final : public DeviceOfferSource {
public:
  explicit BuiltInOffers(const bridge::Playback &playback)
      : playback_(&playback) {}
  [[nodiscard]] std::vector<DeviceOffer> offers() const override;

private:
  const bridge::Playback *playback_;
};

/// Looks for plugins without holding up the interface. The application gives
/// the browser one; it reports back through DeviceBrowser's scan slots, on
/// the main thread.
class PluginScans {
public:
  PluginScans() = default;
  PluginScans(const PluginScans &) = delete;
  PluginScans &operator=(const PluginScans &) = delete;
  PluginScans(PluginScans &&) = delete;
  PluginScans &operator=(PluginScans &&) = delete;
  virtual ~PluginScans() = default;

  /// Does nothing while a scan runs.
  virtual void start(const engine::ScanRequest &request) = 0;
  /// Ends the scan that runs early; what it found so far is kept.
  virtual void cancel() = 0;
};

/// The device browser: every device that can be added, instruments first,
/// then audio effects, then the plugins that failed their scan with the
/// reason (docs/design/15-plugin-hosting.md, "Scanning", 4), narrowed by a
/// search. It also starts and cancels scans and says how far one has got.
class DeviceBrowser final : public QAbstractListModel {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
  /// Narrows the list to the entries whose name, maker or format match.
  Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged FINAL)
  /// The entry the keys act on, or -1. A list that a scan renews keeps it on
  /// the same plugin, and on none when that plugin is gone; a search starts
  /// at the first entry.
  Q_PROPERTY(int currentRow READ currentRow WRITE setCurrentRow NOTIFY
                 currentRowChanged FINAL)
  Q_PROPERTY(bool scanning READ scanning NOTIFY scanChanged FINAL)
  /// How the scan stands, or what the last one found.
  Q_PROPERTY(QString scanText READ scanText NOTIFY scanChanged FINAL)

public:
  static constexpr int NameRole = Qt::UserRole + 1;
  static constexpr int VendorRole = Qt::UserRole + 2;
  static constexpr int FormatRole = Qt::UserRole + 3;
  /// "Instruments", "Audio Effects" or "Failed", translated.
  static constexpr int SectionRole = Qt::UserRole + 4;
  /// Why a plugin failed; empty for one that can be added.
  static constexpr int ReasonRole = Qt::UserRole + 5;

  explicit DeviceBrowser(QObject *parent = nullptr);

  /// Adds a source of devices, which must outlive the browser.
  void addSource(const DeviceOfferSource &source);
  void setCatalog(const engine::PluginCatalog &catalog);
  /// Asks the sources again.
  void refresh();

  /// The device of a row, or null for a failed plugin and past the end.
  [[nodiscard]] const DeviceOffer *offerAt(int row) const;

  [[nodiscard]] QString query() const { return query_; }
  void setQuery(const QString &query);
  [[nodiscard]] int count() const { return static_cast<int>(rows_.size()); }

  [[nodiscard]] int currentRow() const { return currentRow_; }
  void setCurrentRow(int row);
  /// To the next entry (1) or the one before (-1), held at the ends.
  Q_INVOKABLE void step(int steps);

  // --- Scanning ---

  /// `scans` must outlive the browser. Without one nothing can be scanned.
  void setScans(PluginScans *scans);
  [[nodiscard]] bool canScan() const { return scans_ != nullptr; }
  [[nodiscard]] bool scanning() const { return scanning_; }
  [[nodiscard]] QString scanText() const;
  [[nodiscard]] int failedCount() const {
    return static_cast<int>(failed_.size());
  }
  /// Does nothing while a scan runs, or without anything to scan with.
  void scan(const engine::ScanRequest &request);
  void cancelScan();
  /// What the scans report, in this order.
  void scanStarted();
  void scanProgressed(const engine::ScanProgress &progress);
  void scanEnded(const engine::PluginCatalog &catalog);

  [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
  [[nodiscard]] QVariant data(const QModelIndex &index,
                              int role = Qt::DisplayRole) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

Q_SIGNALS:
  void countChanged();
  void queryChanged();
  /// Also after the list was renewed, for a view that lost its place.
  void currentRowChanged();
  void scanChanged();

private:
  /// A row of the list: an offer, or past them a failed plugin.
  struct Row {
    bool failed{false};
    std::size_t index{0};
  };
  void readOffers();
  /// What tells an entry from every other, whatever else a scan finds.
  struct Identity {
    bool failed{false};
    std::string format;
    std::string identifier;
    friend bool operator==(const Identity &, const Identity &) = default;
  };
  [[nodiscard]] Identity identityOf(const Row &row) const;
  /// Makes the list anew, with `current` as its current entry if it is there;
  /// a list that was empty starts at its first.
  void rebuild(const std::optional<Identity> &current);
  [[nodiscard]] std::optional<Identity> currentIdentity() const;

  PluginOffers plugins_;
  std::vector<const DeviceOfferSource *> sources_;
  std::vector<DeviceOffer> offers_;
  std::vector<engine::FailedPlugin> failed_;
  std::vector<Row> rows_;
  int currentRow_{-1};
  QString query_;
  PluginScans *scans_{nullptr};
  bool scanning_{false};
  /// The cancelled scan is still ending the plugin it was examining.
  bool stopping_{false};
  engine::ScanProgress progress_;
};

} // namespace lina::ui

#endif // LINA_UI_DEVICE_BROWSER_HPP
