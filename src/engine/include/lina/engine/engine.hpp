// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_ENGINE_ENGINE_HPP
#define LINA_ENGINE_ENGINE_HPP

#include "lina/engine/audio_buffer.hpp"
#include "lina/engine/devices.hpp"
#include "lina/engine/levels.hpp"
#include "lina/engine/plugin_catalog.hpp"
#include "lina/engine/project_report.hpp"
#include "lina/engine/recording.hpp"
#include "lina/engine/session.hpp"
#include "lina/model/change_set.hpp"
#include "lina/model/project.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lina::engine {

namespace internal {
struct TracktionAccess;
} // namespace internal

/// How an Engine is set up. Fixed for the lifetime of the Engine.
struct EngineConfig {
  /// Folder for the engine's settings, caches and temporary files. Created if
  /// it does not exist. The one thing the engine writes elsewhere is the set
  /// of LV2 specification files that its plugin host unpacks into the system
  /// temporary directory (TMPDIR) at start-up.
  std::filesystem::path storageFolder;

  /// Threads that process audio, counting the one that calls into the engine.
  /// With 1 the whole graph runs on the calling thread. The engine never
  /// uses more than the machine has processors.
  int audioThreads = 1;
};

/// Sample rate and block size of a stream of audio.
struct StreamFormat {
  double sampleRate = 48000.0;
  int blockSize = 512;

  friend bool operator==(const StreamFormat &, const StreamFormat &) = default;
};

/// An output device of the machine's sound system, as listSystemDevices()
/// found it.
struct SystemDeviceInfo {
  /// What the device is called, and what openSystemDevice() is given to open
  /// it.
  std::string name;
  /// The device the sound system names as its default. At most one is.
  bool isDefault = false;
  /// What the device offers. Empty when it could not be asked, for example
  /// because another application holds it.
  std::vector<double> sampleRates;
  std::vector<int> blockSizes;
};

/// What openSystemDevice() is to open.
struct SystemDeviceRequest {
  /// One of the names listSystemDevices() gives, or empty for the sound
  /// system's default device.
  std::string name;
  /// The format wanted. The device runs at the nearest it offers.
  StreamFormat format;
  /// Opens the inputs of the device of the same name as well, every channel
  /// it has, when the sound system lists one: what tracks record and
  /// monitor. Opening an input may show the desktop's "microphone in use"
  /// sign.
  bool inputs = false;
};

/// The system device that is open, as it runs.
struct SystemDevice {
  std::string name;
  /// What the device runs at, which may differ from what was asked for.
  StreamFormat format;
  /// Frames between a frame leaving the engine and its being heard, as the
  /// device reports them: the device's own buffers, not counting whatever
  /// the sound system behind it adds.
  std::int64_t outputLatency = 0;
  /// The input channels opened (0 without inputs), and the frames between a
  /// sound arriving at one and the engine being handed it, as the device
  /// reports them.
  int inputChannels = 0;
  std::int64_t inputLatency = 0;

  friend bool operator==(const SystemDevice &, const SystemDevice &) = default;
};

/// Where playback is, as the device that runs it last told. Cheap enough to
/// read once per frame of the interface.
struct Playhead {
  /// The transport plays and its device has not failed (isPlaying()).
  bool playing = false;
  /// The frame the next block processes: how far the engine has got. Frames
  /// count from the start of the edit at the device's sample rate. After a
  /// change of tempo it is the engine's own position, which keeps its
  /// musical place (docs/design/04-transport-and-musical-time.md).
  std::int64_t frame = 0;
  /// The frame being heard now: `frame` less the device's output latency
  /// and the delay being compensated (Engine::compensatedDelay()), or less the
  /// frames processed since playback started where those are fewer, so that it
  /// never runs back before the start. Equal to `frame` while neither delays
  /// anything, as on a manual device opened without delays.
  std::int64_t audibleFrame = 0;
  /// Blocks the device has run since it was opened. A count that stands
  /// still while playing is a device that has stopped calling.
  std::uint64_t blocks = 0;
  /// Frames of the count-in still to play (Engine::play()); `frame` stays on
  /// the start frame meanwhile.
  std::int64_t countIn = 0;

  friend bool operator==(const Playhead &, const Playhead &) = default;
};

