// SPDX-License-Identifier: GPL-3.0-or-later
//
// The session on an audio track (docs/design/05-session-workflow.md): a
// plugin of LINA's own just before the track's audio player
// (audio_player.hpp) that holds the track's scheduler (LaneDriver,
// session_control.hpp) and tells the player what to play by cueing it.
//
// Every block, on the thread that runs the track and before the player's
// own block, the plugin asks the scheduler for the block's plan and gives
// the player one cue for each segment whose source differs from what the
// player was last told, and for each clip launched: the arrangement, a slot
// clip launched on the segment's first frame, or silence
// (AudioPlayerPlugin::cue()). The player goes back to the arrangement by
// itself when playback starts, so a start that plays the arrangement gives
// no cue. The player takes those cues in the same block, on their frames.
// So the session's rules are the scheduler's, the same as on a MIDI track:
// launch quantisation, one clip at a time, scenes, stop, back to
// arrangement, the transport's memory, renders that ignore the session,
// requests that never reach a track made after them.
//
// A block holds at most LanePlan::maxSegments segments, and the player
// takes every cue of a block in that block, so its queue of `cueCount` only
// fills when the player skips blocks (no plan of its own yet, or one made
// for another rate) while the session changes again and again. The cues
// waiting then are all in the past, and only the newest matters: a cue the
// player has no room for replaces them all (cuesReplaced()).
//
// Main thread to audio thread. What the scheduler needs of the track's slot
// clips (their timings, and the time map they are placed under) is a
// CueContent, made on the main thread and published as the sequencer
// publishes its sequences (sequencer.hpp): one atomic pointer to the newest,
// one that the audio thread marks the one it uses with, and every other one
// freed on the main thread. Nothing is allocated, locked or freed on the
// audio thread. Its slot clips are in ticks, placed at the rate the plugin
// runs at.
//
// Recording and monitoring. The plugin keeps the track's input settings
// (armed, monitoring, input; live_control.hpp), which the scheduler reads,
// and leaves the block's plan for the track's input plugin after the player
// (track_input.hpp), which records and monitors by it. While the track
// records, the player is cued to silence.
//
// The plugin passes its input through untouched.
#ifndef LINA_ENGINE_INTERNAL_SESSION_CUES_HPP
#define LINA_ENGINE_INTERNAL_SESSION_CUES_HPP

#include "lina/engine/internal/audio_player.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/internal/session_control.hpp"
#include "lina/engine/internal/session_lane.hpp"
#include "lina/engine/internal/time_map.hpp"
#include "lina/model/ids.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace lina::engine::internal {

/// The slot clips of an audio track, as its scheduler needs to know them.
/// Never changed once made.
struct CueContent {
  TimeMap time;
  /// Sorted by clip.
  std::vector<SlotClipTiming> timings;
};

/// A block as the cue plugin's scheduler planned it, for the plugins after
/// it on the same track.
struct CueBlock {
  std::int64_t timelineStart{0};
  /// No segments when the scheduler did not run (nothing published yet).
  LanePlan plan;
  /// How the block's frames fall in ticks.
  TimeMap time{model::Tempo{}, 48'000.0};
};

class SessionCuePlugin final : public tracktion::Plugin {
public:
  using Ptr = juce::ReferenceCountedObjectPtr<SessionCuePlugin>;

  static constexpr const char *xmlTypeName = "linaSessionCues";

  explicit SessionCuePlugin(const tracktion::PluginCreationInfo &info);
  ~SessionCuePlugin() override;

  SessionCuePlugin(const SessionCuePlugin &) = delete;
  SessionCuePlugin &operator=(const SessionCuePlugin &) = delete;
  SessionCuePlugin(SessionCuePlugin &&) = delete;
  SessionCuePlugin &operator=(SessionCuePlugin &&) = delete;

  static const char *getPluginName() { return "LINA session cues"; }
  static juce::ValueTree create();

  // --- Main thread ---

  /// The track's requests come from `control`, and `player`, the plugin
  /// after this one on the same track, is cued. Before a playback graph
  /// holds either. The player outlives no track it is on, and this plugin
  /// is on the same one.
  void attach(const SessionControl &control, model::TrackId track,
              AudioPlayerPlugin &player, const LiveControl *live = nullptr);
  /// The track's input settings from the next block on.
  void setInputSettings(const TrackInputSettings &settings) {
    inputSettings_.store(settings.pack());
  }
  /// From the next block on, the track's slot clips are `content`.
  void publish(std::shared_ptr<const CueContent> content);
  /// What was published last; null before the first publication.
  [[nodiscard]] std::shared_ptr<const CueContent> published() const;
  /// Playback begins with the next playing block, and the player with the
  /// arrangement (AudioPlayerPlugin::requestStart()). Call while no graph
  /// plays, before the one for playback is built.
  void requestStart() {
    cued_ = LaneSource::Arrangement;
    startPending_.store(true);
  }
  /// The track's scheduler.
  [[nodiscard]] LaneDriver &lane() { return lane_; }
  /// How many cues found the player's queue full and replaced it.
  [[nodiscard]] std::uint64_t cuesReplaced() const {
    return cuesReplaced_.load(std::memory_order_relaxed);
  }
  /// How many CueContents are kept alive, the newest included.
  [[nodiscard]] std::size_t contentsKept() const { return published_.size(); }

  juce::String getName() const override { return getPluginName(); }
  juce::String getPluginType() override { return xmlTypeName; }
  juce::String getSelectableDescription() override { return getName(); }

  void initialise(const tracktion::PluginInitialisationInfo &info) override;
  void initialiseWithoutStopping(
      const tracktion::PluginInitialisationInfo &info) override;
  void deinitialise() override;
  void applyToBuffer(const tracktion::PluginRenderContext &context)
      [[clang::nonblocking]] override;

  // --- Audio thread: the plugins after this one on the track ---

  [[nodiscard]] TrackInputSettings inputSettings() const
      [[clang::nonblocking]] {
    return TrackInputSettings::unpack(
        inputSettings_.load(std::memory_order_relaxed));
  }
  /// The plan of the block that this plugin ran last.
  [[nodiscard]] const CueBlock &lastBlock() const [[clang::nonblocking]] {
    return lastBlock_;
  }

private:
  void retire();
  const CueContent *take() [[clang::nonblocking]];
  void send(const PlayerCue &cue) [[clang::nonblocking]];

  // Main thread.
  std::vector<std::shared_ptr<const CueContent>> published_;
  /// Not owned: the plugin after this one on the same track.
  AudioPlayerPlugin *player_{nullptr};
  /// Where record settings come from: nothing until attach() names them.
  LiveControl detached_;
  const LiveControl *live_{&detached_};

  // Both threads.
  std::atomic<const CueContent *> current_{nullptr};
  std::atomic<const CueContent *> inUse_{nullptr};
  std::atomic<double> sampleRate_{0.0};
  std::atomic<bool> startPending_{false};
  std::atomic<std::uint64_t> cuesReplaced_{0};
  std::atomic<std::uint64_t> inputSettings_{TrackInputSettings{}.pack()};

  // Audio thread, or main thread while no graph holds the plugin.
  LaneDriver lane_;
  /// What the player was last cued to play.
  LaneSource cued_{LaneSource::Arrangement};
  CueBlock lastBlock_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SESSION_CUES_HPP
