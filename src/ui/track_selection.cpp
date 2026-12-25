// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/track_selection.hpp"

#include "lina/ui/document_controller.hpp"
#include "lina/ui/object_ids.hpp"

#include <algorithm>

namespace lina::ui {

std::vector<const model::Track *> columnsOf(const model::Project &project) {
  std::vector<const model::Track *> columns;
  columns.reserve(project.tracks.size() + project.returns.size() + 1);
  for (const model::Track &track : project.tracks) {
    columns.push_back(&track);
  }
  for (const model::Track &track : project.returns) {
    columns.push_back(&track);
  }
  columns.push_back(&project.master);
  return columns;
}

TrackSelection::TrackSelection(DocumentController &document, QObject *parent)
    : QObject(parent), document_(&document) {
  // Identities start again in another project: the same number is another
  // track there.
  connect(document_, &DocumentController::projectReset, this,
          [this] { select({}); });
  connect(document_, &DocumentController::projectChanged, this, [this] {
    if (selected() == nullptr) {
      select({});
    }
  });
}

QString TrackSelection::trackText() const { return idText(track_); }

const model::Track *TrackSelection::selected() const {
  return model::findTrack(document_->project(), track_);
}

void TrackSelection::select(model::TrackId track) {
  if (model::findTrack(document_->project(), track) == nullptr) {
    track = {};
  }
  if (track != track_) {
    track_ = track;
    Q_EMIT changed();
  }
}

void TrackSelection::step(int steps) {
  const auto columns = columnsOf(document_->project());
  const auto last = static_cast<std::ptrdiff_t>(columns.size()) - 1;
  const auto at = std::ranges::find(columns, track_, &model::Track::id);
  const std::ptrdiff_t to =
      at == columns.end()
          ? 0
          : std::clamp<std::ptrdiff_t>((at - columns.begin()) + steps, 0, last);
  select(columns.at(static_cast<std::size_t>(to))->id);
}

} // namespace lina::ui
