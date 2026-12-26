// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/arrangement_headers.hpp"

#include "lina/ui/arrangement_controller.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/object_ids.hpp"
#include "lina/ui/track_list_model.hpp"

#include <QColor>

#include <algorithm>
#include <utility>

namespace lina::ui {

ArrangementHeaders::ArrangementHeaders(Kind kind, DocumentController &document,
                                       AutomationController &automation,
                                       ArrangementController &arrangement)
    : kind_(kind), document_(&document), automation_(&automation),
      arrangement_(&arrangement) {
  connect(document_, &DocumentController::projectChanged, this,
          [this](const model::ChangeSet &changes) {
            if (std::ranges::any_of(
                    changes.changes(), [](const model::Change &change) {
                      return change.object.kind == model::ObjectKind::Track ||
                             change.object.kind == model::ObjectKind::Device ||
                             change.object.kind == model::ObjectKind::Project;
                    })) {
              refresh();
            }
          });
  connect(document_, &DocumentController::projectReset, this,
          &ArrangementHeaders::refresh);
  connect(arrangement_, &ArrangementController::viewChanged, this,
          &ArrangementHeaders::refresh);
  if (kind_ == Kind::Lanes) {
    connect(automation_, &AutomationController::changed, this,
            &ArrangementHeaders::refresh);
  }
}

std::vector<ArrangementHeaders::Header> ArrangementHeaders::wanted() const {
  std::vector<Header> headers;
  const ArrangementRows rows = arrangement_->rows();
  const AutomationLanes &lanes = *arrangement_->lanes();
  const auto [first, last] = arrangement_->visibleRows();
  for (int row = first; row < last; ++row) {
    const model::Track &track =
        document_->project().tracks.at(static_cast<std::size_t>(row));
    const int laneCount = lanes.laneCount(track.id);
    if (kind_ == Kind::Tracks) {
      Header header;
      header.track = track.id;
      header.row = row;
      header.top = rows.top(row);
      header.height = rows.trackHeight();
      header.name = QString::fromStdString(track.name);
      header.kindText =
          track.kind == model::TrackKind::Midi ? tr("MIDI") : tr("Audio");
      header.problem = trackProblem(track);
      header.colour = track.colour.rgb;
      header.lanesShown = laneCount > 0;
      headers.push_back(std::move(header));
      continue;
    }
    for (int lane = 0; lane < laneCount; ++lane) {
      const AutomatableParameter &parameter =
          lanes.lanes(track.id).at(static_cast<std::size_t>(lane)).parameter;
      const auto state = automation_->state(track.id, parameter.target);
      Header header;
      header.track = track.id;
      header.lane = lane;
      header.row = row;
      header.top = rows.laneTop(row, lane);
      header.height = rows.laneHeight();
      header.name = parameter.name;
      header.colour = track.colour.rgb;
      header.automated = state != AutomationController::State::None;
      header.overridden = state == AutomationController::State::Overridden;
      headers.push_back(std::move(header));
    }
  }
  return headers;
}

void ArrangementHeaders::refresh() {
  std::vector<Header> next = wanted();
  if (next == shown_) {
    return;
  }
  const int before = count();
  const auto isIn = [](const std::vector<Header> &headers,
                       const Header &header) {
    return std::ranges::any_of(
        headers, [&header](const Header &each) { return each.isFor(header); });
  };
  for (int at = count() - 1; at >= 0; --at) {
    if (!isIn(next, shown_.at(static_cast<std::size_t>(at)))) {
      beginRemoveRows({}, at, at);
      shown_.erase(shown_.begin() + at);
      endRemoveRows();
    }
  }
  for (std::size_t at = 0; at < next.size(); ++at) {
    const auto place = static_cast<int>(at);
    if (at < shown_.size() && shown_.at(at).isFor(next.at(at))) {
      if (shown_.at(at) != next.at(at)) {
        shown_.at(at) = next.at(at);
        Q_EMIT dataChanged(index(place), index(place));
      }
      continue;
    }
    if (isIn(shown_, next.at(at))) {
      // Tracks changed places.
      beginResetModel();
      shown_ = std::move(next);
      endResetModel();
      break;
    }
    beginInsertRows({}, place, place);
    shown_.insert(shown_.begin() + place, next.at(at));
    endInsertRows();
  }
  if (count() != before) {
    Q_EMIT countChanged();
  }
}

int ArrangementHeaders::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : count();
}

QVariant ArrangementHeaders::data(const QModelIndex &index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const Header &header = shown_.at(static_cast<std::size_t>(index.row()));
  switch (role) {
  case TrackRowRole:
    return header.row;
  case LaneRole:
    return header.lane;
  case TopRole:
    return header.top;
  case HeightRole:
    return header.height;
  case Qt::DisplayRole:
  case NameRole:
    return header.name;
  case KindTextRole:
    return header.kindText;
  case ColourRole:
    return QColor::fromRgb(header.colour);
  case LanesShownRole:
    return header.lanesShown;
  case AutomatedRole:
    return header.automated;
  case OverriddenRole:
    return header.overridden;
  case TrackIdRole:
    return idText(header.track);
  case ProblemRole:
    return header.problem;
  default:
    return {};
  }
}

QHash<int, QByteArray> ArrangementHeaders::roleNames() const {
  return {
      {TrackRowRole, "trackRow"},   {LaneRole, "lane"},
      {TopRole, "rowTop"},          {HeightRole, "rowHeight"},
      {NameRole, "name"},           {KindTextRole, "kindText"},
      {ColourRole, "trackColour"},  {LanesShownRole, "lanesShown"},
      {AutomatedRole, "automated"}, {OverriddenRole, "overridden"},
      {TrackIdRole, "trackId"},     {ProblemRole, "problem"},
  };
}

} // namespace lina::ui
