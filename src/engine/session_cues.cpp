// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/session_cues.hpp"

#include <optional>
#include <span>
#include <utility>

namespace lina::engine::internal {

namespace te = tracktion;

SessionCuePlugin::SessionCuePlugin(const te::PluginCreationInfo &info)
    : Plugin(info) {}

SessionCuePlugin::~SessionCuePlugin() { notifyListenersOfDeletion(); }

juce::ValueTree SessionCuePlugin::create() {
  return te::createValueTree(te::IDs::PLUGIN, te::IDs::type, xmlTypeName);
}

void SessionCuePlugin::attach(const SessionControl &control,
                              model::TrackId track, AudioPlayerPlugin &player,
                              const LiveControl *live) {
  lane_.attach(control, track);
  player_ = &player;
  if (live != nullptr) {
    live_ = live;
  }
}

void SessionCuePlugin::publish(std::shared_ptr<const CueContent> content) {
  // The newest again changes nothing, and must not be kept twice.
  if (!published_.empty() && published_.back() == content) {
    return;
  }
  const CueContent *raw = content.get();
  published_.push_back(std::move(content));
  current_.store(raw);
  retire();
}

std::shared_ptr<const CueContent> SessionCuePlugin::published() const {
  return published_.empty() ? nullptr : published_.back();
}

void SessionCuePlugin::retire() {
  // Stored before this is loaded, in one total order with the audio thread's
  // store of the mark and its second load (take()).
  const CueContent *used = inUse_.load();
  const CueContent *newest =
      published_.empty() ? nullptr : published_.back().get();
  std::erase_if(published_, [newest, used](const auto &content) {
    return content.get() != newest && content.get() != used;
  });
}

void SessionCuePlugin::initialise(const te::PluginInitialisationInfo &info) {
  sampleRate_.store(info.sampleRate);
  retire();
}

void SessionCuePlugin::initialiseWithoutStopping(
    [[maybe_unused]] const te::PluginInitialisationInfo &info) {
  retire();
}

void SessionCuePlugin::deinitialise() {
  // The player starts afresh with the arrangement (requestStart()).
  cued_ = LaneSource::Arrangement;
  retire();
}

const CueContent *SessionCuePlugin::take() [[clang::nonblocking]] {
  // Marked, then checked to be still current: once both agree, the main
  // thread sees the mark before it frees anything (retire()).
  const CueContent *latest = current_.load();
  for (;;) {
    inUse_.store(latest);
    const CueContent *again = current_.load();
    if (again == latest) {
      return latest;
    }
    latest = again;
  }
}

void SessionCuePlugin::send(const PlayerCue &cue) [[clang::nonblocking]] {
  if (!player_->cue(cue)) {
    // Every cue waiting is in the past (see the header): the newest stands
    // for them all.
    player_->replaceCues(std::span(&cue, 1));
    cuesReplaced_.fetch_add(1, std::memory_order_relaxed);
  }
}

void SessionCuePlugin::applyToBuffer(const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  const CueContent *content = take();
  const double sampleRate = sampleRate_.load(std::memory_order_relaxed);
  // Without attach() there is no player, but no request either: the lane
  // then plans the arrangement alone, which counts as cued, and nothing is
  // sent.
  // A count-in's blocks hold the clips: the session waits for the start.
  const bool playing = context.isPlaying && !live_->held();
  lastBlock_.timelineStart =
      sampleRate > 0.0 ? te::toSamples(context.editTime.getStart(), sampleRate)
                       : 0;
  lastBlock_.plan.playing = playing;
  lastBlock_.plan.count = 0;
  lastBlock_.plan.recordCount = 0;
  if (content != nullptr && sampleRate > 0.0) {
    const bool starting = playing && startPending_.exchange(false);
    const TrackInputSettings settings = inputSettings();
    const LanePlan &plan = lane_.advance(
        {
            .start = lastBlock_.timelineStart,
            .length = context.bufferNumSamples,
            .playing = playing,
            .starting = starting,
            .armed = settings.armed,
            .arrangementRecord = live_->arrangementRecord(),
            .startTick =
                starting ? std::optional(live_->runStartTick()) : std::nullopt,
        },
        content->time.atRate(sampleRate), content->timings);
    lastBlock_.plan = plan;
    lastBlock_.time = content->time.atRate(sampleRate);
    for (const LaneSegment &segment : plan.view()) {
      // A clip launched always starts afresh; anything else only when it
      // differs from what the player was told. The player goes back to the
      // arrangement by itself when playback starts. Recording cues
      // silence.
      const bool launched =
          segment.begins && segment.source == LaneSource::Clip;
      if (!plan.playing || (!launched && segment.source == cued_)) {
        continue;
      }
      PlayerCue cue{
          .kind = PlayerCue::Kind::Silence,
          .clip = model::ClipId(),
          .frame = segment.from,
          .origin = std::nullopt,
      };
      if (segment.source == LaneSource::Arrangement) {
        cue.kind = PlayerCue::Kind::Arrangement;
      } else if (segment.source == LaneSource::Clip) {
        cue.kind = PlayerCue::Kind::Slot;
        cue.clip = segment.clip;
        // A clip that joins a launch that has passed (a recorded clip that
        // arrives in its slot) plays from where it would be.
        if (!segment.begins) {
          cue.origin =
              content->time.atRate(sampleRate).frame(segment.launchTick);
        }
      }
      send(cue);
      cued_ = segment.source;
    }
  }
  // Nothing was ever published, or the block is done with what was.
  inUse_.store(nullptr, std::memory_order_release);
}

} // namespace lina::engine::internal
