// SPDX-License-Identifier: GPL-3.0-or-later
//
// LINA's own audio player: a plugin in the chain of every audio track, just
// after the track's session cue plugin (session_cues.hpp), that plays the
// track's audio clips, arrangement and session slots alike
// (as for MIDI clips with the sequencer). The engine is given no audio clips at
// all, so an edit of audio clips changes nothing in the engine's edit and its
// playback graph is not rebuilt.
//
// Main thread to audio thread. What a track plays is a TrackPlan, made on
// the main thread from the document's ticks through the one TimeMap
// (audio_plan.hpp) and never changed afterwards. It is published as the
// sequencer publishes (hand_off.hpp): one atomic pointer to the newest
// plan, a second that the audio thread marks the plan it uses with, and on
// the main thread every plan but those two is freed. A plan holds the files
// its clips read and, for one publication more, those of the plan before,
// so that a clip that an edit took away can fade out. Nothing is allocated,
// locked or freed on the audio thread.
//
// Voices. The audio thread plays each clip with a voice of its own, at most
// `voiceCount` at once, from a fixed array. A voice starts with a fade-in of
// the clip's edge fade and ends with a fade-out: at the clip's end, where
// its region runs out, and when it is let go early. Playback starting inside
// a clip starts its voice there, fading in.
//
// Edits while playing. Every clip in a plan carries a revision that changes
// with anything the plan holds of it, except what the tempo decides and the
// clip's gain. When a new plan comes, a voice whose clip is still there with
// the same revision plays on without a break, at the clip's new speed and
// gain; that is how a tempo change is heard: no jump, no click, and a
// stretched clip keeps its stretcher. A new gain is ramped to over the edge
// fade from the first frame of the block. A voice whose clip is gone or changed
// fades out over the edge fade from the first frame of the block, and the clip
// as it is now starts a new voice there, fading in: an edit crossfades. After a
// tempo change the engine's playhead keeps its musical place, so the frames
// jump; voices go on from where they were.
//
// Session slots. A plan holds every clip in the track's slots too, ready to
// play. What the track plays is said on the audio thread by cue(): from a
// frame on, the arrangement; a slot's clip, launched on that frame; or
// silence. Cues are taken in order of their frames, at most `cueCount`
// waiting; one for a frame that has passed is due at the start of the next
// block. Waiting cues can be cleared or replaced at once. A slot clip
// without a loop plays its length once, a looped one until the next cue.
// Cues are kept across plans and are forgotten when playback starts anew,
// which goes back to the arrangement. Their frames count on the engine's
// playhead. A change of tempo keeps the playhead's musical place, so its
// frame jumps; since frames count from the start of the project at one
// tempo, every waiting cue's frame is scaled by the same ratio as the
// playhead's (new frame over old), and keeps its musical place too. A
// jump is told apart from time passing by following the playhead through
// every playing block, those the player plays nothing in included (no plan
// yet, a plan for another rate): only a block that does not start where
// the last one ended is a jump. Waiting cues whose frames passed while the
// player played nothing are due at the start of the next block it plays.
// Of the cues due on one frame, only the last takes effect. A slot
// cue for a clip the plan does not hold yet (an edit still on its way)
// leaves the track waiting for it, which waitingSlotClip() reports; a plan
// that holds it starts it where it would be had it started on its frame,
// and any later cue ends the wait.
//
// Stretching. A track whose plan holds a stretched clip gets a pool of
// `stretchSlots` stretchers (stretcher.hpp), made on the main thread with
// the plan. A stretched voice takes one when it starts and gives it back
// when it ends; a voice that finds none free stays silent until one is. A
// stretcher that has been used is made anew on the main thread when
// playback starts anew, so that every run starts from the same state; a
// stretcher is made in microseconds (stretcher.hpp, "Sizing"), so neither
// that nor a pool made with a plan holds up the main thread.
#ifndef LINA_ENGINE_INTERNAL_AUDIO_PLAYER_HPP
#define LINA_ENGINE_INTERNAL_AUDIO_PLAYER_HPP

#include "lina/engine/internal/audio_plan.hpp"
#include "lina/engine/internal/hand_off.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/internal/media_file.hpp"
#include "lina/engine/internal/sinc_kernel.hpp"
#include "lina/engine/internal/stretcher.hpp"
#include "lina/model/ids.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace lina::engine::internal {

/// The stretchers of one track, with the buffers their output is read from.
class StretcherPool {
public:
  /// Frames of stretcher output a slot keeps, per channel.
  static constexpr std::int64_t ringFrames = 8'192;

  StretcherPool(double sampleRate, std::size_t count);

