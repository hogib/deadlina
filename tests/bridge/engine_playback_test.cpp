// SPDX-License-Identifier: GPL-3.0-or-later
//
// The interface's view of the engine: plays only with an output, reads the
// engine's playhead, drives its silent output from Qt's event loop by a
// clock that the test owns, and plays to a system output of a fake sound
// system that the test runs by hand. The only real time used is Qt's timer
// that wakes the pacing and the watching; what they compute depends on the
// test's clock alone.
#include <catch2/catch_test_macros.hpp>

#include "lina/bridge/engine_playback.hpp"
#include "lina/bridge/event_loop_bridge.hpp"
#include "lina/engine/engine.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/message_thread.hpp"
#include "lina/engine/testing/edit_building.hpp"
#include "lina/engine/testing/fake_sound_system.hpp"
#include "lina/engine/testing/test_environment.hpp"
#include "lina/engine/testing/test_plugins.hpp"
#include "lina/model/command.hpp"
#include "lina/model/document.hpp"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QEventLoop>
#include <QTimer>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <expected>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

using lina::bridge::EnginePlayback;
using lina::bridge::frameOfTick;
using lina::bridge::PlaybackState;
using lina::bridge::tickOfFrame;
using lina::engine::testing::FakeSoundSystem;
namespace model = lina::model;
using namespace std::chrono_literals;

namespace {

constexpr std::int64_t quarter = model::ticksPerQuarter;

model::Tempo tempo(std::int32_t hundredths) {
  return model::Tempo::fromHundredths(hundredths).value_or(model::Tempo{});
}

bool spinUntil(const std::function<bool()> &done) {
  const QDeadlineTimer deadline(20s);
  QTimer wake;
  wake.start(20ms);
  while (!done() && !deadline.hasExpired()) {
    QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
  }
  return done();
}

struct Environment {
  explicit Environment(std::string_view name)
      : scratch(lina::engine::testing::enterScratchFolder(name)) {}

  lina::engine::testing::AssertionCounter assertions;
  std::filesystem::path scratch;
  int argc = 1;
  std::array<char, 12> name{"bridge-test"};
  std::array<char *, 2> argv{name.data(), nullptr};
  QCoreApplication app{argc, argv.data()};
  lina::engine::MessageThread messageThread;
  lina::bridge::EventLoopBridge bridge;
};

lina::engine::SystemDeviceRequest request(std::string name = {}) {
  return {
      .name = std::move(name),
      .format = {.sampleRate = 48000.0, .blockSize = 512},
  };
}

/// Lets the bridge's timer fire a few times.
void letTimeRun() {
  bool ticked = false;
  QTimer::singleShot(EnginePlayback::paceInterval * 5,
                     [&ticked] { ticked = true; });
  REQUIRE(spinUntil([&ticked] { return ticked; }));
}

} // namespace

TEST_CASE("ticks and frames convert as the engine converts them",
          "[bridge][playback]") {
  // One quarter note at 120 beats per minute is half a second.
  CHECK(frameOfTick({quarter}, tempo(12000), 48000) == 24000);
  CHECK(tickOfFrame(24000, tempo(12000), 48000) ==
        model::TickPosition{quarter});
  CHECK(frameOfTick({}, tempo(12000), 48000) == 0);
  // 1 tick at 120 bpm and 48 kHz is 1.5873 frames: the nearest is 2.
  CHECK(frameOfTick({1}, tempo(12000), 48000) == 2);
  // Exactly between two frames goes to the later one: 63 ticks at 30 bpm
  // and 44.1 kHz are 367.5 frames.
  CHECK(frameOfTick({63}, tempo(3000), 44100) == 368);
  // The largest position a document stores does not overflow.
  CHECK(frameOfTick({model::maxTicks}, tempo(2000), 192000) > 0);
  CHECK(tickOfFrame(frameOfTick({123456789}, tempo(9650), 44100), tempo(9650),
                    44100) == model::TickPosition{123456789});
}

