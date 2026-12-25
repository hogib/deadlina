// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/track_list_model.hpp"

#include "lina/model/project.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/track_selection.hpp"

#include <QColor>

#include <algorithm>
#include <iterator>

namespace lina::ui {

namespace {

bool isTrack(const model::Change &change) {
  return change.object.kind == model::ObjectKind::Track;
}

bool changesStructure(const model::ChangeSet &changes) {
  return std::ranges::any_of(changes.changes(), [](const model::Change &c) {
    if (c.object == model::projectRef) {
      return c.properties.contains(model::Property::TrackOrder) ||
             c.properties.contains(model::Property::ReturnOrder);
    }
    return isTrack(c) && c.kind != model::ChangeKind::Changed;
  });
}

bool contains(const std::vector<model::TrackId> &ids, model::TrackId id) {
  return std::ranges::find(ids, id) != ids.end();
}

QString kindName(model::TrackKind kind) {
  switch (kind) {
  case model::TrackKind::Midi:
    return QStringLiteral("midi");
  case model::TrackKind::Return:
    return QStringLiteral("return");
  case model::TrackKind::Master:
    return QStringLiteral("master");
  default:
    return QStringLiteral("audio");
  }
}

QString kindText(model::TrackKind kind) {
  switch (kind) {
  case model::TrackKind::Midi:
    return TrackListModel::tr("MIDI");
  case model::TrackKind::Return:
    return TrackListModel::tr("Return");
  case model::TrackKind::Master:
    return TrackListModel::tr("Master");
  default:
    return TrackListModel::tr("Audio");
  }
}

} // namespace

QString trackProblem(const model::Track &track) {
  const bool silent =
      track.kind == model::TrackKind::Midi &&
      (track.devices.empty() ||
       track.devices.front().role != model::DeviceRole::Instrument);
  return silent ? TrackListModel::tr("No instrument") : QString();
}

TrackListModel::TrackListModel(DocumentController &document, Scope scope,
                               QObject *parent)
    : QAbstractListModel(parent), document_(&document), scope_(scope),
      rows_(currentIds()) {
  connect(document_, &DocumentController::projectReset, this,
          &TrackListModel::rebuild);
  connect(document_, &DocumentController::projectChanged, this,
          &TrackListModel::follow);
}

std::vector<model::TrackId> TrackListModel::currentIds() const {
  std::vector<model::TrackId> ids;
  for (const model::Track *track : columnsOf(document_->project())) {
    const bool effects = track->kind == model::TrackKind::Return;
    const bool plain = !effects && track->kind != model::TrackKind::Master;
    if (scope_ == Scope::Columns ||
        (scope_ == Scope::Tracks ? plain : effects)) {
      ids.push_back(track->id);
    }
  }
  return ids;
}

model::TrackId TrackListModel::trackAt(int row) const {
  if (row < 0 || row >= count()) {
    return {};
  }
  return rows_.at(static_cast<std::size_t>(row));
}

void TrackListModel::rebuild() {
  const int before = count();
  beginResetModel();
  rows_ = currentIds();
  endResetModel();
  if (count() != before) {
    Q_EMIT countChanged();
  }
}

void TrackListModel::follow(const model::ChangeSet &changes) {
  const int before = count();
  if (changesStructure(changes)) {
    followStructure();
  }
  followData(changes);
  if (count() != before) {
    Q_EMIT countChanged();
  }
}

void TrackListModel::followStructure() {
  const std::vector<model::TrackId> wanted = currentIds();
  for (auto row = static_cast<int>(rows_.size()) - 1; row >= 0; --row) {
    if (!contains(wanted, rows_.at(static_cast<std::size_t>(row)))) {
      beginRemoveRows({}, row, row);
      rows_.erase(rows_.begin() + row);
      endRemoveRows();
    }
  }
  std::vector<model::TrackId> kept;
  std::ranges::copy_if(
      wanted, std::back_inserter(kept),
      [this](model::TrackId id) { return contains(rows_, id); });
  if (kept != rows_) {
    // A reorder: rare, and a reset is the honest signal for it.
    beginResetModel();
    rows_ = wanted;
    endResetModel();
    return;
  }
  for (std::size_t row = 0; row < wanted.size(); ++row) {
    if (row < rows_.size() && rows_.at(row) == wanted.at(row)) {
      continue;
    }
    const auto at = static_cast<int>(row);
    beginInsertRows({}, at, at);
    rows_.insert(rows_.begin() + at, wanted.at(row));
    endInsertRows();
  }
}

void TrackListModel::followData(const model::ChangeSet &changes) {
  // Devices that came, went or moved, on the track they are on or left.
  const auto chainChanged = [this](model::ObjectRef track) {
    const auto found = std::ranges::find(rows_, model::TrackId{track.id});
    if (track.kind == model::ObjectKind::Track && found != rows_.end()) {
      const QModelIndex at = index(static_cast<int>(found - rows_.begin()));
      Q_EMIT dataChanged(at, at, {ProblemRole});
    }
  };
  for (const model::Change &change : changes.changes()) {
    if (change.object.kind == model::ObjectKind::Device) {
      chainChanged(change.parent);
      if (change.previousParent != change.parent) {
        chainChanged(change.previousParent);
      }
      continue;
    }
    if (!isTrack(change) || change.kind != model::ChangeKind::Changed) {
      continue;
    }
    const auto found =
        std::ranges::find(rows_, model::TrackId{change.object.id});
    QList<int> roles;
    if (change.properties.contains(model::Property::Name)) {
      roles << NameRole << Qt::DisplayRole;
    }
    if (change.properties.contains(model::Property::Colour)) {
      roles << ColourRole;
    }
    if (change.properties.contains(model::Property::Mute)) {
      roles << MutedRole;
    }
    if (change.properties.contains(model::Property::Solo)) {
      roles << SoloedRole;
    }
    // A track outside the scope is not a row.
    if (found != rows_.end() && !roles.isEmpty()) {
      const QModelIndex at = index(static_cast<int>(found - rows_.begin()));
      Q_EMIT dataChanged(at, at, roles);
    }
  }
}

int TrackListModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : count();
}

QVariant TrackListModel::data(const QModelIndex &index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const model::Track *track = model::findTrack(
      document_->project(), rows_.at(static_cast<std::size_t>(index.row())));
  if (track == nullptr) {
    return {};
  }
  switch (role) {
  case TrackIdRole:
    return QString::number(track->id.value);
  case Qt::DisplayRole:
  case NameRole:
    return QString::fromStdString(track->name);
  case KindRole:
    return kindName(track->kind);
  case KindTextRole:
    return kindText(track->kind);
  case ColourRole:
    return QColor::fromRgb(track->colour.rgb);
  case MutedRole:
    return track->mixer.mute;
  case SoloedRole:
    return track->mixer.solo;
  case ProblemRole:
    return trackProblem(*track);
  default:
    return {};
  }
}

QHash<int, QByteArray> TrackListModel::roleNames() const {
  return {
      {TrackIdRole, "trackId"},    {NameRole, "name"},
      {KindRole, "kind"},          {KindTextRole, "kindText"},
      {ColourRole, "trackColour"}, {MutedRole, "muted"},
      {SoloedRole, "soloed"},      {ProblemRole, "problem"},
  };
}

} // namespace lina::ui