  [[nodiscard]] double sampleRate() const { return sampleRate_; }
  [[nodiscard]] std::size_t size() const { return slots_.size(); }

  /// Main thread, while no playback graph runs: makes anew every stretcher
  /// that has been used. Returns how many.
  std::size_t refreshUsed();

  // --- Audio thread ---

  /// A free slot, marked taken and used; -1 when there is none.
  int acquire() noexcept [[clang::nonblocking]];
  void release(int slot) noexcept [[clang::nonblocking]];
  Stretcher &stretcher(int slot) noexcept [[clang::nonblocking]];
  /// Interleaved stereo, ringFrames long.
  std::span<float> ring(int slot) noexcept [[clang::nonblocking]];

private:
  struct Slot {
    std::unique_ptr<Stretcher> stretcher;
    std::vector<float> ring;
    std::atomic<bool> taken{false};
    std::atomic<bool> used{false};
  };

  double sampleRate_;
  std::vector<std::unique_ptr<Slot>> slots_;
};

/// What one audio track plays. Never changed once made.
class TrackPlan {
public:
  /// `arrangement` sorted by start frame, `slots` by clip identity; every
  /// file index of a clip is within `files`.
  TrackPlan(std::uint64_t number, double sampleRate,
            std::vector<ClipPlan> arrangement, std::vector<ClipPlan> slots,
            std::vector<std::shared_ptr<const MediaFile>> files,
            std::vector<std::shared_ptr<const MediaFile>> kept,
            std::shared_ptr<StretcherPool> stretchers);

  [[nodiscard]] std::uint64_t number() const { return number_; }
  [[nodiscard]] double sampleRate() const { return sampleRate_; }
  [[nodiscard]] const std::vector<ClipPlan> &arrangement() const {
    return arrangement_;
  }
  [[nodiscard]] const std::vector<ClipPlan> &slots() const { return slots_; }
  [[nodiscard]] const std::vector<std::shared_ptr<const MediaFile>> &
  files() const {
    return files_;
  }
  [[nodiscard]] const std::shared_ptr<StretcherPool> &stretchers() const {
    return stretchers_;
  }

  // --- Audio thread, and anywhere ---

  [[nodiscard]] const MediaFile *file(const ClipPlan &clip) const noexcept
      [[clang::nonblocking]];
  [[nodiscard]] const ClipPlan *
  arrangementClip(model::ClipId clip) const noexcept [[clang::nonblocking]];
  [[nodiscard]] const ClipPlan *slotClip(model::ClipId clip) const noexcept
      [[clang::nonblocking]];
  /// True when the plan keeps the file alive.
  [[nodiscard]] bool holds(const MediaFile *file) const noexcept
      [[clang::nonblocking]];

private:
  std::uint64_t number_;
  double sampleRate_;
  std::vector<ClipPlan> arrangement_;
  /// Indexes of arrangement_ sorted by clip identity.
  std::vector<std::uint32_t> byClip_;
  std::vector<ClipPlan> slots_;
  std::vector<std::shared_ptr<const MediaFile>> files_;
  std::vector<std::shared_ptr<const MediaFile>> kept_;
  std::shared_ptr<StretcherPool> stretchers_;
};

/// What a track plays from a frame on (AudioPlayerPlugin::cue()).
struct PlayerCue {
  enum class Kind : std::uint8_t { Arrangement, Slot, Silence };
  Kind kind{Kind::Arrangement};
  /// For Slot: the clip, which must be in the track's slots.
  model::ClipId clip;
  std::int64_t frame{0};
  /// Slot only: the frame the clip's start lies on, when that is before
  /// `frame` (a clip that joins a launch that has passed, as a recorded clip
  /// does when it arrives in its slot); the clip then starts where it would
  /// be had it started there. Unset: on `frame`. Such a cue is given for
  /// the block that takes it, so it never waits.
  std::optional<std::int64_t> origin;

  friend bool operator==(const PlayerCue &, const PlayerCue &) = default;
};

class AudioPlayerPlugin final : public tracktion::Plugin {
public:
  using Ptr = juce::ReferenceCountedObjectPtr<AudioPlayerPlugin>;

  static constexpr const char *xmlTypeName = "linaAudioPlayer";
  static constexpr std::size_t voiceCount = 6;
  static constexpr std::size_t cueCount = 16;
  static constexpr std::size_t stretchSlots = 2;
  /// Output frames worked on at once by the resampler.
  static constexpr std::int64_t pieceFrames = 64;
  /// File frames read at once.
  static constexpr std::int64_t scratchFrames = 4'096;

  explicit AudioPlayerPlugin(const tracktion::PluginCreationInfo &info);
  ~AudioPlayerPlugin() override;