TEST_CASE("an engine playback keeps time by the frames the engine ran",
          "[bridge][playback]") {
  const Environment environment("bridge-engine-playback");
  {
    lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
    EnginePlayback playback(engine);
    model::Document document;
    const model::Project &project = document.project();
    playback.setProject(project, environment.scratch);
    CHECK(engine.hasProject());

    // No output: nothing can play.
    CHECK(!playback.hasOutput());
    CHECK_THROWS_AS(playback.play(project, {}), std::logic_error);
    CHECK(playback.state(project) == lina::bridge::PlaybackState{});
    playback.closeOutput();

    std::chrono::nanoseconds now{0};
    CHECK_THROWS_AS(
        playback.openSilentOutput({.sampleRate = 44100.5, .blockSize = 512},
                                  [&now] { return now; }),
        std::invalid_argument);
    for (const double rate : {0.0, -48000.0, 1.0e8}) {
      CHECK_THROWS_AS(
          playback.openSilentOutput({.sampleRate = rate, .blockSize = 512},
                                    [&now] { return now; }),
          std::invalid_argument);
    }
    CHECK_THROWS_AS(playback.openSilentOutput(
                        {.sampleRate = 48000.0, .blockSize = 512}, nullptr),
                    std::invalid_argument);
    playback.openSilentOutput({.sampleRate = 48000.0, .blockSize = 512},
                              [&now] { return now; });
    CHECK(playback.hasOutput());
    CHECK(engine.hasManualDevice());

    // Ran by hand.
    playback.play(project, {quarter});
    CHECK(playback.state(project) ==
          lina::bridge::PlaybackState{.playing = true, .position = {quarter}});
    playback.advance(24000);
    playback.advance(0);
    CHECK(playback.state(project).position == model::TickPosition{2 * quarter});

    // Paced by the clock: 100 ms are 4800 frames, a fifth of a quarter note.
    now += 100ms;
    REQUIRE(spinUntil([&] {
      return playback.state(project).position ==
             model::TickPosition{(2 * quarter) + (quarter / 5)};
    }));

    // Far behind (the machine stalled): a quarter of a second is played and
    // the rest skipped, as a device drops out.
    now += 10s;
    REQUIRE(spinUntil([&] {
      return playback.state(project).position ==
             model::TickPosition{(2 * quarter) + (quarter / 5) + (quarter / 2)};
    }));
    // The clock stands still: so does the playhead.
    const auto stalled = playback.state(project).position;
    bool ticked = false;
    QTimer::singleShot(EnginePlayback::paceInterval * 5,
                       [&ticked] { ticked = true; });
    REQUIRE(spinUntil([&] { return ticked; }));
    CHECK(playback.state(project).position == stalled);

    // Edits reach the engine while it plays.
    const auto changes =
        document.perform("Add", model::AddTrack{
                                    .kind = model::TrackKind::Midi,
                                    .name = "Keys",
                                    .index = 0,
                                });
    REQUIRE(changes.has_value());
    playback.applyChanges(document.project(), *changes);
    CHECK(engine.hasProject());

    playback.stop();
    playback.stop();
    CHECK(!playback.state(project).playing);
    playback.advance(1000);
    CHECK(!engine.isPlaying());

    // A new output stops what plays and starts from where it is told.
    playback.play(project, {});
    playback.openSilentOutput({.sampleRate = 44100.0, .blockSize = 256},
                              [&now] { return now; });
    CHECK(!playback.state(project).playing);
    playback.play(project, {quarter});
    playback.advance(22050);
    CHECK(playback.state(project).position == model::TickPosition{2 * quarter});

    playback.closeOutput();
    CHECK(!playback.hasOutput());
    CHECK(!engine.hasManualDevice());

    // Destroyed with an output open: it is closed first.
    playback.openSilentOutput({.sampleRate = 48000.0, .blockSize = 512},
                              [&now] { return now; });
    playback.play(project, {});
  }
  CHECK(environment.assertions.count() == 0);
}