/// A stretch of the edit to render offline. Positions count sample frames at
/// `format.sampleRate` from the start of the edit.
struct RenderRequest {
  StreamFormat format;
  std::int64_t startFrame = 0;
  std::int64_t frameCount = 0;
};

/// The playback engine and the one edit it plays.
///
/// Audio leaves an Engine in three ways, always as `outputChannelCount`
/// channels:
///   - a system device: an output device of the machine's sound system,
///     which runs by itself, on a thread of its own, and plays what it is
///     given (openSystemDevice());
///   - the manual device, which hands out exactly the frames that process()
///     is asked for, on the calling thread, and plays nothing;
///   - an offline render, which is the manual device run for the caller.
/// At most one device is open: opening either kind closes whichever was
/// open. The two kinds run the same code. A system device takes the blocks
/// of its own block size and hands them to the engine exactly as process()
/// does, so for the same edit and the same blocks the two produce the same
/// samples, bit for bit. An Engine does not look at the machine's sound
/// system until a system device is listed or opened.
///
/// Threads: an Engine is created, used and destroyed on the message thread,
/// while a MessageThread exists. A system device runs the playback graph on
/// its own thread. What LINA does there never waits for the message thread:
/// the run that play() starts and the playhead (playhead()) pass between
/// the two through atomics, read on the device's thread with a single try.
///
/// Errors come in two kinds, and every function keeps to this:
///   - A call that the program should not have made throws. A wrong thread
///     or a missing MessageThread and a call that needs a device (or the
///     manual device) when none is open throw std::logic_error; a format,
///     frame or count out of range throws std::invalid_argument.
///   - A failure of the outside world, such as a file that cannot be written
///     or a sound device that cannot be opened, is returned as
///     std::unexpected with a description.
class Engine {
public:
  static constexpr int outputChannelCount = 2;

  /// The longest stretch one render may cover, in frames. A 32-bit float WAV
  /// file of that length stays below the 4 GiB limit of the format.
  static constexpr std::int64_t maxRenderFrameCount = 500'000'000;

  /// Throws std::invalid_argument if the storage folder is empty.
  explicit Engine(const EngineConfig &config);
  ~Engine();

  Engine(const Engine &) = delete;
  Engine &operator=(const Engine &) = delete;
  Engine(Engine &&) = delete;
  Engine &operator=(Engine &&) = delete;

  /// Makes the engine play `project`: empties the edit and builds it anew
  /// from the document (docs/design/13-architecture.md, "The projection").
  /// The engine keeps no reference to `project`. A media reference with a
  /// relative path ("media/kick.wav") starts from `mediaBase`, the project's
  /// folder, which must be an absolute path (std::invalid_argument otherwise).
  ///
  /// What is played of a document: the tempo, audio, MIDI and return tracks
  /// and the master with volume, pan, mute, solo and sends, devices whose
  /// plugin the engine knows (any other passes its input through),
  /// arrangement clips, and clips in slots when they are launched
  /// (launchClip()). Audio clips are played by LINA's own audio player,
  /// following the tempo as they ask (stretched, repitched, transposed),
  /// with short fades at their edges and crossfades at loop joins that step
  /// (docs/design/06 and 07); an audio clip in a slot is cued to it by the
  /// track's session scheduler. Automated parameters follow their envelopes
  /// (setAutomationSuspended()). Controller data is not played yet.
  ///
  /// With a device open, the playback graph is brought up to date before
  /// this returns, as after applyChanges().
  ///
  /// `project` must keep the document's rules (model::validate), as the
  /// project of a Document always does. Where the engine depends on a rule
  /// that is broken, this throws std::invalid_argument. Whatever is thrown,
  /// the engine then has no project and an empty edit.
  void setProject(const model::Project &project,
                  const std::filesystem::path &mediaBase);

  /// Where relative media paths start from now on, as for setProject(): the
  /// project was saved into a folder. Files found already are not looked for
  /// again.
  void setMediaBase(const std::filesystem::path &mediaBase);

