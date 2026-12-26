// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/device_chain_controller.hpp"

#include "lina/ui/device_parameters.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/object_ids.hpp"
#include "lina/ui/track_list_model.hpp"
#include "lina/ui/track_selection.hpp"

#include <QVariantMap>

#include <algorithm>
#include <utility>

namespace lina::ui {

namespace {

bool isInstrument(const model::Device &device) {
  return device.role == model::DeviceRole::Instrument;
}

bool hasInstrument(const model::Track &track) {
  return !track.devices.empty() && isInstrument(track.devices.front());
}

QString nameOf(const model::Device &device) {
  return QString::fromStdString(device.plugin.name);
}

QString problemText(const engine::DeviceProblem &problem) {
  const QString name = QString::fromStdString(problem.plugin.name);
  const QString why = QString::fromStdString(problem.message);
  switch (problem.kind) {
  case engine::DeviceProblemKind::NotLoaded:
    return DeviceChainController::tr(
               "%1 could not be loaded (%2). Sound passes through unchanged.")
        .arg(name, why);
  case engine::DeviceProblemKind::StateNotRestored:
    return DeviceChainController::tr(
               "The saved state of %1 could not be restored (%2). It is kept "
               "in the project.")
        .arg(name, why);
  case engine::DeviceProblemKind::Faulted:
    return DeviceChainController::tr(
               "%1 failed and was started again: %2. Change a setting to "
               "clear this message; if it comes back, undo what you changed "
               "last or bypass the device.")
        .arg(name, why);
  default:
    break;
  }
  if (problem.plugin.format == model::builtInFormat) {
    return DeviceChainController::tr(
               "%1 cannot be played (%2). Sound passes through unchanged, and "
               "its settings are kept. A newer version of LINA may play it.")
        .arg(name, why.isEmpty()
                       ? DeviceChainController::tr(
                             "this version of LINA does not know this device")
                       : why);
  }
  const QString full =
      problem.plugin.vendor.empty()
          ? name
          : DeviceChainController::tr("%1 by %2")
                .arg(name, QString::fromStdString(problem.plugin.vendor));
  return DeviceChainController::tr(
             "Missing: %1 is not installed. Sound passes through unchanged, "
             "and its settings are kept.")
      .arg(full);
}

} // namespace

std::size_t endFor(const model::Device &device, const model::Track &track) {
  return isInstrument(device) ? 0 : track.devices.size();
}

bool accepts(const model::Track &track, const model::Device &device) {
  return !isInstrument(device) ||
         (track.kind == model::TrackKind::Midi && !hasInstrument(track));
}

DeviceChainController::DeviceChainController(DocumentController &document,
                                             TrackSelection &selection,
                                             DeviceParameters &parameters,
                                             bridge::Playback &playback,
                                             QObject *parent)
    : QAbstractListModel(parent), document_(&document), selection_(&selection),
      parameters_(&parameters), playback_(&playback) {
  connect(selection_, &TrackSelection::changed, this,
          &DeviceChainController::rebuild);
  connect(document_, &DocumentController::projectChanged, this,
          &DeviceChainController::follow);
  connect(parameters_, &DeviceParameters::changed, this,
          [this](model::DeviceId device) {
            if (const auto row = rowOf(device)) {
              refreshRow(*row);
            }
          });
}

const model::Track *DeviceChainController::track() const {
  return selection_->selected();
}

QString DeviceChainController::trackName() const {
  const model::Track *found = track();
  return found == nullptr ? QString() : QString::fromStdString(found->name);
}

QString DeviceChainController::trackProblem() const {
  const model::Track *found = track();
  return found == nullptr ? QString() : ui::trackProblem(*found);
}

const model::Device *DeviceChainController::deviceAt(int row) const {
  if (row < 0 || row >= count()) {
    return nullptr;
  }
  return model::findDevice(document_->project(),
                           rows_.at(static_cast<std::size_t>(row)).device)
      .device;
}

std::optional<int> DeviceChainController::rowOf(model::DeviceId device) const {
  const auto found = std::ranges::find(rows_, device, &Row::device);
  return found == rows_.end()
             ? std::nullopt
             : std::optional(static_cast<int>(found - rows_.begin()));
}

// --- Following the document and the engine ---

DeviceChainController::Row
DeviceChainController::read(model::DeviceId device) const {
  Row row{
      .device = device,
      .problem = {},
      .parameters = {},
      .hasEditor = playback_->deviceHasEditor(device),
      .editorOpen = playback_->isEditorOpen(device),
  };
  const auto problem =
      std::ranges::find(problems_, device, &engine::DeviceProblem::device);
  if (problem != problems_.end()) {
    row.problem = problemText(*problem);
  }
  for (const engine::DeviceParameter &parameter : parameters_->of(device)) {
    row.parameters.append(QString::fromStdString(parameter.id));
  }
  return row;
}

void DeviceChainController::rebuild() {
  cancelMove();
  const int before = count();
  problems_ = playback_->deviceProblems();
  beginResetModel();
  rows_.clear();
  if (const model::Track *found = track()) {
    for (const model::Device &device : found->devices) {
      rows_.push_back(read(device.id));
    }
  }
  endResetModel();
  current_ = rows_.empty() ? model::DeviceId{} : rows_.front().device;
  Q_EMIT trackChanged();
  if (count() != before) {
    Q_EMIT countChanged();
  }
  Q_EMIT currentChanged();
}

void DeviceChainController::follow(const model::ChangeSet &changes) {
  const model::Track *found = track();
  if (found == nullptr) {
    return;
  }
  problems_ = playback_->deviceProblems();
  followStructure();
  for (const model::Change &change : changes.changes()) {
    if (change.object.kind == model::ObjectKind::Device) {
      if (const auto row = rowOf(model::DeviceId{change.object.id})) {
        refreshRow(*row);
        const QModelIndex at = index(*row);
        Q_EMIT dataChanged(at, at, {BypassedRole});
      }
    }
  }
  Q_EMIT trackChanged();
}

void DeviceChainController::followStructure() {
  const std::vector<model::Device> &wanted = track()->devices;
  const int before = count();
  const int currentBefore = currentRow();
  // Rows stay for as long as their device does, so that a panel keeps its
  // scroll and the keys.
  for (int row = count() - 1; row >= 0; --row) {
    const model::DeviceId device =
        rows_.at(static_cast<std::size_t>(row)).device;
    if (std::ranges::find(wanted, device, &model::Device::id) == wanted.end()) {
      beginRemoveRows({}, row, row);
      rows_.erase(rows_.begin() + row);
      endRemoveRows();
    }
  }
  for (int row = 0; std::cmp_less(row, wanted.size()); ++row) {
    const model::DeviceId device = wanted.at(static_cast<std::size_t>(row)).id;
    const std::optional<int> from = rowOf(device);
    if (!from) {
      beginInsertRows({}, row, row);
      rows_.insert(rows_.begin() + row, read(device));
      endInsertRows();
    } else if (*from != row) {
      // Everything before `row` is in place, so it comes from behind.
      beginMoveRows({}, *from, *from, {}, row);
      std::rotate(rows_.begin() + row, rows_.begin() + *from,
                  rows_.begin() + *from + 1);
      endMoveRows();
    }
  }
  if (dragging() && !rowOf(dragged_)) {
    cancelMove();
  }
  if (!rowOf(current_)) {
    // The one that took its place, or the first of a chain that was empty.
    const int row = std::min(std::max(currentBefore, 0), count() - 1);
    makeCurrent(row < 0 ? model::DeviceId{}
                        : rows_.at(static_cast<std::size_t>(row)).device);
  }
  if (currentRow() != currentBefore) {
    Q_EMIT currentChanged();
  }
  if (count() != before) {
    Q_EMIT countChanged();
  }
}

void DeviceChainController::refreshRow(int row) {
  Row &shown = rows_.at(static_cast<std::size_t>(row));
  Row now = read(shown.device);
  QList<int> roles;
  if (now.problem != shown.problem) {
    roles << ProblemRole;
  }
  if (now.parameters != shown.parameters) {
    roles << ParametersRole;
  }
  if (now.hasEditor != shown.hasEditor) {
    roles << HasEditorRole;
  }
  if (now.editorOpen != shown.editorOpen) {
    roles << EditorOpenRole;
  }
  if (!roles.isEmpty()) {
    shown = std::move(now);
    const QModelIndex at = index(row);
    Q_EMIT dataChanged(at, at, roles);
  }
}

void DeviceChainController::poll() {
  problems_ = playback_->deviceProblems();
  for (int row = 0; row < count(); ++row) {
    refreshRow(row);
  }
}

// --- The current device ---

int DeviceChainController::currentRow() const {
  return rowOf(current_).value_or(-1);
}

void DeviceChainController::makeCurrent(model::DeviceId device) {
  if (device != current_) {
    current_ = device;
    Q_EMIT currentChanged();
  }
}

void DeviceChainController::setCurrentRow(int row) {
  if (row >= 0 && row < count()) {
    makeCurrent(rows_.at(static_cast<std::size_t>(row)).device);
  }
}

void DeviceChainController::stepCurrent(int steps) {
  if (count() > 0) {
    setCurrentRow(std::clamp(currentRow() + steps, 0, count() - 1));
  }
}

// --- Editing ---

void DeviceChainController::refuse(const QString &reason) {
  document_->notify(reason, false);
}

bool DeviceChainController::add(const model::Device &device) {
  const model::Track *found = track();
  if (found == nullptr) {
    refuse(tr("Select a track first; the device goes into its chain."));
    return false;
  }
  const model::TrackId id = found->id;
  std::vector<model::Command> commands;
  std::size_t index = 0;
  QString name = tr("Add %1").arg(nameOf(device));
  if (isInstrument(device)) {
    if (found->kind != model::TrackKind::Midi) {
      refuse(tr("%1 is an instrument, which only a MIDI track can hold. "
                "Select or add a MIDI track.")
                 .arg(nameOf(device)));
      return false;
    }
    if (hasInstrument(*found)) {
      commands.emplace_back(model::RemoveDevice{found->devices.front().id});
      name = tr("Replace Instrument");
    }
  } else {
    index =
        static_cast<std::size_t>(currentRow() < 0 ? count() : currentRow() + 1);
  }
  commands.emplace_back(
      model::AddDevice{.track = id, .device = device, .index = index});
  if (!document_->perform(name, commands)) {
    return false;
  }
  setCurrentRow(static_cast<int>(index));
  return true;
}

void DeviceChainController::remove(int row) {
  if (const model::Device *device = deviceAt(row)) {
    document_->perform(tr("Remove %1").arg(nameOf(*device)),
                       model::RemoveDevice{device->id});
  }
}

model::Device DeviceChainController::copyOfDevice(model::DeviceId device) {
  document_->flushPluginChanges();
  model::Device copy = *model::findDevice(document_->project(), device).device;
  copy.id = {};
  return copy;
}

void DeviceChainController::duplicate(int row) {
  const model::Device *device = deviceAt(row);
  if (device == nullptr) {
    return;
  }
  if (isInstrument(*device)) {
    refuse(tr("A track has one instrument. Copy %1 to another MIDI track "
              "instead.")
               .arg(nameOf(*device)));
    return;
  }
  const QString name = tr("Duplicate %1").arg(nameOf(*device));
  const auto index = static_cast<std::size_t>(row) + 1;
  if (document_->perform(name, model::AddDevice{
                                   .track = track()->id,
                                   .device = copyOfDevice(device->id),
                                   .index = index,
                               })) {
    setCurrentRow(row + 1);
  }
}

void DeviceChainController::toggleBypass(int row) {
  if (const model::Device *device = deviceAt(row)) {
    const bool bypass = !device->bypassed;
    document_->perform(
        (bypass ? tr("Bypass %1") : tr("Turn On %1")).arg(nameOf(*device)),
        model::SetDeviceProperty{
            .device = device->id,
            .property = model::BypassedValue{bypass},
        });
  }
}

void DeviceChainController::moveTo(int row, int to) {
  const model::Device *device = deviceAt(row);
  if (device == nullptr || isInstrument(*device)) {
    return;
  }
  to = std::clamp(to, hasInstrument(*track()) ? 1 : 0, count() - 1);
  if (to != row) {
    document_->perform(tr("Move %1").arg(nameOf(*device)),
                       model::MoveDevice{
                           .device = device->id,
                           .track = track()->id,
                           .index = static_cast<std::size_t>(to),
                       });
  }
}

QVariantList DeviceChainController::targetsFor(int row) const {
  QVariantList targets;
  const model::Device *device = deviceAt(row);
  if (device == nullptr) {
    return targets;
  }
  for (const model::Track *each : columnsOf(document_->project())) {
    if (each->id != selection_->track() && accepts(*each, *device)) {
      targets.append(QVariantMap{
          {QStringLiteral("trackId"), idText(each->id)},
          {QStringLiteral("name"), QString::fromStdString(each->name)},
      });
    }
  }
  return targets;
}

QString DeviceChainController::targetBeside(int row, int direction) const {
  const model::Device *device = deviceAt(row);
  if (device == nullptr) {
    return {};
  }
  const auto columns = columnsOf(document_->project());
  auto at = std::ranges::find(columns, selection_->track(), &model::Track::id) -
            columns.begin();
  for (at += direction; at >= 0 && std::cmp_less(at, columns.size());
       at += direction) {
    const model::Track &each = *columns.at(static_cast<std::size_t>(at));
    if (accepts(each, *device)) {
      return idText(each.id);
    }
  }
  return {};
}

void DeviceChainController::moveToTrack(int row, const QString &track) {
  const model::Device *device = deviceAt(row);
  const model::Track *target =
      model::findTrack(document_->project(), idFrom<model::TrackId>(track));
  if (device == nullptr || target == nullptr ||
      target->id == selection_->track() || !accepts(*target, *device)) {
    return;
  }
  const model::DeviceId moved = device->id;
  const model::TrackId to = target->id;
  if (document_->perform(tr("Move %1").arg(nameOf(*device)),
                         model::MoveDevice{
                             .device = moved,
                             .track = to,
                             .index = endFor(*device, *target),
                         })) {
    selection_->select(to);
    makeCurrent(moved);
  }
}

void DeviceChainController::copyToTrack(int row, const QString &track) {
  const model::Device *device = deviceAt(row);
  const model::Track *target =
      model::findTrack(document_->project(), idFrom<model::TrackId>(track));
  if (device == nullptr || target == nullptr || !accepts(*target, *device)) {
    return;
  }
  const model::AddDevice command{
      .track = target->id,
      .device = copyOfDevice(device->id),
      .index = endFor(*device, *target),
  };
  document_->perform(tr("Copy %1").arg(nameOf(command.device)), command);
}

// --- Dragging ---

void DeviceChainController::beginMove(int row) {
  const model::Device *device = deviceAt(row);
  if (device == nullptr || isInstrument(*device)) {
    return;
  }
  setCurrentRow(row);
  dragged_ = device->id;
  dropRow_ = row;
  Q_EMIT draggingChanged();
}

void DeviceChainController::dragMove(int row) {
  if (!dragging()) {
    return;
  }
  row = std::clamp(row, hasInstrument(*track()) ? 1 : 0, count() - 1);
  if (row != dropRow_) {
    dropRow_ = row;
    Q_EMIT draggingChanged();
  }
}

void DeviceChainController::endMove() {
  if (dragging()) {
    const std::optional<int> from = rowOf(dragged_);
    const int to = dropRow_;
    cancelMove();
    moveTo(from.value_or(-1), to);
  }
}

void DeviceChainController::cancelMove() {
  if (dragging()) {
    dragged_ = {};
    dropRow_ = -1;
    Q_EMIT draggingChanged();
  }
}

// --- The plugin's own window ---

void DeviceChainController::toggleEditor(int row) {
  const model::Device *device = deviceAt(row);
  if (device == nullptr) {
    return;
  }
  if (playback_->isEditorOpen(device->id)) {
    playback_->closeEditor(device->id);
  } else {
    const QString title = tr("%1 – %2").arg(trackName(), nameOf(*device));
    if (const auto opened =
            playback_->openEditor(device->id, title.toStdString());
        !opened) {
      refuse(tr("The window of %1 could not be opened (%2). Its parameters "
                "are shown in the device chain.")
                 .arg(nameOf(*device), QString::fromStdString(opened.error())));
    }
  }
  refreshRow(row);
}

// --- The list ---

int DeviceChainController::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : count();
}

