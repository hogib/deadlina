// SPDX-License-Identifier: GPL-3.0-or-later
//
// An audio track's input (docs/design/09, "Inputs, outputs and monitoring";
// 05 and 06, recording): a plugin of LINA's own just after the track's audio
// player and before its devices, where the input enters the track's signal
// flow ("input or clip playback -> clip gain -> device chain", doc 09).
//
// Every block it reads the track's input channels from the block's input
// (live_control.hpp): one channel, played equally on both sides, or a stereo
// pair. It
//   - records them for the takes the track's scheduler starts and ends
//     (the cue plugin's plan of the block, session_cues.hpp; recorder.hpp);
//   - adds them to what the player played when the track hears its input
//     (hearsInput(); a clip sounds where the player had a voice in the
//     block), fading over 5 ms where that changes.
// What it records ends when no graph holds it any more, or it goes
// (TakeCapture::abort()).
// A render neither hears nor records anything.
//
// Main thread to audio thread. The track's rings (TakeRecorder) are handed
// over as the sequencer hands over its sequences (hand_off.hpp).
#ifndef LINA_ENGINE_INTERNAL_TRACK_INPUT_HPP
#define LINA_ENGINE_INTERNAL_TRACK_INPUT_HPP

#include "lina/engine/internal/hand_off.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/internal/recorder.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace lina::engine::internal {

class AudioPlayerPlugin;
class SessionCuePlugin;
struct CueBlock;

class TrackInputPlugin final : public tracktion::Plugin {
public:
  using Ptr = juce::ReferenceCountedObjectPtr<TrackInputPlugin>;

  static constexpr const char *xmlTypeName = "linaTrackInput";
  /// How long hearing the input fades in or out.
  static constexpr double fadeSeconds = 0.005;

  explicit TrackInputPlugin(const tracktion::PluginCreationInfo &info);
  ~TrackInputPlugin() override;

  TrackInputPlugin(const TrackInputPlugin &) = delete;
  TrackInputPlugin &operator=(const TrackInputPlugin &) = delete;
  TrackInputPlugin(TrackInputPlugin &&) = delete;
  TrackInputPlugin &operator=(TrackInputPlugin &&) = delete;

  static const char *getPluginName() { return "LINA track input"; }
  static juce::ValueTree create();

  // --- Main thread ---

  /// The block's input comes from `live`, the track's settings and plan
  /// from `cues`, the cue plugin on the same track, and whether a clip
  /// sounds from `player`, the plugin just before this one. Before a
  /// playback graph holds the plugin.
  void attach(const LiveControl &live, const SessionCuePlugin &cues,
              const AudioPlayerPlugin &player);
  /// The track's rings from the next block on (null for none).
  void setRecorder(std::shared_ptr<TakeRecorder> recorder) {
    recorder_.publish(std::move(recorder));
  }

  juce::String getName() const override { return getPluginName(); }
  juce::String getPluginType() override { return xmlTypeName; }
  juce::String getSelectableDescription() override { return getName(); }

  void initialise(const tracktion::PluginInitialisationInfo &info) override;
  void initialiseWithoutStopping(
      const tracktion::PluginInitialisationInfo &info) override;
  void deinitialise() override;
  void applyToBuffer(const tracktion::PluginRenderContext &context)
      [[clang::nonblocking]] override;

private:
  /// The track's input channels for a call of `frames` frames that reads
  /// `part` of the block; silence where the device has none.
  [[nodiscard]] std::array<const float *, 2>
  inputFor(const TrackInputSettings &settings, const InputBlock &block,
           const InputCursor::Part &part, std::int64_t frames) const noexcept
      [[clang::nonblocking]];
  void record(const CueBlock &cued, const InputBlock &block,
              std::int64_t offset, std::int64_t frames,
              std::span<const float *const> input) noexcept
      [[clang::nonblocking]];
  /// Adds the input to the block at a level moving towards `target`.
  void monitor(const tracktion::PluginRenderContext &context,
               std::int64_t frames, float target,
               const std::array<const float *, 2> &input,
               double sampleRate) noexcept [[clang::nonblocking]];

  /// Where input comes from: nothing until attach().
  LiveControl detached_;
  const LiveControl *live_{&detached_};
  const SessionCuePlugin *cues_{nullptr};
  const AudioPlayerPlugin *player_{nullptr};
  HandOff<TakeRecorder> recorder_;
  std::atomic<double> sampleRate_{0.0};
  /// Silence, as long as the longest block, for a track without input.
  std::vector<float> silence_;

  // Audio thread, or main thread while no graph holds the plugin.
  InputCursor cursor_;
  TakeCapture capture_;
  float gain_{0.0F};
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_TRACK_INPUT_HPP