TEST_CASE("an engine playback plays to a system output and shows the "
          "playhead that is heard",
          "[bridge][playback]") {
  const Environment environment("bridge-system-output");
  {
    lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
    FakeSoundSystem sound({
        {
            .name = "Speakers",
            .id = "default",
            .sampleRates = {48000.0},
            .blockSizes = {512},
        },
        {
            .name = "Late",
            .sampleRates = {48000.0},
            .blockSizes = {512},
            .outputLatency = 300,
        },
        {.name = "Odd", .reportedSampleRate = 44100.5},
        {.name = "Fast", .reportedSampleRate = 2.0e7},
    });
    sound.install(engine);
    EnginePlayback playback(engine);
    model::Document document;
    playback.setProject(document.project(), environment.scratch);

    std::chrono::nanoseconds now{0};
    const auto clock = [&now] { return now; };
    CHECK_THROWS_AS((void)playback.openSystemOutput(request(), nullptr),
                    std::invalid_argument);
    const auto opened = playback.openSystemOutput(request(), clock);
    REQUIRE(opened.has_value());
    CHECK(opened.value_or(lina::engine::SystemDevice{}).name == "Speakers");
    CHECK(playback.hasOutput());
    CHECK(engine.systemDevice().has_value());
    CHECK(!engine.hasManualDevice());

    // The playhead is the engine's: where it starts, then what the device
    // ran.
    const model::Project &project = document.project();
    playback.play(project, {quarter});
    CHECK(playback.state(project) ==
          PlaybackState{.playing = true, .position = {quarter}});
    std::ignore = sound.run(24'000);
    CHECK(playback.state(project) ==
          PlaybackState{.playing = true, .position = {2 * quarter}});
    // Nothing is run by hand on a system output.
    playback.advance(1000);
    CHECK(playback.state(project).position == model::TickPosition{2 * quarter});

    // Edits reach the engine while it plays. After a change of tempo the
    // playhead keeps its musical place: two quarter notes, and 512 frames
    // at 60 beats per minute.
    const auto added =
        document.perform("Add", model::AddTrack{
                                    .kind = model::TrackKind::Midi,
                                    .name = "Keys",
                                    .index = 0,
                                });
    REQUIRE(added.has_value());
    playback.applyChanges(document.project(), *added);
    const auto slower = document.perform(
        "Tempo", model::SetProjectProperty{model::TempoValue{tempo(6000)}});
    REQUIRE(slower.has_value());
    playback.applyChanges(document.project(), *slower);
    std::ignore = sound.run(512);
    CHECK(playback.state(document.project()) ==
          PlaybackState{
              .playing = true,
              .position = {(2 * quarter) +
                           tickOfFrame(512, tempo(6000), 48000).ticks}});
    playback.stop();
    CHECK(!playback.state(document.project()).playing);
    CHECK(!engine.isPlaying());

    // A device with output latency: the frames heard lag those processed.
    REQUIRE(playback.openSystemOutput(request("Late"), clock).has_value());
    CHECK(sound.opened().value_or(FakeSoundSystem::Opened{}).name == "Late");
    playback.play(document.project(), {});
    std::ignore = sound.run(1024);
    CHECK(playback.state(document.project()).position ==
          tickOfFrame(1024 - 300, tempo(6000), 48000));
    CHECK(engine.playhead().frame == 1024);
    playback.stop();

    // A device whose rate is no whole number of frames is not kept.
    for (const char *name : {"Odd", "Fast"}) {
      const auto odd = playback.openSystemOutput(request(name), clock);
      REQUIRE(!odd.has_value());
      CHECK(odd.error().find("not a whole number") != std::string::npos);
      CHECK(!playback.hasOutput());
      CHECK(!sound.opened().has_value());
    }
    // Nor one that cannot be opened.
    const auto missing = playback.openSystemOutput(request("Nowhere"), clock);
    REQUIRE(!missing.has_value());
    CHECK(missing.error().find("Nowhere") != std::string::npos);
    CHECK(!playback.hasOutput());

    // Destroyed with the system output open and playing: it is closed
    // first.
    REQUIRE(playback.openSystemOutput(request(), clock).has_value());
    playback.play(document.project(), {});
    std::ignore = sound.run(512);
  }
  CHECK(environment.assertions.count() == 0);
}

TEST_CASE("an engine playback stops a system output that stops calling or "
          "fails",
          "[bridge][playback]") {
  const Environment environment("bridge-system-stall");
  {
    lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
    FakeSoundSystem sound({{.name = "Speakers", .id = "default"}});
    sound.install(engine);
    EnginePlayback playback(engine);
    const model::Document document;
    const model::Project &project = document.project();
    playback.setProject(project, environment.scratch);
    std::chrono::nanoseconds now{0};
    REQUIRE(playback.openSystemOutput(request(), [&now] { return now; })
                .has_value());

    // A device that runs no block for less than the limit is left alone.
    constexpr std::chrono::nanoseconds limit = EnginePlayback::stallLimit;
    playback.play(project, {});
    now += limit / 2;
    letTimeRun();
    CHECK(playback.state(project).playing);
    // Blocks run: the waiting starts again from when that was seen.
    std::ignore = sound.run(512);
    now += limit;
    letTimeRun();
    CHECK(playback.state(project).playing);
    now += limit / 2;
    letTimeRun();
    CHECK(playback.state(project).playing);
    CHECK(!playback.takeOutputLoss().has_value());
    // None for the whole limit: taken for stopped, by the playback itself,
    // and told once.
    auto &transport =
        lina::engine::internal::TracktionAccess::edit(engine).getTransport();
    now += limit / 2;
    REQUIRE(spinUntil([&] { return !transport.isPlaying(); }));
    CHECK(!playback.state(project).playing);
    CHECK(!engine.isPlaying());
    CHECK(engine.systemDevice().has_value());
    CHECK(playback.takeOutputLoss() ==
          "the sound device \"Speakers\" stopped running");
    CHECK(!playback.takeOutputLoss().has_value());

    // A device that says it failed is no longer playing at once, the
    // playback stops the engine's transport on its next round, and tells
    // why once.
    playback.play(project, {});
    REQUIRE(playback.state(project).playing);
    sound.reportError("unplugged");
    CHECK(!playback.state(project).playing);
    REQUIRE(spinUntil([&] { return !transport.isPlaying(); }));
    CHECK(playback.takeOutputLoss() ==
          "the sound device \"Speakers\" reported an error: unplugged");
    CHECK(!playback.takeOutputLoss().has_value());
    // Played again on the failed device: nothing plays, and the same
    // failure is not told again.
    playback.play(project, {});
    CHECK(!playback.state(project).playing);
    letTimeRun();
    CHECK(!transport.isPlaying());
    CHECK(!playback.takeOutputLoss().has_value());
    playback.stop();

    // Asked before the playback's own round has seen the failure.
    REQUIRE(playback.openSystemOutput(request(), [&now] { return now; })
                .has_value());
    playback.play(project, {});
    sound.reportError("gone");
    CHECK(playback.takeOutputLoss() ==
          "the sound device \"Speakers\" reported an error: gone");
    playback.stop();

    playback.closeOutput();
    CHECK(!playback.hasOutput());
    CHECK(!sound.opened().has_value());
    // Closing again does nothing.
    playback.closeOutput();
  }
  CHECK(environment.assertions.count() == 0);
}

TEST_CASE("a system output refused for its format leaves the output that was "
          "open as it was",
          "[bridge][playback]") {
  const Environment environment("bridge-system-refused");
  {
    lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
    FakeSoundSystem sound({{.name = "Speakers", .id = "default"}});
    sound.install(engine);
    EnginePlayback playback(engine);
    const model::Document document;
    const model::Project &project = document.project();
    playback.setProject(project, environment.scratch);
    std::chrono::nanoseconds now{0};
    playback.openSilentOutput({.sampleRate = 48000.0, .blockSize = 512},
                              [&now] { return now; });

    CHECK_THROWS_AS(
        (void)playback.openSystemOutput(
            {.name = {}, .format = {.sampleRate = 0.0, .blockSize = 512}},
            [&now] { return now; }),
        std::invalid_argument);
    CHECK(playback.hasOutput());
    CHECK(engine.hasManualDevice());
    CHECK(!sound.opened().has_value());
    // The silent output still runs by its clock: 100 ms are a fifth of a
    // quarter note.
    playback.play(project, {});
    now += 100ms;
    REQUIRE(spinUntil([&] {
      return playback.state(project).position ==
             model::TickPosition{quarter / 5};
    }));
  }
  CHECK(environment.assertions.count() == 0);
}

namespace {

/// A document with one MIDI track, one audio track and two scenes; the MIDI
/// track has a looping clip in the first scene's slot.
struct SessionDocument {
  SessionDocument() : clip(setUp()) {}

  [[nodiscard]] model::TrackId midi() const {
    return document.project().tracks.at(0).id;
  }
  [[nodiscard]] model::SceneId first() const {
    return document.project().scenes.at(0).id;
  }

  model::ChangeSet perform(const model::Command &command) {
    const auto changes = document.perform("test", command);
    REQUIRE(changes.has_value());
    return changes.value_or(model::ChangeSet{});
  }

  model::Document document;
  model::ClipId clip;

private:
  model::ClipId setUp() {
    perform(model::AddScene{.name = "one", .index = 0});
    perform(model::AddScene{.name = "two", .index = 1});
    perform(model::AddTrack{
        .kind = model::TrackKind::Midi,
        .name = "midi",
        .index = 0,
    });
    perform(model::AddTrack{
        .kind = model::TrackKind::Audio,
        .name = "audio",
        .index = 1,
    });
    model::Clip added;
    added.extent.length = {4 * quarter};
    added.loop = {.enabled = true, .start = {quarter}, .length = {2 * quarter}};
    added.content = model::MidiContent{};
    const auto changes = perform(model::AddClip{
        .container = document.project().tracks.at(0).slots.at(0).id,
        .clip = added,
    });
    return changes.firstAdded<model::ObjectKind::Clip>().value_or(
        model::ClipId{});
  }
};

} // namespace

TEST_CASE("where in its content a slot clip plays, from its launch",
          "[bridge][session]") {
  model::Clip clip;
  clip.extent.length = {4 * quarter};
  clip.extent.contentStart = {quarter / 2};
  clip.loop = {.enabled = true, .start = {quarter}, .length = {2 * quarter}};
  using lina::bridge::clipPosition;
  CHECK(clipPosition(clip, -10) == model::TickPosition{quarter / 2});
  CHECK(clipPosition(clip, quarter) == model::TickPosition{(3 * quarter) / 2});
  // At the loop end it comes round to the loop start, and so on.
  CHECK(clipPosition(clip, (5 * quarter) / 2) == model::TickPosition{quarter});
  CHECK(clipPosition(clip, ((5 * quarter) / 2) + (2 * quarter) + 7) ==
        model::TickPosition{quarter + 7});
  // A content start at or behind the loop end runs straight on, as with
  // the loop off.
  clip.extent.contentStart = {3 * quarter};
  CHECK(clipPosition(clip, 9 * quarter) == model::TickPosition{12 * quarter});
  clip.extent.contentStart = {quarter / 2};
  clip.loop.enabled = false;
  CHECK(clipPosition(clip, 9 * quarter) ==
        model::TickPosition{(quarter / 2) + (9 * quarter)});
}

TEST_CASE("what a slot shows follows the engine's session state",
          "[bridge][session]") {
  const SessionDocument session;
  const model::Project &project = session.document.project();
  const auto slotOf = [&](const lina::bridge::SessionView &view, int track,
                          int scene) {
    return view.tracks.at(static_cast<std::size_t>(track))
        .slots.at(static_cast<std::size_t>(scene));
  };
  using lina::bridge::SlotState;
  using lina::engine::TrackSession;
  // Nothing from the engine: clips are stopped, empty slots empty.
  auto view = lina::bridge::sessionView(project, {}, std::nullopt);
  REQUIRE(view.tracks.size() == 2);
  CHECK(view.tracks.at(0).track == session.midi());
  CHECK(slotOf(view, 0, 0).state == SlotState::Stopped);
  CHECK(slotOf(view, 0, 0).slot == project.tracks.at(0).slots.at(0).id);
  CHECK(slotOf(view, 0, 1).state == SlotState::Empty);
  CHECK(slotOf(view, 1, 0).state == SlotState::Empty);
  CHECK(!view.anySuspended);

  TrackSession state{
      .track = session.midi(),
      .suspended = false,
      .playing = std::nullopt,
      .launchedAt = model::TickPosition(),
      .queuedLaunch = session.clip,
      .queuedStop = false,
      .boundary = model::TickPosition{4 * quarter},
      .remembered = std::nullopt,
      .recordQueued = std::nullopt,
      .recordingSlot = std::nullopt,
      .recordingArrangement = false,
      .recordingSince = model::TickPosition(),
      .recordEnding = false,
      .awaiting = std::nullopt,
      .request = 1,
  };
  view = lina::bridge::sessionView(project, {state}, model::TickPosition{100});
  CHECK(slotOf(view, 0, 0).state == SlotState::Queued);
  CHECK(!slotOf(view, 0, 0).position.has_value());

  state.queuedLaunch.reset();
  state.playing = session.clip;
  state.launchedAt = {4 * quarter};
  state.suspended = true;
  view = lina::bridge::sessionView(project, {state},
                                   model::TickPosition{(5 * quarter) + 3});
  CHECK(slotOf(view, 0, 0).state == SlotState::Playing);
  CHECK(slotOf(view, 0, 0).position == model::TickPosition{quarter + 3});
  CHECK(view.tracks.at(0).suspended);
  CHECK(!view.tracks.at(1).suspended);
  CHECK(view.anySuspended);
  // Stopped transport: no position.
  view = lina::bridge::sessionView(project, {state}, std::nullopt);
  CHECK(!slotOf(view, 0, 0).position.has_value());

  state.queuedStop = true;
  view = lina::bridge::sessionView(project, {state}, model::TickPosition{0});
  CHECK(slotOf(view, 0, 0).state == SlotState::Stopping);

  // Launched again while it plays: queued for its boundary, still showing
  // where it is.
  state.queuedStop = false;
  state.queuedLaunch = session.clip;
  view = lina::bridge::sessionView(project, {state},
                                   model::TickPosition{(5 * quarter) + 3});
  CHECK(slotOf(view, 0, 0).state == SlotState::Queued);
  CHECK(slotOf(view, 0, 0).position == model::TickPosition{quarter + 3});

  // An empty slot that waits to record, and one that records.
  const model::SlotId empty = project.tracks.at(0).slots.at(1).id;
  state = TrackSession{};
  state.track = session.midi();
  state.recordQueued = empty;
  view = lina::bridge::sessionView(project, {state}, std::nullopt);
  CHECK(slotOf(view, 0, 1).state == SlotState::RecordQueued);
  state.recordQueued.reset();
  state.recordingSlot = empty;
  view = lina::bridge::sessionView(project, {state}, std::nullopt);
  CHECK(slotOf(view, 0, 1).state == SlotState::Recording);
  CHECK(slotOf(view, 0, 0).state == SlotState::Stopped);
}

TEST_CASE("launching while stopped starts the transport at the start marker, "
          "and the session shows what the engine plays",
          "[bridge][session]") {
  const Environment environment("bridge-session");
  {
    lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
    EnginePlayback playback(engine);
    SessionDocument const session;
    playback.setStartMarker(model::TickPosition{quarter});
    const model::Project &project = session.document.project();
    playback.setProject(project, environment.scratch);
    const auto slot = [&] {
      return playback.session(project).tracks.at(0).slots.at(0);
    };

    // Without an output a launch is posted, and nothing starts.
    playback.launchClip(project, session.clip);
    CHECK(!playback.state(project).playing);
    playback.stopAllClips(project);

    std::chrono::nanoseconds now{0};
    playback.openSilentOutput({.sampleRate = 48000.0, .blockSize = 512},
                              [&now] { return now; });
    playback.launchClip(project, session.clip);
    CHECK(playback.state(project) ==
          PlaybackState{.playing = true, .position = {quarter}});
    playback.advance(12'000);
    CHECK(slot().state == lina::bridge::SlotState::Playing);
    CHECK(slot().position == model::TickPosition{quarter / 2});
    CHECK(playback.session(project).anySuspended);

    // While playing, a launch does not start the transport again.
    playback.launchScene(project, session.first());
    playback.advance(512);
    CHECK(playback.state(project).position ==
          tickOfFrame(24'000 + 12'000 + 512, project.tempo, 48'000));
    playback.stopTrack(project, session.midi());
    playback.advance(512);
    CHECK(slot().state == lina::bridge::SlotState::Stopping);
    // The stop takes effect on the next bar, at frame 96000.
    playback.advance(60'000);
    CHECK(slot().state == lina::bridge::SlotState::Stopped);
    CHECK(playback.session(project).tracks.at(0).suspended);
    playback.backToArrangement(project, session.midi());
    playback.advance(512);
    CHECK(!playback.session(project).anySuspended);
    playback.backToArrangement(project, std::nullopt);

    // A scene while stopped starts the transport too. Stopped, the slot
    // shows no progress.
    playback.stop();
    CHECK(!slot().position.has_value());
    playback.launchScene(project, session.first());
    CHECK(playback.state(project).playing);
    playback.advance(512);
    CHECK(slot().state == lina::bridge::SlotState::Playing);

    // Stopping the transport stops the clip (doc 05, "Transport stop and
    // restart", rule 1), and that shows at once; the track stays taken
    // over.
    playback.stop();
    CHECK(playback.state(project) == PlaybackState{});
    CHECK(slot().state == lina::bridge::SlotState::Stopped);
    CHECK(playback.session(project).tracks.at(0).suspended);
    // A request made while stopped shows at once too.
    playback.backToArrangement(project, session.midi());
    CHECK(!playback.session(project).anySuspended);
    playback.stopTrack(project, session.midi());
    playback.stopAllClips(project);
    // Nothing is remembered any more: the transport starts silent there.
    playback.play(project, {});
    playback.advance(512);
    CHECK(slot().state == lina::bridge::SlotState::Stopped);
    playback.closeOutput();
  }
  CHECK(environment.assertions.count() == 0);
}

TEST_CASE("an engine playback passes the plugin calls on to the engine",
          "[bridge]") {
  const Environment environment("bridge-plugins");
  {
    lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
    EnginePlayback playback(engine);
    model::Document document;
    const auto added =
        document.perform("edit", model::AddTrack{
                                     .kind = model::TrackKind::Audio,
                                     .name = "t",
                                     .index = 0,
                                 });
    REQUIRE(added.has_value());
    model::Device device;
    device.plugin = {
        .format = "VST3",
        .identifier = "0000002a",
        .name = "Gone",
        .vendor = "Nobody",
        .version = "1",
    };
    device.stateRef = std::string(64, 'c') + ".bin";
    const auto made = document.perform(
        "edit", model::AddDevice{
                    .track = document.project().tracks.at(0).id,
                    .device = device,
                    .index = 0,
                });
    REQUIRE(made.has_value());
    const auto madeId = made->firstAdded<model::ObjectKind::Device>();
    REQUIRE(madeId.has_value());
    const model::DeviceId id = madeId.value_or(model::DeviceId{});

    playback.setPluginCatalog({});
    playback.setStateLoader(
        [](const std::string &) -> std::expected<std::string, std::string> {
          return std::unexpected("never asked");
        });
    playback.setProject(document.project(), environment.scratch);

    // Its plugin is not known: the device is missing and has nothing to
    // give.
    const auto problems = playback.deviceProblems();
    REQUIRE(problems.size() == 1);
    CHECK(problems.front().device == id);
    CHECK(problems.front().kind == lina::engine::DeviceProblemKind::Missing);
    CHECK(problems.front().plugin.name == "Gone");
    CHECK(playback.pullDeviceState(id) == std::nullopt);
    CHECK(playback.devicesWithChangedState().empty());
    CHECK(playback.devicesMovedByAutomation().empty());
    CHECK(playback.takeTouchedParameters().empty());
    CHECK(playback.deviceParameters(id).empty());
    CHECK(!playback.deviceHasEditor(id));
    CHECK(!playback.openEditor(id, "t - Gone").has_value());
    CHECK(!playback.isEditorOpen(id));
    CHECK(!playback.parameterFromText(id, "gain", "1").has_value());
    playback.closeEditor(id);
    playback.closeAllEditors();
  }
  CHECK(environment.assertions.count() == 0);
}

TEST_CASE("an engine playback hands the metronome and the count-in to the "
          "engine",
          "[bridge][playback]") {
  const Environment environment("bridge-engine-playback-metronome");
  lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
  EnginePlayback playback(engine);
  playback.setMetronome(true);
  CHECK(engine.metronome());
  playback.setMetronome(false);
  CHECK(!engine.metronome());
  for (const auto &[bars, countIn] : std::array{
           std::pair{0, lina::engine::CountIn::None},
           std::pair{1, lina::engine::CountIn::Bar1},
           std::pair{2, lina::engine::CountIn::Bar2},
           std::pair{4, lina::engine::CountIn::Bar4},
       }) {
    playback.setCountIn(bars);
    CHECK(engine.countIn() == countIn);
  }
  CHECK_THROWS_AS(playback.setCountIn(3), std::invalid_argument);
}

TEST_CASE("an engine playback passes on what the mixer shows",
          "[bridge][playback]") {
  const Environment environment("bridge-engine-playback-mixer");
  {
    lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
    lina::engine::testing::registerTestPlugins(engine);
    EnginePlayback playback(engine);
    model::Document document;
    const model::TrackId master = document.project().master.id;
    REQUIRE(document
                .perform("edit",
                         model::AddDevice{
                             .track = master,
                             .device = lina::engine::testing::latentDevice(480),
                             .index = 0,
                         })
                .has_value());
    playback.setProject(document.project(), environment.scratch);
    CHECK(playback.compensatedDelay() == lina::bridge::CompensatedDelay{});
    playback.openSilentOutput({.sampleRate = 48000.0, .blockSize = 512},
                              [] { return 0ns; });
    playback.play(document.project(), {});
    CHECK(playback.compensatedDelay() ==
          lina::bridge::CompensatedDelay{.frames = 480, .milliseconds = 10.0});
    playback.advance(512);
    CHECK(playback.takeLevels() ==
          std::vector<lina::engine::TrackLevel>{{.track = master}});
  }
  CHECK(environment.assertions.count() == 0);
}

TEST_CASE("an export has nothing of the session or the metronome in it, and "
          "leaves both as they were",
          "[bridge][export]") {
  const Environment environment("bridge-export");
  {
    lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
    EnginePlayback playback(engine);
    SessionDocument const session;
    const model::Project &project = session.document.project();
    playback.setProject(project, environment.scratch);
    playback.setMetronome(true);
    std::chrono::nanoseconds now{0};
    playback.openSilentOutput({.sampleRate = 44'100.0, .blockSize = 128},
                              [&now] { return now; });
    playback.launchClip(project, session.clip);
    playback.advance(12'000);
    playback.stop();
    const auto before = playback.session(project);
    REQUIRE(before.anySuspended);
    // No envelope of this project: nothing to suspend.
    playback.setAutomationSuspended({model::EnvelopeId{9'999}});
    playback.setAutomationHeld(
        {{.envelope = model::EnvelopeId{9'999}, .value = 1.0}});
    playback.setMediaBase(environment.scratch);
    {
      const auto source =
          playback.startExport(project, model::TickPosition{quarter}, 48'000);
      // The transport shows as stopped, and its own calls are harmless.
      CHECK(!playback.state(project).playing);
      const auto audio = source->next(48'000);
      CHECK(audio.sampleRate == 48'000.0);
      // Nor is it on any meter.
      CHECK(playback.takeLevels().empty());
      REQUIRE(audio.channels.size() == 2);
      CHECK(std::ranges::all_of(audio.channels.at(0),
                                [](float sample) { return sample == 0.0F; }));
      playback.stop();
      CHECK_THROWS_AS(playback.play(project, {}), std::logic_error);
      // A scan that ends now reaches the engine once the export is over.
      playback.setPluginCatalog({});
      CHECK(playback.session(project) == before);
      CHECK(source->next(512).frameCount() == 512);
    }
    CHECK(playback.hasOutput());
    CHECK(playback.session(project) == before);
    playback.play(project, {});
    playback.advance(1'000);
    CHECK(playback.state(project).playing);
    playback.stop();
  }
  CHECK(environment.assertions.count() == 0);
}

TEST_CASE("an export that the engine starts with goes on through the event "
          "loop",
          "[bridge][export]") {
  const Environment environment("bridge-export-first");
  {
    // No device has been open, and what the engine put off when it was made
    // is still to come.
    lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
    EnginePlayback playback(engine);
    SessionDocument const session;
    const model::Project &project = session.document.project();
    playback.setProject(project, environment.scratch);
    const auto source = playback.startExport(project, {}, 48'000);
    for (int slice = 0; slice < 3; ++slice) {
      letTimeRun();
      // Throws when the engine has stopped.
      CHECK(source->next(512).frameCount() == 512);
    }
  }
  CHECK(environment.assertions.count() == 0);
}

TEST_CASE("an engine playback offers LINA's own devices, and plays them",
          "[bridge][playback]") {
  const Environment environment("bridge-engine-playback-built-in");
  lina::engine::Engine engine({.storageFolder = environment.scratch / "e"});
  EnginePlayback playback(engine);
  // Without a plugin catalog.
  const auto offered = playback.builtInDevices();
  CHECK(offered == lina::engine::builtInDevices());
  REQUIRE(!offered.empty());

  model::Document document;
  model::Device device;
  device.role = offered.front().role;
  device.plugin = offered.front().descriptor;
  const auto added =
      document.perform("add", model::AddDevice{
                                  .track = document.project().master.id,
                                  .device = device,
                                  .index = 0,
                              });
  REQUIRE(added.has_value());
  playback.setProject(document.project(), environment.scratch);
  CHECK(playback.deviceProblems().empty());
  CHECK(!playback.deviceParameters(document.project().master.devices.front().id)
             .empty());
  CHECK(environment.assertions.count() == 0);
}
