// SPDX-License-Identifier: GPL-3.0-or-later
//
// The projection (docs/design/13-architecture.md): LINA's document turned
// into the engine's edit, one way. It builds the edit from a project and
// keeps it in step from change sets, and it holds the map from LINA's
// identities to the engine's objects. Nothing is ever read back from the
// edit into the document, and the edit's own undo history is kept empty.
//
// How the edit is laid out:
//   - One engine track per audio, MIDI and return track, in the project's
//     order: audio and MIDI tracks first, then return tracks.
//   - The plugins of an audio or MIDI track are its devices, the strip gain
//     (volume, pan, mute and solo), one send per return track in return
//     order, and a second gain that silences the track's direct output when
//     another track's solo calls for that while the sends keep running. In
//     front of all of them, a MIDI track has LINA's sequencer
//     (sequencer.hpp), and an audio track LINA's session cue plugin
//     (session_cues.hpp) followed by LINA's audio player (audio_player.hpp)
//     and LINA's track input (track_input.hpp).
//   - The plugins of a return track are the engine's bus input, its devices
//     and the strip gain.
//   - The master's devices and its strip gain are the edit's master plugins.
//     The engine's own master volume stays at unity.
//   - No clip of the document is an engine clip. What a MIDI clip plays is
//     worked out here (sequence.hpp) and handed to the sequencer of its track
//     by publish(); a MIDI clip in a session slot is worked out as a pattern
//     placed when it is launched (session_pattern.hpp) and handed over with
//     the track's sequence. What an audio clip plays, in the arrangement or
//     in a slot, is worked out here (audio_plan.hpp) and handed to the audio
//     player of its track by publish(), as one plan per track.
//   - Every audio and MIDI track has the session's scheduler
//     (session_lane.hpp), which takes the track's launch requests from the
//     SessionControl the projection was made with: in the sequencer on a
//     MIDI track, and on an audio track in a plugin of its own just before
//     the audio player (session_cues.hpp), which cues the player.
//   - The engine's tempo is the document's, for the devices that follow it.
//     Its time signature stays at 4/4: nothing in the engine is meant to use
//     it (a beat is a quarter note, the click is off), and a change of it would
//     make the engine rebuild its playback graph.
//
// Every time the engine is given is on a sample frame of the open device
// (time_map.hpp), so the projection has to be told the device's sample rate.
//
// Edits while playing. An edit of notes, of MIDI or audio clips (in the
// arrangement or in slots), of scenes or of the mixer changes nothing in the
// engine's edit that would make it rebuild its playback graph, and neither
// does launching: the projection works out what the tracks it touched play
// now, and the mixer's levels are values the audio thread reads. What the
// sequencer does with a new sequence while playing is NotePlayer's
// (note_player.hpp): a note that has lost its end is ended, and a note that
// an edit puts under the playhead is heard from its next start. What the
// audio player does with a new plan is its own (audio_player.hpp, "Edits
// while playing"). Edits of devices, tracks, sends and the tempo change the
// engine's edit, and the engine rebuilds its graph.
//
// Graph builds. The engine asks for one more rebuild of its graph whenever it
// builds a graph that holds a track without listeners (AudioTrack::addListener,
// called by each track's live MIDI node), which is every graph built from
// nothing, as for play. The projection keeps a listener of its own on every
// engine track, which does nothing, so that the engine never asks.
//
// Audio files. A file is looked at when a clip first uses its path: whether
// it is there, whether it is audio that can be mapped into memory, and what
// its sample rate really is (mediaProblems()). That is not repeated: a file
// that appears on disk later is picked up only when its media reference is
// relinked to another path or the project is set anew. Only uncompressed
// WAV and AIFF files are played, which is what import makes of every format
// (lina/media/import.hpp); a FLAC, MP3 or Ogg Vorbis file that a project
// refers to directly is reported and silent until it is imported. A file at
// another rate than the device's is converted while it plays
// (audio_plan.hpp, Resampled).
//
// Failure. apply() either brings the edit in step or, when anything throws
// on the way, rebuilds the edit from the project it was given and throws
// again. When that rebuild throws too, the projection is not built any more
// and the edit is empty.
//
// Inputs. A track's arm, monitoring and input are handed to the plugin that
// holds its scheduler (the sequencer, the cue plugin) as one word. A track
// that is armed gets the rings it records into (recorder.hpp), made then for
// the device's rate and kept while the track lives; the RecordingWriter
// empties them while the track is armed or a take of it is under way. MIDI
// devices are numbered by name in the LiveControl.
//
// Automation (automation.hpp). Envelopes of volume and pan become the strip's
// gains over time, those of sends the gains of a level plugin before each
// send, and those of device parameters go to the device's binding. Editing a
// point, or suspending an envelope, changes none of the engine's edit. The
// first envelope on a send of a track, and the end of the last, change the
// track's chain, since the level plugins come and go. An envelope without
// points does nothing. A render follows every envelope, also those suspended
// by hand (setSuspended()).
//
// Not projected, and ignored when a change set names them: scenes,
// controller data in MIDI clips, names and colours,
// the loop range and the start marker, launch quantisation.
#ifndef LINA_ENGINE_INTERNAL_PROJECTION_HPP
#define LINA_ENGINE_INTERNAL_PROJECTION_HPP