  /// Brings the edit in step with an edit of the document. `changes` is
  /// what Document::apply, commit, undo or redo returned, and `project` the
  /// document after it; every change set must be passed on, in order.
  ///
  /// The call is complete in itself. With a device open, the playback graph
  /// is up to date when it returns: a stream that is playing goes on with
  /// the changed document from the next block, a note that the edit left
  /// without an end is ended, and nothing is left for the engine to do later
  /// from a timer. On a system device the new graph is taken up by the
  /// device's next block. Without a device the edit is brought in step and
  /// the graph is built when playback starts.
  ///
  /// Throws std::logic_error before setProject(). Every other exception
  /// means that a part of the program the engine relies on is broken (a
  /// plugin binding that throws or names a plugin that cannot be made, a
  /// project that breaks the document's rules). The engine then rebuilds
  /// the edit from `project` and throws the exception again; if the rebuild
  /// fails as well, the engine has no project and an empty edit, which
  /// hasProject() tells.
  void applyChanges(const model::Project &project,
                    const model::ChangeSet &changes);

  /// True while the engine plays a project: after a setProject() that did
  /// not throw, until a failure leaves the engine without one.
  [[nodiscard]] bool hasProject() const;

  /// The media references of audio clips, in the arrangement and in slots,
  /// whose file is not as the document says: missing, not audio, in a format
  /// that is not played, or at another sample rate than the reference states. A
  /// file is looked at when a clip first uses its path, not again later.
  [[nodiscard]] std::vector<MediaReport> mediaProblems() const;

  /// The MIDI clips of the arrangement that would play more notes than the
  /// engine plays of one clip (250,000, counting every repetition of a
  /// loop) and are silent from there on.
  [[nodiscard]] std::vector<model::ClipId> truncatedClips() const;

  /// Attaches the edit to a device that produces audio only when process() is
  /// called. Replaces a manual or system device that is already open.
  /// Playback is stopped afterwards. `options` give it inputs and the
  /// delays a sound device would report.
  void openManualDevice(const StreamFormat &format,
                        const ManualDeviceOptions &options = {});

  /// Detaches the edit from the manual device. Does nothing without one,
  /// and leaves a system device alone.
  void closeManualDevice();

  [[nodiscard]] bool hasManualDevice() const;

  /// The output devices of the machine's sound system. On Linux that is
  /// ALSA: the PCM devices `aplay -L` lists, less its "default:",
  /// "sysdefault:", "plughw:" and "null" entries, each named by the
  /// description ALSA gives it. The default is ALSA's "default" device,
  /// failing that "pipewire" and then "pulse"; on a desktop that runs
  /// PipeWire or PulseAudio each goes through the sound server and shares
  /// the sound card with other applications. No other device is ever taken
  /// for the default, so there may be none. Each device is briefly opened
  /// to ask what it offers. The sound system is looked at once per Engine:
  /// devices that appear later are not listed.
  [[nodiscard]] std::vector<SystemDeviceInfo> listSystemDevices();

  /// Opens an output device of the machine's sound system and attaches the
  /// edit to it; the device runs from then on, playing silence until
  /// play(). Whatever device was open is closed first, also when this
  /// fails or throws. Playback is stopped afterwards. With no name, the
  /// default device of listSystemDevices() is opened; a sound system
  /// without one is a failure.
  ///
  /// The device runs at the sample rate it offers that is nearest to the
  /// one asked for, and likewise for the block size (a tie goes to the
  /// larger); what it obtained is returned and systemDevice() tells it
  /// later. Failing to open is a failure of the outside world and is
  /// returned: no device, no device of that name, a device that is held by
  /// another application, offers nothing or refuses the format, or there is
  /// no sound system at all (a build without ALSA). The engine
  /// then has no device. A format that is not positive throws
  /// std::invalid_argument. The first device an Engine opens blocks for
  /// about 0.2 s of real time (see play()).
  [[nodiscard]] std::expected<SystemDevice, std::string>
  openSystemDevice(const SystemDeviceRequest &request);

  /// Stops the system device and detaches the edit from it. Does nothing
  /// without one, and leaves the manual device alone.
  void closeSystemDevice();

  /// The system device that is open, or nothing.
  [[nodiscard]] std::optional<SystemDevice> systemDevice() const;

  /// Set once the open system device has said that it failed: through
  /// JUCE's device callback it reported an error, or that it stopped by
  /// itself. The device stays open, its blocks go on running and it plays
  /// silence; isPlaying() is false from then on. Opening a device again
  /// clears it.
  ///
  /// JUCE's ALSA device never says so: when a read or write fails (a card
  /// unplugged, the sound server gone) its thread just ends. Such a device
  /// is not seen here; it is one whose Playhead::blocks stands still, which
  /// is for the caller to watch.
  [[nodiscard]] std::optional<std::string> systemDeviceFailure() const;

