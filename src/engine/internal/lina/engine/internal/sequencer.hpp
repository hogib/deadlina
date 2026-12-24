// SPDX-License-Identifier: GPL-3.0-or-later
//
// LINA's own sequencer: a plugin first in the chain of every MIDI track that
// plays the track's MIDI clips to the track's instrument
// (docs/design/13-architecture.md, open question 2). The engine is given no
// MIDI clips at all, so an edit of notes or MIDI clips changes nothing in the
// engine's edit and its playback graph is not rebuilt.
//
// Main thread to audio thread. What the track plays is a TrackSequence
// (sequence.hpp), made on the main thread and never changed afterwards. It is
// published by storing a pointer to a publication, which holds the sequence
// and the outlet its messages go out through, in one atomic; the sequence
// carries its own number, which grows with every publication. At the start of
// every block the audio thread loads that pointer, marks the publication as
// in use in a second atomic and loads the pointer again; it uses the
// publication only once the two loads agree, and clears the mark when the
// block is done (hand_off.hpp). The main thread frees every publication but
// the newest and the one marked in use, at every publication and whenever a
// playback graph is prepared or taken down. Both sides store before they
// load, in one total order, so a publication the audio thread is about to use
// is either still current or marked before the main thread looks. At most two
// publications are ever kept, however long the audio thread does not run.
// Nothing is allocated, locked or freed on the audio thread.
//
// What the audio thread does with it is NotePlayer's (note_player.hpp): it
// keeps its own record of the notes it started and ends exactly those. The
// frame a block starts on is the engine's playhead, read from the block's
// edit time. Playback beginning is said by the main thread (requestStart(),
// before the graph is built for play), and the first playing block after
// that chases the notes sounding across its first frame. A sequence made for
// another sample rate than the one the plugin was last prepared with is not
// played.
//
// A new graph that holds the plugin while an older graph still does is
// prepared without touching what the audio thread uses: the engine asks for
// that with initialiseWithoutStopping(), and with initialise() when the
// device's rate or block size has changed. In the second case the newest
// sequence is published again with buffers made for the new graph, and the
// rate the audio thread compares against is the one place that changes.
//
// Its messages reach the instrument through a MidiOutlet (midi_outlet.hpp),
// which hands the engine buffers with room reserved on the main thread. The
// room is worked out from the sequence: the most events in any stretch of one
// block, plus a note-off and a note-on for every pitch, plus room for
// messages that come in from upstream. A sequence that needs more room than
// the outlet has is published with a new outlet. A block that needs more all
// the same is not sent at all: the instrument is told to end every note, the
// sequencer forgets what it started, and the block is counted
// (blocksDropped()). A note may then be missing; none is left hanging.
//
// The session (docs/design/05-session-workflow.md). With each sequence goes
// the track's slot clips (SessionContent). Every block the plugin asks the
// track's scheduler (LaneDriver, session_control.hpp) what the track plays,
// and plays each segment of the plan: the arrangement through NotePlayer, a
// launched slot clip through SlotNotePlayer (slot_notes.hpp). Where one
// source gives way to another, the notes of the old one are ended on the
// frame the new one starts. A block that goes on with the source of the
// block before needs exactly the room it needed before the session
// existed; a track with slot clips gets room for two changes of source and
// two clips in a block. Slot clips are in ticks: they are placed at the rate
// the plugin runs at, so the scheduler goes on (and sees the transport
// stop) also while the newest sequence was made for another rate and the
// arrangement is silent. A publication without session content plays the
// arrangement alone.
//
// Live MIDI (docs/design/09, "Inputs, outputs and monitoring"; 08,
// "Recording"). The plugin keeps the track's input settings and reads the
// MIDI of each block from its input (live_control.hpp). Messages from the
// track's input are recorded for the takes the scheduler starts and ends
// (recorder.hpp), and when the track hears its input (hearsInput()) they go
// to the instrument along with the clips' notes, on channel 1, at most
// `liveRoom` of them per block. Live notes are kept apart from clip notes:
// ending a clip's notes never ends a note the musician holds, a note-off
// whose note-on was not passed on is not passed on either, and when the
// track stops hearing its input, the notes held live are ended and what it
// left latched is put back: the sustain, portamento, sostenuto and soft
// pedals, modulation and expression (as a reset of all controllers would),
// the pitch wheel and channel pressure. Live MIDI on automatic monitoring
// plays over the track's clips.
#ifndef LINA_ENGINE_INTERNAL_SEQUENCER_HPP
#define LINA_ENGINE_INTERNAL_SEQUENCER_HPP

#include "lina/engine/internal/hand_off.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/internal/midi_outlet.hpp"
#include "lina/engine/internal/note_player.hpp"
#include "lina/engine/internal/recorder.hpp"
#include "lina/engine/internal/sequence.hpp"
#include "lina/engine/internal/session_control.hpp"
#include "lina/engine/internal/session_pattern.hpp"
#include "lina/engine/internal/slot_notes.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace lina::engine::internal {