#include "lina/engine/devices.hpp"
#include "lina/engine/internal/audio_plan.hpp"
#include "lina/engine/internal/audio_player.hpp"
#include "lina/engine/internal/automation.hpp"
#include "lina/engine/internal/device_registry.hpp"
#include "lina/engine/internal/engine_plugins.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/internal/media_file.hpp"
#include "lina/engine/internal/midi_events.hpp"
#include "lina/engine/internal/prefaulter.hpp"
#include "lina/engine/internal/recorder.hpp"
#include "lina/engine/internal/recording_writer.hpp"
#include "lina/engine/internal/sequence.hpp"
#include "lina/engine/internal/sequencer.hpp"
#include "lina/engine/internal/session_control.hpp"
#include "lina/engine/internal/session_cues.hpp"
#include "lina/engine/internal/session_pattern.hpp"
#include "lina/engine/internal/time_map.hpp"
#include "lina/engine/internal/track_input.hpp"
#include "lina/engine/levels.hpp"
#include "lina/engine/project_report.hpp"
#include "lina/model/change_set.hpp"
#include "lina/model/project.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace lina::engine::internal {

class Projection {
public:
  /// The send from one track to one return track.
  struct Send {
    model::TrackId target;
    juce::ReferenceCountedObjectPtr<tracktion::AuxSendPlugin> plugin;
    /// On a track with an automated send: the send's level, just before it,
    /// while the engine's send stays at unity. Null otherwise.
    StripGainPlugin::Ptr level;
  };

  /// Where a gain stage gets its volume or pan from: the envelope to follow
  /// now, or without one a steady value.
  struct LevelSource {
    double steady{0.0};
    const model::Envelope *envelope{nullptr};
  };

  /// What a gain stage was last told to follow. A steady value has one
  /// point. Compared before the curves are worked out, so that an edit of one
  /// envelope costs no work on the others.
  struct FollowedGain {
    TimeMap time;
    std::vector<model::AutomationPoint> volume;
    std::vector<model::AutomationPoint> pan;
  };

  /// The document's levels and envelopes of one track of any kind, kept for
  /// when the sample rate, a render or a suspension changes what they give.
  struct Levels {
    model::MixerStrip mixer;
    bool audible{true};
    std::vector<model::Envelope> automation;
    std::map<const StripGainPlugin *, FollowedGain> followed;
  };

  /// What stands for one audio, MIDI or return track.
  struct TrackEntry {
    model::TrackKind kind{model::TrackKind::Audio};
    tracktion::AudioTrack::Ptr track;
    /// MIDI tracks only: first in the chain, the clips it plays, and the
    /// MIDI clips in the track's slots.
    SequencerPlugin::Ptr sequencer;
    std::set<model::ClipId> midiClips;
    std::set<model::ClipId> slotClips;
    /// Audio tracks only: first in the chain, the session's scheduler, which
    /// cues the player; the player, the clips it plays, and the stretchers
    /// of its plans, made with the first plan that needs them.
    SessionCuePlugin::Ptr cues;
    AudioPlayerPlugin::Ptr player;
    TrackInputPlugin::Ptr trackInput;
    std::set<model::ClipId> audioClips;
    std::shared_ptr<StretcherPool> stretchers;
    StripGainPlugin::Ptr strip;
    /// Audio and MIDI tracks only: the gain after the sends.
    StripGainPlugin::Ptr output;
    /// Return tracks only: where the sends arrive, and the bus they use.
    tracktion::Plugin::Ptr input;
    int bus{-1};
    /// Audio and MIDI tracks only, in return order.
    std::vector<Send> sends;
    Levels levels;
    /// Audio and MIDI tracks that have been armed: their rings.
    std::shared_ptr<TakeRecorder> recorder;
    bool armed{false};
  };

