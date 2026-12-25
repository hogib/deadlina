// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/mixer_controller.hpp"

#include "lina/model/command.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/mixer_values.hpp"
#include "lina/ui/object_ids.hpp"
#include "lina/ui/track_selection.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace lina::ui {

MixerController::MixerController(DocumentController &document,
                                 bridge::Playback &playback, QObject *parent)
    : QObject(parent), document_(&document), playback_(&playback),
      strips_(document, TrackListModel::Scope::Columns),
      returns_(document, TrackListModel::Scope::Returns) {
  connect(document_, &DocumentController::projectReset, this, [this] {
    // Identities start again in another project.
    meters_.clear();
    Q_EMIT metersChanged();
    Q_EMIT oversChanged();
    readDelay();
  });
  // A device that came or went, or a bypass, changes the delay.
  connect(document_, &DocumentController::projectChanged, this, [this] {
    readDelay();
    forgetDeleted();
  });
}

// --- Mute and solo ---

void MixerController::toggleMute(const QString &track) {
  toggleMute(idFrom<model::TrackId>(track));
}

void MixerController::toggleSolo(const QString &track, bool add) {
  toggleSolo(idFrom<model::TrackId>(track), add);
}

void MixerController::toggleMute(model::TrackId track) {
  const model::Track *found = model::findTrack(document_->project(), track);
  if (found == nullptr || found->kind == model::TrackKind::Master) {
    return;
  }
  const bool mute = !found->mixer.mute;
  document_->perform(mute ? tr("Mute Track") : tr("Unmute Track"),
                     model::SetTrackProperty{
                         .track = track,
                         .property = model::MuteValue{mute},
                     });
}

void MixerController::toggleSolo(model::TrackId track, bool add) {
  const model::Project &project = document_->project();
  const model::Track *found = model::findTrack(project, track);
  if (found == nullptr || found->kind == model::TrackKind::Master) {
    return;
  }
  std::vector<model::Command> commands;
  const auto solo = [&commands](model::TrackId id, bool on) {
    commands.emplace_back(model::SetTrackProperty{
        .track = id,
        .property = model::SoloValue{on},
    });
  };
  if (!add) {
    for (const model::Track *each : columnsOf(project)) {
      if (each->id != track && each->mixer.solo) {
        solo(each->id, false);
      }
    }
  }
  // Letting go of the others leaves this one soloed.
  const bool on = !found->mixer.solo || !commands.empty();
  solo(track, on);
  document_->perform(on ? tr("Solo Track") : tr("Unsolo Track"), commands);
}

model::TrackId MixerController::addReturn() {
  const std::size_t index = document_->project().returns.size();
  // Adding at the end is never refused; during a gesture nothing is added.
  if (!document_->perform(
          tr("Add Return Track"),
          model::AddTrack{
              .kind = model::TrackKind::Return,
              .name = tr("Return %1").arg(index + 1).toStdString(),
              .index = index,
          })) {
    return {};
  }
  return document_->project().returns.back().id;
}

// --- What the engine tells ---

void MixerController::poll(double seconds) {
  readDelay();
  const double fall = std::max(seconds, 0.0) * fallPerSecond;
  const bool overBefore = anyOver();
  std::map<model::TrackId, Meter> now;
  bool moving = false;
  const std::vector<engine::TrackLevel> levels = playback_->takeLevels();
  // Every track with a meter that shows something or a level that does.
  const auto show = [&](model::TrackId track, float left, float right) {
    const Meter before = meter(track);
    const Meter next{
        .left = std::max(meterPosition(left), before.left - fall),
        .right = std::max(meterPosition(right), before.right - fall),
        .over = before.over || left > 1.0F || right > 1.0F,
    };
    if (next.left > 0.0 || next.right > 0.0 || next.over) {
      now.insert_or_assign(track, next);
      moving = moving || next.left > 0.0 || next.right > 0.0;
    }
  };
  for (const auto &[track, shown] : meters_) {
    if (std::ranges::find(levels, track, &engine::TrackLevel::track) ==
        levels.end()) {
      show(track, 0.0F, 0.0F);
    }
  }
  for (const engine::TrackLevel &level : levels) {
    show(level.track, level.left, level.right);
  }
  if (now != meters_) {
    meters_ = std::move(now);
    Q_EMIT metersChanged();
  }
  if (moving != moving_) {
    moving_ = moving;
    Q_EMIT movingChanged();
  }
  if (anyOver() != overBefore) {
    Q_EMIT oversChanged();
  }
}

void MixerController::forgetDeleted() {
  const bool overBefore = anyOver();
  const auto gone = std::erase_if(meters_, [this](const auto &each) {
    return model::findTrack(document_->project(), each.first) == nullptr;
  });
  if (gone == 0) {
    return;
  }
  Q_EMIT metersChanged();
  const bool moving = std::ranges::any_of(meters_, [](const auto &each) {
    return each.second.left > 0.0 || each.second.right > 0.0;
  });
  if (moving != moving_) {
    moving_ = moving;
    Q_EMIT movingChanged();
  }
  if (anyOver() != overBefore) {
    Q_EMIT oversChanged();
  }
}

void MixerController::setEveryFrame(bool everyFrame) {
  if (everyFrame != everyFrame_) {
    everyFrame_ = everyFrame;
    Q_EMIT everyFrameChanged();
  }
}

MixerController::Meter MixerController::meter(model::TrackId track) const {
  const auto found = meters_.find(track);
  return found == meters_.end() ? Meter{} : found->second;
}

bool MixerController::anyOver() const {
  return std::ranges::any_of(meters_,
                             [](const auto &each) { return each.second.over; });
}

void MixerController::clearOver(const QString &track) {
  const auto found = meters_.find(idFrom<model::TrackId>(track));
  if (found == meters_.end() || !found->second.over) {
    return;
  }
  found->second.over = false;
  Q_EMIT metersChanged();
  Q_EMIT oversChanged();
}

void MixerController::clearOvers() {
  if (!anyOver()) {
    return;
  }
  for (auto &[track, shown] : meters_) {
    shown.over = false;
  }
  Q_EMIT metersChanged();
  Q_EMIT oversChanged();
}

void MixerController::readDelay() {
  const bridge::CompensatedDelay now = playback_->compensatedDelay();
  if (now != delay_) {
    delay_ = now;
    Q_EMIT delayChanged();
  }
}

QString MixerController::delayText() const {
  return formatDelay(delay_.frames, delay_.milliseconds);
}

} // namespace lina::ui