  /// Rebuilds the playback graph from the edit as it is now and starts
  /// playback at `startFrame`, counted at the device's sample rate. When the
  /// arrangement's record switch is on and a track is armed, or a slot was
  /// asked to record while the transport was stopped, the count-in
  /// (setCountIn()) plays first: its clicks, counted from the bar
  /// `startFrame` lies in, with live input heard and every clip waiting;
  /// playback starts on `startFrame` exactly after it.
  /// Otherwise, on the
  /// manual device that is the first frame of the next process() call, on a
  /// system device the first frame of the next block it runs. Every device
  /// in the edit starts from its initial state: nothing of an earlier run is
  /// heard. A note of a MIDI clip that is sounding at `startFrame` starts on
  /// that frame (docs/design/08-midi-clips-and-note-editing.md, "Playback",
  /// rule 3). Needs a device, of either kind.
  ///
  /// The first play() or render of an Engine blocks for about 0.2 s of real
  /// time on the manual device: the engine underneath waits that long for a
  /// device that is not running by itself when its playback context is
  /// made. That happens once per Engine; nothing here waits or sleeps after
  /// it. With a system device the context is made, and the wait taken, by
  /// the first openSystemDevice() instead, before the device runs.
  void play(std::int64_t startFrame = 0);

  /// Stops playback. The device goes on running blocks, of silence and of
  /// whatever the devices in the edit emit while stopped.
  void stop();

  /// The transport plays, and the system device, if that is what is open,
  /// has not failed.
  [[nodiscard]] bool isPlaying() const;

  /// Where playback is (see Playhead), for the message thread to read as
  /// often as once per frame of the interface. The device's thread leaves
  /// it after every block, through atomics: reading it never blocks or
  /// delays audio. On a system device it is ahead of the frames heard by
  /// up to a block plus the output latency; `audibleFrame` allows for the
  /// latency. Right after play() it reads the start frame until the device
  /// has run a block. Without a device, and after a render, it is at the
  /// start of the edit.
  [[nodiscard]] Playhead playhead() const;

  /// How loud every audio, MIDI and return track and the master have been
  /// since the last call: the highest level that left each strip, after its
  /// volume, pan, mute and solo. Cheap enough for every frame of the
  /// interface; the audio thread leaves the figures in atomics and is never
  /// waited for. A peak is told once, however long ago the last call was.
  /// Renders leave nothing here. The master comes last. Empty without a
  /// project.
  [[nodiscard]] std::vector<TrackLevel> takeLevels();

  /// The delay being compensated: how many frames late everything leaves the
  /// playback graph so that all tracks stay aligned with the one whose
  /// devices delay it most, return tracks and the master included
  /// (docs/design/09-mixer-routing-and-devices.md, "Delay compensation",
  /// rule 4). Of the graph made last: 0 without a device, and on the manual
  /// device before the first play(). Follows a plugin that changes its delay.
  [[nodiscard]] std::int64_t compensatedDelay() const;

  /// Makes the playback graph match the edit as it is now, without stopping:
  /// the playhead stays where it is and every device that is still in the
  /// edit keeps its state. The new graph is in use from the next block that
  /// the device runs. Needs a device, of either kind; before the first
  /// play() there is no graph yet and nothing to do.
  ///
  /// For edits made to the engine's edit by hand. setProject() and
  /// applyChanges() do this themselves.
  ///
  /// The engine does the same on its own some time after an edit changes,
  /// from a timer on the message thread; this does it now, and that timer
  /// then has nothing left to do.
  void syncGraph();

  /// Runs the manual device for `frameCount` frames, in blocks of the device's
  /// block size plus one shorter block if the count does not divide, and
  /// returns what it produced. Uses no clock and does not sleep: the stream
  /// advances by exactly the frames asked for. Needs the manual device; a
  /// system device runs by itself.
  [[nodiscard]] AudioBuffer process(std::int64_t frameCount);

  /// process(), with `input` arriving at the device's inputs meanwhile.
  /// Each channel given must hold at least `frameCount` samples, and MIDI
  /// messages must be sorted and within the call (std::invalid_argument
  /// otherwise).
  [[nodiscard]] AudioBuffer process(std::int64_t frameCount,
                                    const ManualInput &input);