  struct DeviceEntry {
    tracktion::Plugin::Ptr plugin;
    /// Null for a placeholder.
    const DeviceBinding *binding{nullptr};
    /// The device as the document last had it, for making its plugin anew
    /// when a placeholder's plugin becomes known (rebind()).
    model::Device stored;
    /// What the binding was last told to follow; empty for nothing.
    std::optional<DeviceAutomation> followed;
  };

  /// What was found when an audio file was looked at.
  struct FileState {
    /// Empty when the file can be played as the document says.
    std::optional<MediaProblem> problem;
    /// The sample rate found in the file; 0 when it could not be read.
    double sampleRate{0.0};
    /// The file mapped into memory. Null for a file that is not played.
    std::shared_ptr<const MediaFile> file;

    [[nodiscard]] bool playable() const { return file != nullptr; }
  };

  /// What stands for one arrangement clip, or one audio clip in a slot.
  struct ClipEntry {
    model::TrackId track;
    std::variant<MidiClipContent, AudioClipContent> content;
    /// Audio clips only: the file played, whether the clip is in a slot,
    /// and its revision (ClipPlan::revision).
    juce::File file;
    bool inSlot{false};
    /// Audio clips in slots only: the slot it is in.
    model::SlotId slot;
    std::uint64_t revision{0};
    /// MIDI clips only: what the clip plays under the current time map.
    std::shared_ptr<const ClipPlayback> playback;
  };

  /// What stands for one MIDI clip in a slot. An audio clip in a slot is a
  /// ClipEntry.
  struct SlotClipEntry {
    model::TrackId track;
    model::SlotId slot;
    MidiClipContent content;
    std::shared_ptr<const SessionPattern> pattern;
  };

  /// A projection of nothing yet: attach() gives it its edit. Launch
  /// requests reach the tracks it makes through `session`; the requests of
  /// tracks it takes away are taken out of it, and all of them when it is
  /// built anew. Live input and record settings reach them through `live`,
  /// and what they record leaves through `writer`.
  Projection(const DeviceRegistry &devices, SessionControl &session,
             LiveControl &live, RecordingWriter &writer);

  /// The edit to project into. Call once, before anything else.
  void attach(tracktion::Edit &edit) { edit_ = &edit; }

  /// Empties the edit and builds it from `project`. A relative path of a
  /// media reference is resolved against `mediaBase`, which must be an
  /// absolute path (std::invalid_argument otherwise). When anything throws,
  /// the edit is empty and the projection not built.
  void build(const model::Project &project,
             const std::filesystem::path &mediaBase);
  /// Where relative paths start from now on, as for build().
  void setMediaBase(const std::filesystem::path &mediaBase);

  /// Brings the edit in step with `project`, the document after the edit
  /// that `changes` describes. Throws std::logic_error before build(). For
  /// any other failure see "Failure" above.
  void apply(const model::Project &project, const model::ChangeSet &changes);

  /// The sample rate of the device the edit plays on, which must be
  /// positive. Changing it moves every clip onto the new sample grid.
  void setSampleRate(double sampleRate);

  /// Hands the sequencer of every MIDI track, and the audio player of every
  /// audio track, whose clips have changed since the last call what the
  /// track plays now (a tempo or sample rate changes them all). The Engine
  /// calls it at the end of every call that changes the projection, after the
  /// engine's playback graph has been rebuilt for it. With the manual device,
  /// which runs no block in between, the new graph and the new sequences are
  /// taken up by the same block. With a real device the engine may hand the
  /// audio thread the new graph before this runs; the sequencers then play the
  /// old sequences for that block, and NotePlayer reconciles what sounds with
  /// the new sequence at the next block, so no note is left hanging.
  void publish();

  /// Makes the plugin of every placeholder whose plugin the registry now
  /// knows, in the placeholder's place (docs/design/15-plugin-hosting.md,
  /// "Missing plugins", 2). A device whose plugin the registry no longer
  /// knows keeps the plugin it has. True when anything was made.
  bool rebind();