  AudioPlayerPlugin(const AudioPlayerPlugin &) = delete;
  AudioPlayerPlugin &operator=(const AudioPlayerPlugin &) = delete;
  AudioPlayerPlugin(AudioPlayerPlugin &&) = delete;
  AudioPlayerPlugin &operator=(AudioPlayerPlugin &&) = delete;

  static const char *getPluginName() { return "LINA audio player"; }
  static juce::ValueTree create();

  // --- Main thread ---

  /// From the next block on, the track plays `plan`.
  void publish(std::shared_ptr<const TrackPlan> plan);
  /// Where the count-in's hold comes from (live_control.hpp). Before a
  /// playback graph holds the plugin.
  void attachLive(const LiveControl &live) { live_ = &live; }
  /// What was published last; null before the first publication.
  [[nodiscard]] std::shared_ptr<const TrackPlan> published() const;
  /// Playback begins: the first playing block starts every voice anew and
  /// goes back to the arrangement. Call while no graph plays, before the
  /// one for playback is built. Makes used stretchers anew.
  void requestStart();
  /// How many plans are kept alive, the newest included.
  [[nodiscard]] std::size_t plansKept() const { return plans_.kept().size(); }
  /// How many playback graphs have been prepared with this plugin in them.
  [[nodiscard]] std::uint64_t graphsPrepared() const { return graphsPrepared_; }

  // --- Audio thread ---

  /// Says what the track plays from `cue.frame` on. Call on the thread that
  /// runs the track, before its block, or while no graph runs. False when
  /// `cueCount` cues are waiting already.
  bool cue(const PlayerCue &cue) noexcept [[clang::nonblocking]];
  /// Forgets every waiting cue. Same thread as cue().
  void clearCues() noexcept [[clang::nonblocking]];
  /// Puts `cues` in place of every waiting cue, in any order. False, and
  /// nothing changed, when they are more than `cueCount`. Same thread as
  /// cue().
  bool replaceCues(std::span<const PlayerCue> cues) noexcept
      [[clang::nonblocking]];
  /// The slot clip a cue launched that the published plan does not hold
  /// yet: it starts when a plan that holds it comes, where it would be by
  /// then. Unassigned when none waits. Any thread; as of the last block.
  [[nodiscard]] model::ClipId waitingSlotClip() const noexcept;

  /// Voices sounding after the last block, for tests.
  [[nodiscard]] std::size_t activeVoices() const noexcept;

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
  enum class Program : std::uint8_t { Arrangement, Slot, Silence };

  struct Voice {
    bool active{false};
    bool inSlot{false};
    model::ClipId clip;
    std::uint64_t revision{0};
    ClipStream stream;
    Playback playback;
    std::int64_t fadeFrames{1};
    const MediaFile *file{nullptr};
    StretcherPool *pool{nullptr};
    /// The first frame it sounds, the frame it is silent from, and the end
    /// of its clip (endless for a looped slot clip).
    std::int64_t startFrame{0};
    std::int64_t endFrame{0};
    std::int64_t clipEnd{0};
    /// The frame the clip's content starts on: its start in the
    /// arrangement, the cue's frame in a slot.
    std::int64_t origin{0};
    /// When let go early: the fade-out starts here.
    std::int64_t releaseFrame{endless};
    /// A change of gain ramps from `gainFrom` to `playback.gain` over the
    /// edge fade from `gainChanged`.
    float gainFrom{1.0F};
    std::int64_t gainChanged{0};
    /// Stream position at frame `anchor`.
    double position{0.0};
    std::int64_t anchor{0};
    /// Stretched: the slot, the next stream frame to feed, the position in
    /// the stretcher's output at `anchor`, and how many output frames have
    /// been put in the ring.
    int slot{-1};
    std::int64_t fed{0};
    /// Stretched: output frames of the pre-roll still to drop.
    std::int64_t drop{0};
    double outputPosition{0.0};
    std::int64_t produced{0};

    [[nodiscard]] std::int64_t silentFrom() const noexcept;
  };

  struct Block {
    std::int64_t start{0};
    std::int64_t length{0};
    std::span<float> left;
    /// Empty for a buffer of one channel.
    std::span<float> right;
  };