  /// Renders `request.frameCount` frames of the edit from
  /// `request.startFrame` and returns them.
  ///
  /// A render is, by definition and by construction, what block-driven
  /// playback gives: a manual device is opened with `request.format`, play()
  /// starts at `request.startFrame` and process() runs for the frames asked
  /// for. So a render that starts part-way into the edit is not a slice of a
  /// render from the beginning. Devices start from their initial state at
  /// `startFrame`: a note that is held across it starts again there, and the
  /// tail of a delay or reverb fed before it is absent.
  ///
  /// A render ignores the session: it plays the arrangement of every track,
  /// as if no slot clip were playing and no track had been taken over, and
  /// leaves the session's state as it was (remembered clips, suspended
  /// tracks, waiting requests).
  ///
  /// Works with and without a device open, of either kind, and whatever its
  /// format is. Afterwards playback is stopped. A manual device that was
  /// open is open again with its own format, as after openManualDevice(): a
  /// stream that was playing does not resume and has to be started with
  /// play(). A system device stays open but is detached for the length of
  /// the render, playing silence, and is attached again afterwards with its
  /// format, as after openSystemDevice(). The render itself runs on the
  /// calling thread exactly as without a device, so its samples do not
  /// depend on what was open.
  ///
  /// Throws std::invalid_argument unless `startFrame` is at least 0 and
  /// `frameCount` is between 1 and maxRenderFrameCount.
  [[nodiscard]] AudioBuffer renderOffline(const RenderRequest &request);

  /// Like renderOffline, but writes a 32-bit floating-point WAV file instead
  /// of holding the audio in memory.
  ///
  /// The audio goes to a temporary file next to `file`, named `file` plus
  /// ".lina-partial", which takes the place of `file` only when it is
  /// complete. On failure an existing `file` is left as it was and the
  /// temporary file is removed. Folders leading to `file` are created.
  [[nodiscard]] std::expected<void, std::string>
  renderToWavFile(const RenderRequest &request,
                  const std::filesystem::path &file);

  /// A render taken piece by piece, for as long a stretch as is wanted: an
  /// export (docs/design/06, "Export"). It plays what renderOffline() plays
  /// from the same start frame, but for one thing: where devices delay the
  /// edit, what they delay it by is left out, so that the first frame is
  /// the start frame's sound (docs/design/09, "Delay compensation", rule
  /// 2).
  ///
  /// While the object lives the engine is in the render, as during
  /// renderOffline(), also between the calls: the caller's device is
  /// detached or closed and comes back when the object goes. Opening and
  /// closing devices, playing, process() and other renders throw
  /// std::logic_error meanwhile. Edits are followed, and heard in what is
  /// rendered after them.
  ///
  /// Used and destroyed on the message thread, before the engine.
  class Render final {
    class State;

  public:
    /// Made by startRender().
    explicit Render(std::unique_ptr<State> state);
    ~Render();
    Render(const Render &) = delete;
    Render &operator=(const Render &) = delete;
    Render(Render &&) = delete;
    Render &operator=(Render &&) = delete;

    /// The next `frameCount` frames, from 1 to maxRenderFrameCount. Run in
    /// blocks of the format's block size and a shorter one for the rest, so
    /// two renders are alike when they are asked for the same pieces.
    /// Throws std::runtime_error when the engine stopped underneath it.
    [[nodiscard]] AudioBuffer next(std::int64_t frameCount);

  private:
    friend class Engine;
    std::unique_ptr<State> state_;
  };

  /// Begins a render at `startFrame`, counted at `format.sampleRate`.
  /// Throws std::invalid_argument unless it is at least 0.
  [[nodiscard]] std::unique_ptr<Render> startRender(const StreamFormat &format,
                                                    std::int64_t startFrame);