  /// The envelopes suspended by hand from now on: their parameters keep the
  /// values set by hand (doc 06, "Automation", rule 4). Kept until the next
  /// call or build(); an identity that is no envelope does nothing.
  void setSuspended(std::set<model::EnvelopeId> suspended);
  /// The envelopes played as if each were the one value given, as long as
  /// they are not suspended too. Kept as above.
  void setHeld(const std::vector<HeldEnvelope> &held);
  /// While set, every envelope is followed, suspended, held or not.
  void setRendering(bool rendering);

  /// To be called when playback starts anew, with the playback graph down:
  /// the first block played chases the notes sounding across it.
  void playbackStarting();

  /// Lets go of every engine object without touching the edit, which is
  /// about to be destroyed.
  void releaseEngineObjects();

  [[nodiscard]] bool isBuilt() const { return built_; }
  /// True when an audio or MIDI track is armed.
  [[nodiscard]] bool anyArmed() const;
  [[nodiscard]] TimeMap timeMap() const { return {tempo_, sampleRate_}; }

  /// The media references of audio clips, in the arrangement and in slots,
  /// whose file is not as the document says, in order of identity.
  [[nodiscard]] std::vector<MediaReport> mediaProblems() const;

  /// The peaks of every strip since the last call (StripGainPlugin), the
  /// master's last. Empty when not built.
  [[nodiscard]] std::vector<TrackLevel> takeLevels() const;

  /// The MIDI clips that hold more notes than one clip plays
  /// (maxSoundingNotesPerClip) and are silent past that number.
  [[nodiscard]] std::vector<model::ClipId> truncatedClips() const;

  // --- For tests: the map from LINA's identities to engine objects ---

  [[nodiscard]] const std::map<model::TrackId, TrackEntry> &tracks() const {
    return tracks_;
  }
  [[nodiscard]] const std::map<model::DeviceId, DeviceEntry> &devices() const {
    return devices_;
  }
  [[nodiscard]] const std::map<model::ClipId, ClipEntry> &clips() const {
    return clips_;
  }
  [[nodiscard]] const std::map<model::ClipId, SlotClipEntry> &
  slotClips() const {
    return slotClips_;
  }
  [[nodiscard]] const StripGainPlugin::Ptr &masterStrip() const {
    return masterStrip_;
  }
  /// The audio files looked at for the clips in use, by full path.
  [[nodiscard]] const std::map<std::string, FileState> &files() const {
    return files_;
  }
  /// Loads the pages of the files mapped (prefaulter.hpp).
  [[nodiscard]] const Prefaulter &prefaulter() const { return prefaulter_; }

private:
  struct Pending;

  /// Listens to an engine track and does nothing (see "Graph builds").
  class QuietListener final : public tracktion::AudioTrack::Listener {
  public:
    void injectLiveMidiMessage(
        [[maybe_unused]] tracktion::AudioTrack &track,
        [[maybe_unused]] const tracktion::MidiMessageWithSource &message,
        [[maybe_unused]] bool &wasUsed) override {}
    void recordedMidiMessageSentToPlugins(
        [[maybe_unused]] tracktion::AudioTrack &track,
        [[maybe_unused]] const juce::MidiMessage &message) override {}
  };

  void applyChanges(const model::Project &project,
                    const model::ChangeSet &changes);
  void buildAll(const model::Project &project);
  void clear();
  void setEngineDefaults();
  void setTiming(const model::Project &project);

  void createMissingTracks(const model::Project &project);
  void removeGoneTracks(const model::Project &project);
  void orderTracks(const model::Project &project);

