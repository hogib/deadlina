// SPDX-License-Identifier: GPL-3.0-or-later
//
// The two engine plugins the projection puts into the edit itself: the mixer
// strip's gain stage and the placeholder for a device whose plugin is not
// known. Neither is a device of the document.
#ifndef LINA_ENGINE_INTERNAL_ENGINE_PLUGINS_HPP
#define LINA_ENGINE_INTERNAL_ENGINE_PLUGINS_HPP

#include "lina/engine/internal/automation.hpp"
#include "lina/engine/internal/hand_off.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/internal/mixing.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace lina::engine::internal {

/// The highest amplitude of each side over some stretch of audio.
struct StereoPeak {
  float left{0.0F};
  float right{0.0F};

  friend bool operator==(const StereoPeak &, const StereoPeak &) = default;
};

/// One gain per side, set from the message thread and applied on the audio
/// thread.
///
/// The engine's own volume plugin is not used for LINA's strips: its fader
/// curve turns a decibel value into a gain through a single-precision
/// position and back, it tops out at +6 dB before any pan law, and none of
/// its pan laws is constant power with unity at the centre. This plugin
/// multiplies by exactly the gains it is given (mixing.hpp).
///
/// A change of gain is not a step: the gain moves to its new value in a
/// straight line over `rampSeconds`, counted in sample frames, so the result
/// does not depend on the block size. When the playback graph is first made
/// the gain starts at its target.
///
/// It also measures what leaves it, for the strip's meter (doc 09, "The
/// mixer strip", rule 6): after volume, pan, mute and solo.
///
/// While automation is set (setAutomation()), the gains follow it instead,
/// frame by frame (automation.hpp). Where that departs from the gain heard
/// last (an edit under the playhead, a jump, automation switched on or off)
/// the difference fades over `rampSeconds`. While the transport stands still,
/// and for the length of a count-in, the gains are those of its place.
///
/// Sends. A send's level cannot follow its envelope in the engine's own send,
/// which reads one level a block and is a block late. A strip therefore hands
/// on what it put out, and a plugin of this kind before each send, and one
/// after the last, takes that instead of its own input (setSource()): the
/// send's level is this plugin's gain and the engine's send stays at unity.
class StripGainPlugin final : public tracktion::Plugin {
public:
  using Ptr = juce::ReferenceCountedObjectPtr<StripGainPlugin>;

  static constexpr const char *xmlTypeName = "linaStripGain";
  static constexpr double rampSeconds = 0.005;

  explicit StripGainPlugin(const tracktion::PluginCreationInfo &info);
  ~StripGainPlugin() override;

  StripGainPlugin(const StripGainPlugin &) = delete;
  StripGainPlugin &operator=(const StripGainPlugin &) = delete;
  StripGainPlugin(StripGainPlugin &&) = delete;
  StripGainPlugin &operator=(StripGainPlugin &&) = delete;

  static const char *getPluginName() { return "LINA strip gain"; }
  static juce::ValueTree create();

  /// The gains to move to. Message thread.
  void setGains(StereoGain gains);
  [[nodiscard]] StereoGain gains() const;

  /// The highest level that left the plugin on each side since the last
  /// call, as an amplitude (1 is full scale). Message thread. The audio
  /// thread raises the figure and this takes it back to nothing, so a peak
  /// is told once, however seldom this is called.
  [[nodiscard]] StereoPeak takePeaks();

  /// The gains to follow over time, or null for those of setGains().
  void setAutomation(std::shared_ptr<const GainAutomation> automation) {
    automation_.publish(std::move(automation));
  }
  [[nodiscard]] std::shared_ptr<const GainAutomation> automation() const {
    return automation_.latest();
  }

  /// Where the plugin learns of a count-in. Before a playback graph holds it.
  void attachLive(const LiveControl &live) { live_ = &live; }
  /// The plugin whose output to take instead of the input, which runs
  /// earlier in the same chain. Before a playback graph holds this plugin;
  /// the first plugin to name a source does so before one holds the source.
  void setSource(const Ptr &source);