QVariant DeviceChainController::data(const QModelIndex &index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const Row &row = rows_.at(static_cast<std::size_t>(index.row()));
  const model::Device *device = deviceAt(index.row());
  if (device == nullptr) {
    return {};
  }
  switch (role) {
  case DeviceIdRole:
    return idText(row.device);
  case Qt::DisplayRole:
  case NameRole:
    return nameOf(*device);
  case VendorRole:
    return QString::fromStdString(device->plugin.vendor);
  case KindTextRole:
    return isInstrument(*device) ? tr("Instrument") : tr("Audio effect");
  case BypassedRole:
    return device->bypassed;
  case ProblemRole:
    return row.problem;
  case ParametersRole:
    return row.parameters;
  case HasEditorRole:
    return row.hasEditor;
  case EditorOpenRole:
    return row.editorOpen;
  default:
    return {};
  }
}

QHash<int, QByteArray> DeviceChainController::roleNames() const {
  return {
      {DeviceIdRole, "deviceId"},     {NameRole, "name"},
      {VendorRole, "vendor"},         {KindTextRole, "kindText"},
      {BypassedRole, "bypassed"},     {ProblemRole, "problem"},
      {ParametersRole, "parameters"}, {HasEditorRole, "hasEditor"},
      {EditorOpenRole, "editorOpen"},
  };
}

} // namespace lina::ui
