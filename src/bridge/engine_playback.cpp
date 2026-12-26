// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/bridge/engine_playback.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

namespace lina::bridge {

namespace {

// 128-bit integers are a compiler extension that both supported compilers
// have; the keyword silences the pedantic warning about it. A tick count
// (up to 2^53) times a rate does not fit 64 bits.
__extension__ using Wide = __int128;

/// floor(numerator / denominator + 1/2) for a numerator that is not
/// negative and a positive denominator: ticks, frames and elapsed time are
/// never negative here.
Wide roundedQuotient(Wide numerator, Wide denominator) {
  return ((2 * numerator) + denominator) / (2 * denominator);
}

constexpr std::int64_t secondsPerMinute = 60;
/// Tempo is stored in hundredths of a beat per minute.
constexpr std::int64_t tempoScale = 100;

/// Above any rate a sound device runs at, and small enough for the tick
/// arithmetic.
constexpr double maxSampleRate = 1.0e7;

std::int64_t wholeSampleRate(double rate) {
  if (!(rate > 0.0) || std::floor(rate) != rate || rate > maxSampleRate) {
    throw std::invalid_argument(
        "EnginePlayback needs a whole-number sample rate");
  }
  return static_cast<std::int64_t>(rate);
}

} // namespace

std::int64_t frameOfTick(model::TickPosition position, model::Tempo tempo,
                         std::int64_t sampleRate) {
  // frames = ticks / ticksPerQuarter * 60 / bpm * rate
  const Wide numerator =
      Wide{position.ticks} * secondsPerMinute * tempoScale * Wide{sampleRate};
  const Wide denominator = Wide{tempo.hundredths()} * model::ticksPerQuarter;
  return static_cast<std::int64_t>(roundedQuotient(numerator, denominator));
}

model::TickPosition tickOfFrame(std::int64_t frame, model::Tempo tempo,
                                std::int64_t sampleRate) {
  const Wide numerator =
      Wide{frame} * tempo.hundredths() * model::ticksPerQuarter;
  const Wide denominator = Wide{sampleRate} * secondsPerMinute * tempoScale;
  return {static_cast<std::int64_t>(roundedQuotient(numerator, denominator))};
}

model::TickPosition clipPosition(const model::Clip &clip,
                                 std::int64_t elapsed) {
  const std::int64_t contentStart = clip.extent.contentStart.ticks;
  const std::int64_t loopEnd = clip.loop.start.ticks + clip.loop.length.ticks;
  elapsed = std::max<std::int64_t>(elapsed, 0);
  if (!clip.loop.enabled || contentStart >= loopEnd ||
      contentStart + elapsed < loopEnd) {
    return {contentStart + elapsed};
  }
  const std::int64_t intoLoop = contentStart + elapsed - loopEnd;
  return {clip.loop.start.ticks + (intoLoop % clip.loop.length.ticks)};
}

namespace {

/// What one slot shows, given its track's session state.
SlotView slotView(const model::Slot &slot, const engine::TrackSession &state,
                  std::optional<model::TickPosition> playhead) {
  SlotView shown{
      .slot = slot.id,
      .state = SlotState::Empty,
      .position = {},
  };
  // An empty slot that records, or waits to: "record queued" until its
  // boundary (or the next start), "recording" from it.
  if (state.recordingSlot == slot.id) {
    shown.state = SlotState::Recording;
    return shown;
  }
  if (state.recordQueued == slot.id) {
    shown.state = SlotState::RecordQueued;
    return shown;
  }
  if (!slot.clip.has_value()) {
    return shown;
  }
  const model::ClipId clip = slot.clip->id;
  // A launch waits for its boundary, also of the clip that plays.
  if (state.queuedLaunch == clip) {
    shown.state = SlotState::Queued;
  } else if (state.playing != clip) {
    shown.state = SlotState::Stopped;
  } else if (state.queuedStop) {
    shown.state = SlotState::Stopping;
  } else {
    shown.state = SlotState::Playing;
  }
  if (state.playing == clip && playhead) {
    shown.position =
        clipPosition(*slot.clip, playhead->ticks - state.launchedAt.ticks);
  }
  return shown;
}

} // namespace

SessionView sessionView(const model::Project &project,
                        const std::vector<engine::TrackSession> &tracks,
                        std::optional<model::TickPosition> playhead) {
  SessionView view;
  for (const model::Track &track : project.tracks) {
    const auto found =
        std::ranges::find(tracks, track.id, &engine::TrackSession::track);
    const engine::TrackSession state =
        found != tracks.end() ? *found : engine::TrackSession{};
    TrackSessionView column{
        .track = track.id,
        .suspended = state.suspended,
        .slots = {},
    };
    view.anySuspended = view.anySuspended || state.suspended;
    for (const model::Slot &slot : track.slots) {
      column.slots.push_back(slotView(slot, state, playhead));
    }
    view.tracks.push_back(std::move(column));
  }
  return view;
}

EnginePlayback::EnginePlayback(engine::Engine &engine, QObject *parent)
    : QObject(parent), engine_(&engine) {
  timer_.setInterval(paceInterval);
  connect(&timer_, &QTimer::timeout, this, [this] {
    if (engine_->hasManualDevice()) {
      pace();
    } else {
      watch();
    }
  });
}

EnginePlayback::~EnginePlayback() { closeOutput(); }

void EnginePlayback::openSilentOutput(const engine::StreamFormat &format,
                                      Clock clock) {
  const std::int64_t rate = wholeSampleRate(format.sampleRate);
  if (!clock) {
    throw std::invalid_argument("EnginePlayback needs a clock");
  }
  stop();
  engine_->openManualDevice(format);
  sampleRate_ = rate;
  blockSize_ = format.blockSize;
  clock_ = std::move(clock);
}

std::expected<engine::SystemDevice, std::string>
EnginePlayback::openSystemOutput(const engine::SystemDeviceRequest &request,
                                 Clock clock) {
  if (!clock) {
    throw std::invalid_argument("EnginePlayback needs a clock");
  }
  stop();
  // A request the engine refuses throws before anything is closed, and the
  // output that was open stays as it was.
  auto opened = engine_->openSystemDevice(request);
  clock_ = nullptr;
  sampleRate_ = 0;
  loss_.reset();
  failureTold_ = false;
  if (!opened) {
    return opened;
  }
  const double rate = opened->format.sampleRate;
  if (std::floor(rate) != rate || rate > maxSampleRate) {
    engine_->closeSystemDevice();
    return std::unexpected("the sound device \"" + opened->name +
                           "\" runs at " + std::to_string(rate) +
                           " Hz, which is not a whole number of frames a "
                           "second");
  }
  sampleRate_ = static_cast<std::int64_t>(rate);
  clock_ = std::move(clock);
  return opened;
}

void EnginePlayback::closeOutput() {
  if (!hasOutput()) {
    return;
  }
  stop();
  engine_->closeManualDevice();
  engine_->closeSystemDevice();
  clock_ = nullptr;
  sampleRate_ = 0;
}

void EnginePlayback::advance(std::int64_t frames) {
  if (frames <= 0 || !engine_->isPlaying() || !engine_->hasManualDevice()) {
    return;
  }
  // The audio goes nowhere: see the header.
  static_cast<void>(engine_->process(frames));
}

void EnginePlayback::setProject(const model::Project &project,
                                const std::filesystem::path &mediaBase) {
  engine_->setProject(project, mediaBase);
}

void EnginePlayback::applyChanges(const model::Project &project,
                                  const model::ChangeSet &changes) {
  engine_->applyChanges(project, changes);
}

void EnginePlayback::setMediaBase(const std::filesystem::path &mediaBase) {
  engine_->setMediaBase(mediaBase);
}

bool EnginePlayback::hasOutput() const {
  return engine_->hasManualDevice() || engine_->systemDevice().has_value();
}

void EnginePlayback::play(const model::Project &project,
                          model::TickPosition from) {
  if (!hasOutput()) {
    throw std::logic_error("EnginePlayback::play needs an output");
  }
  engine_->play(frameOfTick(from, project.tempo, sampleRate_));
  paceBase_ = clock_();
  paced_ = 0;
  watchedBlocks_ = engine_->playhead().blocks;
  watchedSince_ = paceBase_;
  timer_.start();
}

void EnginePlayback::stop() {
  timer_.stop();
  if (exporting_) {
    return;
  }
  // Also when the engine says it is not playing because its device failed:
  // the transport underneath is stopped all the same.
  if (hasOutput()) {
    engine_->stop();
    settle();
  }
}

void EnginePlayback::settle() {
  if (engine_->hasManualDevice() && !engine_->isPlaying()) {
    // The audio goes nowhere: see the header.
    static_cast<void>(engine_->process(blockSize_));
  }
}

PlaybackState EnginePlayback::state(const model::Project &project) const {
  const engine::Playhead head = engine_->playhead();
  // An export runs the engine too, but not at a place to show.
  if (!head.playing || exporting_) {
    return {};
  }
  return {
      .playing = true,
      .position = tickOfFrame(head.audibleFrame, project.tempo, sampleRate_),
  };
}

void EnginePlayback::pace() {
  const std::chrono::nanoseconds now = clock_();
  const std::int64_t elapsed = std::max<std::int64_t>(
      0, std::chrono::duration_cast<std::chrono::nanoseconds>(now - paceBase_)
             .count());
  const auto due = static_cast<std::int64_t>(
      roundedQuotient(Wide{elapsed} * sampleRate_, Wide{1'000'000'000}));
  const std::int64_t behind = due - paced_;
  const std::int64_t limit = sampleRate_ / 4;
  const std::int64_t frames = std::min(behind, limit);
  advance(frames);
  paced_ += frames;
  if (behind > limit) {
    paceBase_ = now;
    paced_ = 0;
  }
}

void EnginePlayback::watch() {
  if (engine_->systemDeviceFailure()) {
    noteFailure();
    stop();
    return;
  }
  const std::chrono::nanoseconds now = clock_();
  const std::uint64_t blocks = engine_->playhead().blocks;
  if (blocks != watchedBlocks_) {
    watchedBlocks_ = blocks;
    watchedSince_ = now;
    return;
  }
  if (now - watchedSince_ >= stallLimit) {
    loss_ = "the sound device \"" +
            engine_->systemDevice().value_or(engine::SystemDevice{}).name +
            "\" stopped running";
    stop();
  }
}

bool EnginePlayback::noteFailure() {
  auto failure = engine_->systemDeviceFailure();
  if (!failure || failureTold_) {
    return false;
  }
  failureTold_ = true;
  loss_ = std::move(failure);
  return true;
}

void EnginePlayback::startForLaunch(const model::Project &project,
                                    bool wasPlaying) {
  if (!wasPlaying && hasOutput()) {
    play(project, startMarker_);
  }
}

void EnginePlayback::setStartMarker(model::TickPosition position) {
  startMarker_ = position;
}

void EnginePlayback::launchClip(const model::Project &project,
                                model::ClipId clip) {
  const bool wasPlaying = engine_->isPlaying();
  engine_->launchClip(project, clip);
  startForLaunch(project, wasPlaying);
}

void EnginePlayback::launchScene(const model::Project &project,
                                 model::SceneId scene) {
  const bool wasPlaying = engine_->isPlaying();
  engine_->launchScene(project, scene);
  startForLaunch(project, wasPlaying);
}

void EnginePlayback::stopTrack(const model::Project &project,
                               model::TrackId track) {
  engine_->stopTrack(project, track);
  settle();
}

void EnginePlayback::stopAllClips(const model::Project &project) {
  engine_->stopAllClips(project);
  settle();
}

void EnginePlayback::backToArrangement(const model::Project &project,
                                       std::optional<model::TrackId> track) {
  engine_->backToArrangement(project, track);
  settle();
}

void EnginePlayback::setMetronome(bool on) { engine_->setMetronome(on); }

void EnginePlayback::setCountIn(int bars) {
  switch (bars) {
  case 0:
    engine_->setCountIn(engine::CountIn::None);
    return;
  case 1:
    engine_->setCountIn(engine::CountIn::Bar1);
    return;
  case 2:
    engine_->setCountIn(engine::CountIn::Bar2);
    return;
  case 4:
    engine_->setCountIn(engine::CountIn::Bar4);
    return;
  default:
    throw std::invalid_argument("a count-in is 0, 1, 2 or 4 bars");
  }
}

class EnginePlayback::EngineExport final : public ExportSource {
public:
  EngineExport(EnginePlayback &playback, std::int64_t startFrame,
               std::int64_t sampleRate)
      : playback_(&playback),
        render_(playback.engine_->startRender(
            {
                .sampleRate = static_cast<double>(sampleRate),
                .blockSize = exportBlockSize,
            },
            startFrame)) {
    playback.exporting_ = true;
  }
  ~EngineExport() override {
    render_.reset();
    playback_->exporting_ = false;
    if (const auto catalog = std::exchange(playback_->catalog_, {})) {
      playback_->engine_->setPluginCatalog(*catalog);
    }
  }
  EngineExport(const EngineExport &) = delete;
  EngineExport &operator=(const EngineExport &) = delete;
  EngineExport(EngineExport &&) = delete;
  EngineExport &operator=(EngineExport &&) = delete;

  engine::AudioBuffer next(std::int64_t frames) override {
    return render_->next(frames);
  }

private:
  EnginePlayback *playback_;
  std::unique_ptr<engine::Engine::Render> render_;
};

std::unique_ptr<ExportSource>
EnginePlayback::startExport(const model::Project &project,
                            model::TickPosition from, std::int64_t sampleRate) {
  stop();
  engine_->closeAllEditors();
  return std::make_unique<EngineExport>(
      *this, frameOfTick(from, project.tempo, sampleRate), sampleRate);
}

void EnginePlayback::setAutomationSuspended(
    const std::vector<model::EnvelopeId> &envelopes) {
  engine_->setAutomationSuspended(envelopes);
}

void EnginePlayback::setAutomationHeld(
    const std::vector<engine::HeldEnvelope> &envelopes) {
  engine_->setAutomationHeld(envelopes);
}

SessionView EnginePlayback::session(const model::Project &project) const {
  const PlaybackState now = state(project);
  return sessionView(project, engine_->sessionState(),
                     now.playing ? std::optional(now.position) : std::nullopt);
}

std::optional<std::string> EnginePlayback::takeOutputLoss() {
  noteFailure();
  return std::exchange(loss_, std::nullopt);
}

std::vector<engine::BuiltInDevice> EnginePlayback::builtInDevices() const {
  return engine::builtInDevices();
}

void EnginePlayback::setPluginCatalog(const engine::PluginCatalog &catalog) {
  if (exporting_) {
    catalog_ = catalog;
    return;
  }
  engine_->setPluginCatalog(catalog);
}

void EnginePlayback::setStateLoader(engine::StateLoader loader) {
  engine_->setStateLoader(std::move(loader));
}

std::vector<engine::DeviceProblem> EnginePlayback::deviceProblems() const {
  return engine_->deviceProblems();
}

std::optional<std::string>
EnginePlayback::pullDeviceState(model::DeviceId device) {
  return engine_->pullDeviceState(device);
}

std::vector<engine::DeviceStateChange>
EnginePlayback::devicesWithChangedState() const {
  return engine_->devicesWithChangedState();
}

std::vector<model::DeviceId> EnginePlayback::devicesMovedByAutomation() const {
  return engine_->devicesMovedByAutomation();
}

std::vector<engine::TouchedParameter> EnginePlayback::takeTouchedParameters() {
  return engine_->takeTouchedParameters();
}

std::vector<engine::DeviceParameter>
EnginePlayback::deviceParameters(model::DeviceId device) const {
  return engine_->deviceParameters(device);
}

bool EnginePlayback::deviceHasEditor(model::DeviceId device) const {
  return engine_->deviceHasEditor(device);
}

std::expected<void, std::string>
EnginePlayback::openEditor(model::DeviceId device, const std::string &title) {
  return engine_->openEditor(device, title);
}

void EnginePlayback::closeEditor(model::DeviceId device) {
  engine_->closeEditor(device);
}

void EnginePlayback::closeAllEditors() { engine_->closeAllEditors(); }

bool EnginePlayback::isEditorOpen(model::DeviceId device) const {
  return engine_->isEditorOpen(device);
}

std::optional<double>
EnginePlayback::parameterFromText(model::DeviceId device,
                                  const std::string &parameter,
                                  const std::string &text) const {
  return engine_->parameterFromText(device, parameter, text);
}

std::vector<engine::TrackLevel> EnginePlayback::takeLevels() {
  // What an export plays is not shown on any meter.
  return exporting_ ? std::vector<engine::TrackLevel>{} : engine_->takeLevels();
}

CompensatedDelay EnginePlayback::compensatedDelay() const {
  const std::int64_t frames = engine_->compensatedDelay();
  if (frames == 0) {
    return {};
  }
  // Only an open output has a delay, and with one the rate is known.
  constexpr double millisecondsPerSecond = 1'000.0;
  return {
      .frames = frames,
      .milliseconds = static_cast<double>(frames) * millisecondsPerSecond /
                      static_cast<double>(sampleRate_),
  };
}

} // namespace lina::bridge