  juce::String getName() const override { return getPluginName(); }
  juce::String getPluginType() override { return xmlTypeName; }
  juce::String getSelectableDescription() override { return getName(); }

  void initialise(const tracktion::PluginInitialisationInfo &info) override;
  void initialiseWithoutStopping(
      const tracktion::PluginInitialisationInfo &info) override;
  void deinitialise() override;
  void reset() override;
  void applyToBuffer(const tracktion::PluginRenderContext &context)
      [[clang::nonblocking]] override;

private:
  static constexpr std::size_t sideCount = 2;

  /// How many frames of automated gains are worked out at a time.
  static constexpr std::size_t chunkFrames = 256;

  void jumpToTarget() [[clang::nonblocking]];
  /// Raises the peaks to what `sides` hold.
  void measure(const std::array<std::span<float>, sideCount> &sides)
      [[clang::nonblocking]];
  void applySteady(const std::array<std::span<float>, sideCount> &sides)
      [[clang::nonblocking]];
  void applyAutomation(const GainAutomation &automation,
                       const tracktion::PluginRenderContext &context,
                       const std::array<std::span<float>, sideCount> &sides)
      [[clang::nonblocking]];
  /// One side's samples times the gains in scratch_, with what is left of
  /// the last jump.
  void applyChunk(std::size_t side, std::span<float> samples)
      [[clang::nonblocking]];

  std::array<std::atomic<float>, sideCount> wanted_{1.0F, 1.0F};
  /// Raised by the audio thread, taken by the message thread.
  std::array<std::atomic<float>, sideCount> peaks_{0.0F, 0.0F};
  /// Audio thread only: where the ramp is and where it is going.
  std::array<float, sideCount> current_{1.0F, 1.0F};
  std::array<float, sideCount> target_{1.0F, 1.0F};
  std::int64_t framesLeft_ = 0;
  std::int64_t rampFrames_ = 0;

  HandOff<const GainAutomation> automation_;
  /// Nothing live until attachLive().
  LiveControl detached_;
  const LiveControl *live_{&detached_};
  std::atomic<double> sampleRate_{0.0};
  Ptr source_;
  /// What the plugin put out in this block, one stretch per side; empty when
  /// no plugin has it as its source.
  std::array<std::vector<float>, sideCount> output_;

  // Audio thread only. The automation followed last (0 for none), the frame
  // of the timeline it was last read on, and what is left over from the gain
  // before a change.
  std::uint64_t followed_ = 0;
  std::int64_t lastFrame_ = 0;
  std::array<float, sideCount> rest_{};
  std::int64_t restLeft_ = 0;
  /// True until the first block after the graph was made: nothing was heard.
  bool fresh_ = true;
  std::array<std::array<float, chunkFrames>, sideCount> scratch_{};
};

/// Stands in for a device whose plugin the engine cannot make: audio and
/// notes pass through unchanged, so an unknown effect is transparent and an
/// unknown instrument is silent
/// (docs/design/09-mixer-routing-and-devices.md, "Devices", rule 9).
class PlaceholderPlugin final : public tracktion::Plugin {
public:
  static constexpr const char *xmlTypeName = "linaPlaceholder";

  explicit PlaceholderPlugin(const tracktion::PluginCreationInfo &info);
  ~PlaceholderPlugin() override;

  PlaceholderPlugin(const PlaceholderPlugin &) = delete;
  PlaceholderPlugin &operator=(const PlaceholderPlugin &) = delete;
  PlaceholderPlugin(PlaceholderPlugin &&) = delete;
  PlaceholderPlugin &operator=(PlaceholderPlugin &&) = delete;

  static const char *getPluginName() { return "LINA placeholder"; }
  static juce::ValueTree create();

  juce::String getName() const override { return getPluginName(); }
  juce::String getPluginType() override { return xmlTypeName; }
  juce::String getSelectableDescription() override { return getName(); }

  void initialise(const tracktion::PluginInitialisationInfo &info) override;
  void deinitialise() override;
  void applyToBuffer(const tracktion::PluginRenderContext &context)
      [[clang::nonblocking]] override;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_ENGINE_PLUGINS_HPP