  void syncChains(const model::Project &project,
                  const std::set<model::TrackId> &only, bool all);
  void syncChain(const model::Project &project, const model::Track &track);
  void syncMasterChain(const model::Track &master);
  tracktion::Plugin *deviceFor(const model::Device &device,
                               tracktion::PluginList &list);
  void syncSends(const model::Project &project, TrackEntry &entry);
  void syncDevices(const model::Project &project,
                   const std::set<model::DeviceId> &devices);
  void syncDevice(const model::Device &device);
  static void setBypassed(tracktion::Plugin &plugin, bool bypassed);
  void removeDevice(model::DeviceId device);
  void syncMixer(const model::Project &project);
  /// Takes over the envelopes of the tracks named, or of all.
  void syncAutomation(const model::Project &project,
                      const std::set<model::TrackId> &only, bool all);
  /// Hands every gain stage and device what it follows now.
  void followAll();
  void followTrack(TrackEntry &entry);
  /// Gives `plugin` its steady gains, and the envelopes to follow over them.
  void follow(Levels &levels, StripGainPlugin &plugin, StereoGain steady,
              const LevelSource &volume, const LevelSource &pan);
  void followStrip(Levels &levels, StripGainPlugin &plugin);
  void followDevices(const std::vector<const model::Envelope *> &automation);
  /// The envelope to play a target by now, or null.
  [[nodiscard]] const model::Envelope *
  active(const std::vector<model::Envelope> &automation,
         const model::AutomationTarget &target) const;
  /// What to play `envelope` by: itself, the value it is held at, or null.
  [[nodiscard]] const model::Envelope *
  played(const model::Envelope &envelope) const;
  void syncInputs(const model::Project &project,
                  const std::set<model::TrackId> &only, bool all);
  void syncInput(const model::Track &track, TrackEntry &entry);
  /// Rings for `entry`'s track at the current rate.
  void makeRecorder(model::TrackId id, TrackEntry &entry);
  void forgetRecorder(const TrackEntry &entry);

  void syncClips(const model::Project &project,
                 const std::set<model::ClipId> &clips);
  void syncClip(const model::Project &project, const model::Track &track,
                const model::Clip &clip, bool inSlot);
  void removeClip(model::ClipId clip);
  /// Takes out what stands for a clip in clips_ (an arrangement clip, or
  /// an audio clip in a slot), or for a MIDI clip in a slot.
  void removeEntry(model::ClipId clip);
  void removeSlotClip(model::ClipId clip);
  /// A clip in `slot` of `track`: a MIDI clip's pattern, or the slot an
  /// audio clip (planned by syncClip()) is in.
  void syncSlotClip(const model::Track &track, model::SlotId slot,
                    const model::Clip &clip);
  /// Every audio and MIDI track publishes again, as after a change of the
  /// time map.
  void republishAll();
  void setFile(ClipEntry &entry, const juce::File &file);
  void syncAudioClip(model::ClipId id, ClipEntry &entry,
                     const model::Track &track, AudioClipContent content,
                     bool inSlot);
  void syncMidiClip(model::ClipId id, ClipEntry &entry,
                    const model::Track &track, MidiClipContent content);
  /// Takes a MIDI clip off the track it was on.
  void leaveTrack(model::ClipId id, const ClipEntry &entry);
  void placeClip(model::ClipId id, ClipEntry &entry);
  /// What an audio track's scheduler needs of its slot clips now.
  [[nodiscard]] std::shared_ptr<const CueContent>
  cueContent(const TrackEntry &entry) const;
  /// The plan of an audio track's clips as they are now.
  [[nodiscard]] std::shared_ptr<const TrackPlan> planTrack(TrackEntry &entry);
  void placeAllClips();
  void relink(const model::Project &project,
              const std::set<model::MediaId> &media);
  [[nodiscard]] juce::File mediaFile(const model::MediaReference &media) const;
  const FileState &fileState(const juce::File &file);
  void forgetUnusedFiles();

  tracktion::Edit *edit_{nullptr};
  const DeviceRegistry *registry_;
  SessionControl *session_;
  LiveControl *live_;
  RecordingWriter *writer_;
  bool built_{false};
  double sampleRate_{48'000.0};
  model::Tempo tempo_;
  std::filesystem::path mediaBase_;

  std::map<model::TrackId, TrackEntry> tracks_;
  std::map<model::DeviceId, DeviceEntry> devices_;
  std::map<model::ClipId, ClipEntry> clips_;
  std::map<model::ClipId, SlotClipEntry> slotClips_;
  StripGainPlugin::Ptr masterStrip_;
  model::TrackId masterId_;
  Levels masterLevels_;
  std::set<model::EnvelopeId> suspended_;
  /// Each with one point: the value it is held at.
  std::map<model::EnvelopeId, model::Envelope> held_;
  bool rendering_{false};
  std::uint64_t nextGain_{1};
  std::map<std::string, FileState> files_;
  /// True when the set of files that audio clips play may have changed.
  bool filesChanged_{false};
  /// The MIDI and audio tracks whose clips changed since the last publish().
  std::set<model::TrackId> unpublished_;
  std::uint64_t nextRevision_{1};
  std::uint64_t nextPlan_{1};
  int nextBus_{0};
  QuietListener quietListener_;
  /// Last, so that it stops first.
  Prefaulter prefaulter_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_PROJECTION_HPP