  void resetVoices() noexcept [[clang::nonblocking]];
  void shiftVoices(std::int64_t delta) noexcept [[clang::nonblocking]];
  void rebind(const TrackPlan &plan, std::int64_t now) noexcept
      [[clang::nonblocking]];
  void applyCue(const TrackPlan &plan, const PlayerCue &cue) noexcept
      [[clang::nonblocking]];
  /// After a jump of the playhead from `was` to `now` for the same musical
  /// place: waiting cues move to where their place is now.
  void moveCues(std::int64_t was, std::int64_t now) noexcept
      [[clang::nonblocking]];
  /// Starts the waiting slot clip when `plan` holds it.
  void startWaiting(const TrackPlan &plan, std::int64_t at) noexcept
      [[clang::nonblocking]];
  void startArrangementVoices(const TrackPlan &plan, std::int64_t from,
                              std::int64_t to) noexcept [[clang::nonblocking]];
  /// Starts a voice for `clip` on frame `at`, its content starting on
  /// `origin`, at stream position `position`. False when the clip has
  /// nothing left to play there, or no voice or stretcher is free.
  bool startVoice(const TrackPlan &plan, const ClipPlan &clip,
                  std::int64_t origin, std::int64_t at, double position,
                  std::int64_t clipEnd) noexcept [[clang::nonblocking]];
  /// After an edit or a change of speed, a slot clip that was playing goes
  /// on as it is now, from where it was.
  void carryOver(const TrackPlan &plan, const ClipPlan &clip, Voice &old,
                 std::int64_t now) noexcept [[clang::nonblocking]];
  static void release(Voice &voice, std::int64_t at) noexcept
      [[clang::nonblocking]];
  static void finish(Voice &voice) noexcept [[clang::nonblocking]];
  /// Applies the last of the cues due at `from`, and forgets the others.
  void takeCues(const TrackPlan &plan, std::int64_t from) noexcept
      [[clang::nonblocking]];
  void render(Voice &voice, const Block &block, std::int64_t from,
              std::int64_t to) noexcept [[clang::nonblocking]];
  void renderDirect(Voice &voice, const Block &block, std::int64_t from,
                    std::int64_t to) noexcept [[clang::nonblocking]];
  void renderResampled(Voice &voice, const Block &block, std::int64_t from,
                       std::int64_t to) noexcept [[clang::nonblocking]];
  void renderStretched(Voice &voice, const Block &block, std::int64_t from,
                       std::int64_t to) noexcept [[clang::nonblocking]];
  /// Makes the stretcher's output up to frame `upTo` (exclusive) ready in
  /// the voice's ring.
  void produce(Voice &voice, std::int64_t upTo) noexcept [[clang::nonblocking]];
  /// Sets where the voice stops sounding from its clip's end and its
  /// stream's.
  static void setEnd(Voice &voice) noexcept [[clang::nonblocking]];
  /// Reads `left.size()` stream frames from `index` into two planes.
  void readStream(const Voice &voice, std::int64_t index, std::span<float> left,
                  std::span<float> right) noexcept [[clang::nonblocking]];
  static void mix(const Voice &voice, const Block &block, std::int64_t from,
                  std::span<const float> left,
                  std::span<const float> right) noexcept [[clang::nonblocking]];
  [[nodiscard]] static float envelope(const Voice &voice,
                                      std::int64_t frame) noexcept
      [[clang::nonblocking]];
  [[nodiscard]] static float gainAt(const Voice &voice,
                                    std::int64_t frame) noexcept
      [[clang::nonblocking]];

  // Main thread.
  /// Nothing held until attachLive().
  LiveControl detached_;
  const LiveControl *live_{&detached_};
  std::uint64_t graphsPrepared_{0};
  bool inGraph_{false};
  SincKernel kernel_;

  // Both threads.
  HandOff<const TrackPlan> plans_;
  std::atomic<double> sampleRate_{0.0};
  std::atomic<std::size_t> activeVoices_{0};
  std::atomic<std::uint64_t> waitingReported_{0};

  // Audio thread, or main thread while no graph holds the plugin.
  std::array<Voice, voiceCount> voices_{};
  std::array<PlayerCue, cueCount> cues_{};
  std::size_t cuesWaiting_{0};
  Program program_{Program::Arrangement};
  /// A slot clip launched on frame `waitingFrom_` that no plan held then.
  model::ClipId waiting_;
  std::int64_t waitingFrom_{0};
  /// The number of the plan the voices were last bound to. Plans are told
  /// apart by number: a new plan may sit where a freed one was.
  std::uint64_t boundNumber_{0};
  std::int64_t expected_{0};
  bool running_{false};
  std::vector<float> scratchLeft_;
  std::vector<float> scratchRight_;
  std::vector<float> tailLeft_;
  std::vector<float> tailRight_;
  std::vector<float> outLeft_;
  std::vector<float> outRight_;
  std::vector<float> feedLeft_;
  std::vector<float> feedRight_;
  std::vector<float> feed_;
  std::vector<float> taken_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_AUDIO_PLAYER_HPP
