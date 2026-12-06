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
#include "lina/engine/testing/fake_sound_system.hpp"
#include "lina/engine/testing/test_environment.hpp"
#include "lina/model/command.hpp"
#include "lina/model/document.hpp"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QEventLoop>
#include <QTimer>

#include <array>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <stdexcept>
#include <string>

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