  // --- The session (docs/design/05-session-workflow.md) ---
  //
  // Requests to launch and stop slot clips. Each is posted to the audio
  // thread and taken by the first block that runs after it; none waits for
  // it. `project` is the document as it is now, as the engine was last given
  // it (setProject(), applyChanges()); launch quantisation and the time
  // signature are read from it. A request names objects of the document; one
  // that is not there, or of the wrong kind, throws std::invalid_argument.
  //
  // While the transport plays, a launch or stop takes effect on the first
  // launch boundary at or after the first frame of the block that takes it:
  // a multiple of the launch quantisation interval from the start of the
  // arrangement, under the time signature (docs/design/04, "Quantisation
  // grids"). The boundary is kept in ticks: a change of tempo before it
  // moves it with the music. While the transport is stopped, a request is
  // about the next start: a launch makes its clip start on the first frame
  // played, a stop forgets the clip that would (doc 05, "Transport stop and
  // restart"). Starting the transport for a launch made while stopped (doc
  // 05, "Launching and stopping", rule 7) is for the caller.
  //
  // Audio and MIDI tracks take requests by the same rules; return tracks
  // and the master have no slots.

  /// Launches a clip in a slot, on its own launch quantisation or the
  /// project's. Launching the clip that is queued changes nothing; launching
  /// the clip that plays starts it again.
  void launchClip(const model::Project &project, model::ClipId clip);

  /// Launches every clip in the scene's row on one boundary of the
  /// project's launch quantisation; tracks whose slot in the scene is empty
  /// stop (doc 05, "Scenes"). One request for every track, taken by all of
  /// them in the same block.
  void launchScene(const model::Project &project, model::SceneId scene);

  /// Stops the clip that plays on an audio or MIDI track at the next
  /// boundary of the project's launch quantisation, and cancels a queued
  /// launch at once.
  void stopTrack(const model::Project &project, model::TrackId track);

  /// stopTrack() for every audio and MIDI track, in one request. While
  /// stopped, nothing starts again with the transport.
  void stopAllClips(const model::Project &project);

  /// Hands one track (or with no track, every track) back to its
  /// arrangement, at once: the clip that plays stops and the arrangement
  /// plays from where the playhead is (doc 05, "Session and arrangement on
  /// the same track", rule 4).
  void backToArrangement(const model::Project &project,
                         std::optional<model::TrackId> track);

  /// The number of the latest session request; 0 before the first. Every
  /// request up to it has reached a track once its TrackSession::request is
  /// at least that.
  [[nodiscard]] std::uint64_t sessionRequests() const;

  /// The session state of every audio and MIDI track, in order of
  /// identity, as the audio thread last left it, cheap enough for every
  /// frame of the interface. It is read through seqlocks: the read retries
  /// while a block writes a track's state, and the audio thread never waits
  /// for it. Empty without a project. A track changes only when blocks run:
  /// on the manual device, when process() is called.
  [[nodiscard]] std::vector<TrackSession> sessionState() const;

  // --- Automation (docs/design/06, "Automation") ---
  //
  // Volume, pan, sends and the parameters of devices follow the document's
  // envelopes while playing and in renders, on the exact frame of every
  // point, aligned with the audio where devices before them delay it
  // (docs/design/09, "Delay compensation", rule 2). While the transport is
  // stopped they stand at the values of its place. Editing points rebuilds no
  // playback graph.

  /// The envelopes that are not followed from now on, because the user moved
  /// their controls by hand: their parameters are at the values the document
  /// stores for them. Replaces the envelopes given before; setProject()
  /// forgets them. Not part of the document, and a render follows every
  /// envelope whatever is given here.
  void setAutomationSuspended(const std::vector<model::EnvelopeId> &envelopes);

  /// The envelopes whose parameters stand still from now on, each at the
  /// value given, because the session has taken their track over. As above
  /// in all else; an envelope suspended by hand is suspended all the same.
  void setAutomationHeld(const std::vector<HeldEnvelope> &envelopes);

  // --- Hosted plugins (docs/design/15-plugin-hosting.md) ---
  //
  // A device whose plugin is in the catalog (setPluginCatalog()) is played
  // by that plugin, VST3 or LV2, running in this process. Any other device
  // is a placeholder that passes its input through (deviceProblems() says
  // which). What the document stores for a device is handed to its plugin
  // when the plugin is made and whenever it changes: first its state, read
  // through the StateLoader, then the parameter values set from LINA, by
  // the plugin's own parameter identifier; a value for a parameter the
  // plugin does not have is ignored. Nothing the plugin does is written into
  // the document by the engine: the caller pulls the state
  // (pullDeviceState()) and stores it by a command. A state reference that
  // names what the plugin itself last gave is not handed back to it.
  //
  // A built-in device (built_in_devices.hpp) needs no catalog. It is handed
  // its state and parameter values in the same way and answers
  // deviceProblems() and deviceParameters() as a hosted one does; it never
  // changes by itself, so it has no state to pull, and it has no editor
  // window. Its parameters and its bypass switch change without a click and
  // without touching the playback graph.
  //
  // A device that is not hosted, or whose plugin could not be made, has no
  // state, parameters or editor to give: the calls below then give nothing,
  // or an error.