/// The MIDI clips in a track's slots, under one time map. Never changed once
/// made.
struct SessionContent {
  TimeMap time;
  /// Sorted by clip.
  std::vector<SlotClipTiming> timings;
  /// What each clip of `timings` plays, in the same order.
  std::vector<std::shared_ptr<const SessionPattern>> patterns;
};

class SequencerPlugin final : public tracktion::Plugin {
public:
  using Ptr = juce::ReferenceCountedObjectPtr<SequencerPlugin>;

  static constexpr const char *xmlTypeName = "linaSequencer";
  /// Room kept in every block for messages that come in from upstream.
  static constexpr std::size_t incomingRoom = 128;
  /// The most live messages a block passes on, and the room kept for them
  /// and for ending every note held live.
  static constexpr std::size_t liveMessages = 256;
  /// Controllers that latch and are reset when live MIDI stops being heard,
  /// besides the pitch wheel and channel pressure.
  static constexpr std::size_t latchedControllers = 6;
  static constexpr std::size_t liveRoom =
      liveMessages + midiPitchCount + latchedControllers + 2;
  /// The least and the most room a block's buffer is made with, and the
  /// step in which the room grows.
  static constexpr std::size_t leastRoom = 384;
  static constexpr std::size_t mostRoom = 65'536;
  static constexpr std::size_t roomStep = 64;
  /// The block size the room is worked out for until the plugin has been
  /// prepared for a device (docs/design/11-non-functional-requirements.md,
  /// "Audio", rule 7: the largest buffer).
  static constexpr std::int64_t assumedBlockFrames = 4'096;

  explicit SequencerPlugin(const tracktion::PluginCreationInfo &info);
  ~SequencerPlugin() override;

  SequencerPlugin(const SequencerPlugin &) = delete;
  SequencerPlugin &operator=(const SequencerPlugin &) = delete;
  SequencerPlugin(SequencerPlugin &&) = delete;
  SequencerPlugin &operator=(SequencerPlugin &&) = delete;

  static const char *getPluginName() { return "LINA sequencer"; }
  static juce::ValueTree create();

  // --- Main thread ---

  /// From the next block on, the track plays `clips`, worked out for
  /// `sampleRate`, and has the slot clips of `session` (null for none).
  void publish(std::vector<SequencedClip> clips, double sampleRate,
               std::shared_ptr<const SessionContent> session = nullptr);
  /// What was published last of the session; null for none.
  [[nodiscard]] std::shared_ptr<const SessionContent> publishedSession() const;
  /// The track's scheduler. attach() it before a graph holds the plugin.
  [[nodiscard]] LaneDriver &lane() { return lane_; }
  /// Where the track's live input and the record settings come from. Before
  /// a graph holds the plugin.
  void attachLive(const LiveControl &live) { live_ = &live; }
  /// The track's input settings from the next block on.
  void setInputSettings(const TrackInputSettings &settings) {
    inputSettings_.store(settings.pack());
  }
  [[nodiscard]] TrackInputSettings inputSettings() const {
    return TrackInputSettings::unpack(inputSettings_.load());
  }
  /// The track's rings from the next block on (null for none).
  void setRecorder(std::shared_ptr<TakeRecorder> recorder) {
    recorder_.publish(std::move(recorder));
  }
  /// What was published last; null before the first publication.
  [[nodiscard]] std::shared_ptr<const TrackSequence> published() const;
  /// Playback begins: the first playing block chases. Call while no graph
  /// plays, before the one for playback is built.
  void requestStart();
  /// How many playback graphs have been prepared with this plugin in them.
  /// Every graph the engine builds holds every track's plugins, so this
  /// counts the graphs built while the track exists.
  [[nodiscard]] std::uint64_t graphsPrepared() const { return graphsPrepared_; }
  /// How many blocks were not sent for want of room.
  [[nodiscard]] std::uint64_t blocksDropped() const;
  /// How many publications are kept alive, the newest included.
  [[nodiscard]] std::size_t sequencesKept() const {
    return publications_.kept().size();
  }
  /// The room the buffers of the newest publication are made with, and how
  /// many fresh ones are ready for the audio thread.
  [[nodiscard]] std::size_t room() const;
  [[nodiscard]] std::size_t buffersReady() const;
  /// True when every buffer of the newest publication's outlet is held by
  /// the audio thread, ready, or sent back: none is lost. Only while the
  /// audio thread does not run the plugin.
  [[nodiscard]] bool buffersAccountedFor() const;

  juce::String getName() const override { return getPluginName(); }
  juce::String getPluginType() override { return xmlTypeName; }
  juce::String getSelectableDescription() override { return getName(); }
  bool takesMidiInput() override { return true; }

  void initialise(const tracktion::PluginInitialisationInfo &info) override;
  void initialiseWithoutStopping(
      const tracktion::PluginInitialisationInfo &info) override;
  void deinitialise() override;
  void applyToBuffer(const tracktion::PluginRenderContext &context)
      [[clang::nonblocking]] override;

private:
  struct Publication {
    std::shared_ptr<const TrackSequence> sequence;
    std::shared_ptr<const SessionContent> session;
    std::shared_ptr<MidiOutlet> outlet;
  };