  /// The plugins devices can stand for from now on, as a scan found them
  /// (PluginScanner). A placeholder whose plugin is now in the catalog is
  /// made into that plugin at once, in its place in the chain, without the
  /// project being set anew (doc 15, "Missing plugins", 2), and the playback
  /// graph follows as after applyChanges(). A device whose plugin is no
  /// longer in the catalog keeps running until its project is set anew.
  void setPluginCatalog(const PluginCatalog &catalog);

  /// How the stored state of a device is read. Without one, a device that
  /// refers to state runs without it and says so (deviceProblems()). Set it
  /// before setProject() for the project it reads from. State that could
  /// not be read before is tried again with the new loader; a device also
  /// tries again with its next change.
  void setStateLoader(StateLoader loader);

  /// The devices of the project that do not play as the document says: a
  /// placeholder for a plugin that is not in the catalog, a plugin that
  /// could not be made, state that could not be read. In order of identity.
  [[nodiscard]] std::vector<DeviceProblem> deviceProblems() const;

  /// The state of a device's plugin as the plugin gives it now, asked of the
  /// plugin on this thread. Nothing for a device that is not hosted. Clears
  /// the device from devicesWithChangedState().
  [[nodiscard]] std::optional<std::string>
  pullDeviceState(model::DeviceId device);

  /// The hosted devices whose plugin reported a change of its own (of its
  /// state, its program or a parameter, as from its editor) since its state
  /// was last pulled or since it was made, with how many reports so far;
  /// values LINA hands over do not count, and a change reported before
  /// they were handed over stays. In order of identity. The caller pulls
  /// their state and stores what differs (doc 15, "Plugin state", 2).
  [[nodiscard]] std::vector<DeviceStateChange> devicesWithChangedState() const;

  /// The hosted devices whose state has changed since it was last pulled
  /// for no other reason known than that LINA's automation moved their
  /// parameters: a save leaves their stored state as it is. Not among them
  /// is a device whose plugin reported a change of its own, nor one whose
  /// editor was open though its plugin has never reported anything.
  [[nodiscard]] std::vector<model::DeviceId> devicesMovedByAutomation() const;

  /// The parameters the user took hold of in plugins' own editors since the
  /// last call. An automated one stops following its envelope at once and
  /// keeps its value; the caller overrides its automation
  /// (setAutomationSuspended()) and stores the value by a command.
  [[nodiscard]] std::vector<TouchedParameter> takeTouchedParameters();

  /// The parameters of a device's plugin as they are now, in the plugin's
  /// order: what a generic parameter panel shows.
  [[nodiscard]] std::vector<DeviceParameter>
  deviceParameters(model::DeviceId device) const;

  /// What the device's plugin, or the built-in device, makes of `text` as a
  /// value of one of its parameters ("-6 dB"), normalised to 0..1, for typing
  /// a value in its own unit. Nothing for a device that does not play, a
  /// parameter it does not have, a value outside the range, and a text that is
  /// neither the name of one of the parameter's values nor a number the plugin
  /// reads as the value it shows for it.
  [[nodiscard]] std::optional<double>
  parameterFromText(model::DeviceId device, const std::string &parameter,
                    const std::string &text) const;

  /// True when the device's plugin has an editor of its own. One that has
  /// none gets the generic panel (doc 15, "Editor windows", 4).
  [[nodiscard]] bool deviceHasEditor(model::DeviceId device) const;

  /// Opens the editor of a device's plugin in a window of its own titled
  /// `title`, or brings it to the front and gives it the title when it is
  /// open. An error when the plugin has no editor or its window could not
  /// be opened, for the caller to show the generic panel instead.
  [[nodiscard]] std::expected<void, std::string>
  openEditor(model::DeviceId device, const std::string &title);

  /// Closes the editor window of a device, if it is open. A device's
  /// window also closes when the device leaves the project.
  void closeEditor(model::DeviceId device);