  /// Publishes with a new outlet when `newOutlet` is set or the room asks
  /// for one.
  void publish(std::vector<SequencedClip> clips, double sampleRate,
               std::shared_ptr<const SessionContent> session, bool newOutlet);
  /// The block, played from `latest`.
  void play(const Publication &latest,
            const tracktion::PluginRenderContext &context,
            tracktion::MidiMessageArray &out) [[clang::nonblocking]];
  /// The live MIDI of a block: the input's messages for the part of the
  /// device's block this call covers, and whether they are heard.
  struct Live {
    std::span<const LiveMidiEvent> events;
    std::int64_t offset{0};
    std::int64_t length{0};
    TrackInputSettings settings;
    bool heard{false};
  };
  /// What the track's scheduler made of a block: its plan, with the slot
  /// clips and time map it was made from. All null for a publication
  /// without session content.
  struct Scheduled {
    const LanePlan *plan{nullptr};
    const SessionContent *session{nullptr};
    const TimeMap *time{nullptr};
    Live live;
  };
  /// The most messages playLive() sends.
  [[nodiscard]] std::size_t liveBound(const Live &live) const
      [[clang::nonblocking]];
  /// Notes what a channel message passed on leaves latched.
  void latch(std::uint8_t status, int first, int second) [[clang::nonblocking]];
  /// Puts back what live MIDI left latched.
  void resetLatched(double sampleRate, tracktion::MidiMessageArray &out)
      [[clang::nonblocking]];
  /// Passes the block's live messages on, or ends the notes held live and
  /// puts back what they latched.
  void playLive(const Live &live, double sampleRate,
                tracktion::MidiMessageArray &out) [[clang::nonblocking]];
  /// Records the block's live messages for the takes of `plan`.
  void recordLive(const LanePlan &plan, const TimeMap &time,
                  const SequencerBlock &block, const Live &live)
      [[clang::nonblocking]];

  /// The block's messages, sent through a buffer of the outlet, or the
  /// block dropped for want of room.
  void send(const Publication &latest, const TrackSequence *sequence,
            const SequencerBlock &block, const Scheduled &scheduled,
            tracktion::MidiMessageArray &out) [[clang::nonblocking]];
  /// The block, played from `latest` with the plan of the track's
  /// scheduler.
  void playPlan(const Publication &latest, const LanePlan &plan,
                const TrackSequence *sequence, const SessionContent &session,
                const TimeMap &time, const SequencerBlock &block,
                tracktion::MidiMessageArray &out) [[clang::nonblocking]];
  /// The most messages playPlan() sends.
  [[nodiscard]] std::size_t
  planBound(const LanePlan &plan, const TrackSequence *sequence,
            const SessionContent &session, const TimeMap &time,
            const SequencerBlock &block) const [[clang::nonblocking]];
  /// Ends what `sounding_` sounds on `frame`.
  void endCurrent(std::int64_t frame, const SequencerBlock &block,
                  double sampleRate, tracktion::MidiMessageArray &out)
      [[clang::nonblocking]];
  /// The room a block's buffer needs for `sequence` and `session`.
  [[nodiscard]] std::size_t roomFor(const TrackSequence &sequence,
                                    const SessionContent *session) const;
  /// The newest publication's outlet, or null.
  [[nodiscard]] MidiOutlet *outlet() const;

  // Main thread.
  std::uint64_t lastNumber_{0};
  std::uint64_t graphsPrepared_{0};
  std::int64_t blockFrames_{assumedBlockFrames};
  /// Whether a playback graph holds the plugin.
  bool inGraph_{false};

  // Both threads.
  HandOff<const Publication> publications_;
  std::atomic<bool> startPending_{false};
  std::atomic<std::uint64_t> blocksDropped_{0};
  std::atomic<std::uint64_t> inputSettings_{TrackInputSettings{}.pack()};
  /// Where live input comes from: nothing until attachLive().
  LiveControl detached_;
  const LiveControl *live_{&detached_};
  HandOff<TakeRecorder> recorder_;
  /// The rate of the graph last prepared.
  std::atomic<double> sampleRate_{0.0};

  // Audio thread, or main thread while no graph holds the plugin.
  NotePlayer player_;
  SlotNotePlayer slots_;
  /// What the track played last, whose notes a change of source ends.
  LaneSource sounding_{LaneSource::Silence};
  LaneDriver lane_;
  InputCursor cursor_;
  TakeCapture capture_;
  std::array<bool, midiPitchCount> liveSounding_{};
  /// What live MIDI passed on that stays until changed again.
  struct Latched {
    std::array<bool, latchedControllers> controllers{};
    bool bend{false};
    bool pressure{false};

    [[nodiscard]] std::size_t count() const [[clang::nonblocking]];
  };
  Latched latched_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SEQUENCER_HPP