  /// Closes every editor window: when the main window closes (doc 15,
  /// "Editor windows", 3).
  void closeAllEditors();

  [[nodiscard]] bool isEditorOpen(model::DeviceId device) const;

  /// Asks for recording into an empty slot of an armed audio or MIDI track
  /// (doc 05, "Recording into slots"): it starts on the next boundary of
  /// the project's launch quantisation, or, while the transport is stopped,
  /// on the first such boundary at or after where it next starts (at once
  /// when that is one), after the count-in. Starting the transport for it
  /// is for the caller, as for a launch. Asked again for the slot that
  /// records, the recording ends on the next boundary after the one it
  /// started on, and the slot plays the new clip from there once the caller
  /// has put it in (RecordedTake::playsOnArrival). stopTrack() ends it on
  /// the next boundary, a launch on the launch's boundary, back to
  /// arrangement at once, stopping the transport where it stops, and
  /// disarming the track at once (a record that waits is dropped). If the
  /// take then holds nothing, the slot stops waiting for its clip and the
  /// arrangement takes the track back (when takeRecordings() hands the take
  /// over); a take that is never put in leaves the slot waiting until the
  /// next request for the track or the transport stops. A slot that is not
  /// empty, or a track that is not armed, throws std::invalid_argument.
  void recordSlot(const model::Project &project, model::SlotId slot);

  // --- Recording, monitoring and the metronome ---
  //
  // A track hears its input by its monitoring setting (docs/design/09,
  // "Inputs, outputs and monitoring", rule 5): off
  // never, on always, and automatic while it is armed, except, on an audio
  // track, while a clip sounds on it (an arrangement clip under the
  // playhead, a slot clip that plays). An armed MIDI track on automatic
  // monitoring plays its live MIDI over its clips. Input is heard during
  // the count-in too. A render never hears or records input. A take ends,
  // as far as it got, when its track goes, the project is set anew, or the
  // device closes or is opened anew (a render included).
  //
  // What is recorded is placed where it was played against what was heard
  // (recordLatency()), and handed over by takeRecordings(); audio goes into
  // the recording folder as it arrives.

  /// The arrangement's record switch (doc 06, "Recording into the
  /// arrangement"): while it is on and the transport plays, every armed
  /// track that plays its arrangement records into it, from where the
  /// transport started (after the count-in), or from the next block when
  /// the switch or the arm comes on while playing.
  void setArrangementRecord(bool on);
  [[nodiscard]] bool arrangementRecord() const;

  /// The metronome, heard from the next block and never in a render.
  void setMetronome(bool on);
  [[nodiscard]] bool metronome() const;

  /// The count-in before recording (see play()).
  void setCountIn(CountIn countIn);
  [[nodiscard]] CountIn countIn() const;

  /// Frames added to the delays the device reports, for an interface that
  /// reports its audio delays wrongly (docs/design/11, "Audio", rule 6).
  /// May be negative. It does not move MIDI.
  void setRecordLatencyCorrection(std::int64_t frames);
  /// The delays recordings are placed by, for the open device and the graph
  /// as it is: the device's output and input delays, the delay being
  /// compensated (compensatedDelay()) and the correction for audio; the
  /// output delay and the one being compensated for MIDI; 0 without a device.
  /// A take keeps the figure it began with, so that a delay that changes
  /// meanwhile leaves no gap or overlap in it; the next take has the new one.
  [[nodiscard]] RecordLatency recordLatency() const;

  /// Where audio takes are written, from the next take on. Folders leading
  /// to it are made. Without one, an audio take fails (RecordedTake::problem).
  void setRecordingFolder(const std::filesystem::path &folder);

  /// The takes finished since the last call, in the order they finished. A
  /// take is finished once its end has passed, what was played up to it has
  /// arrived (the record delay after its end) and the writer's thread has
  /// written it. Never waits for the disk: cheap enough for every frame of
  /// the interface.
  [[nodiscard]] std::vector<RecordedTake> takeRecordings();

  /// Writes whatever recordings wait to be written, now, on the calling
  /// thread, which waits for the disk: for tests that run blocks by hand,
  /// and for shutting down.
  void flushRecordings();

private:
  friend struct internal::TracktionAccess;

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace lina::engine

#endif // LINA_ENGINE_ENGINE_HPP
