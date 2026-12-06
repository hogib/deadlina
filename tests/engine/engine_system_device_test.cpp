// SPDX-License-Identifier: GPL-3.0-or-later
//
// The engine on a system device, which here is a device of a fake sound
// system (lina::engine::testing::FakeSoundSystem): listed, opened and run
// by the test, block by block, with buffers of its own. No device of the
// machine is opened and no clock is read. One test case runs the device on
// a second thread.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/testing/engine_fixture.hpp"
#include "lina/engine/testing/fake_sound_system.hpp"
#include "projection_fixture.hpp"
#include "reference_signal.hpp"
#include "two_note_song.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <format>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace lina::engine;
using namespace lina::engine::testing;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeMidiClip;
using lina::model::testing::makeNote;

template <> struct Catch::StringMaker<Playhead> {
  static std::string convert(const Playhead &head) {
    return std::format("{{playing {}, frame {}, audible {}, blocks {}}}",
                       head.playing, head.frame, head.audibleFrame,
                       head.blocks);
  }
};

namespace {

/// A device that offers 44.1 and 48 kHz and blocks of 256 and 512.
FakeDeviceSpec speakers() { return {.name = "Speakers", .id = "default"}; }

SystemDeviceRequest request(double sampleRate, int blockSize,
                            std::string name = {}) {
  return {
      .name = std::move(name),
      .format = {.sampleRate = sampleRate, .blockSize = blockSize},
  };
}

bool isSilent(const AudioBuffer &audio) {
  return std::ranges::all_of(audio.channels, [](const auto &channel) {
    return firstSoundingFrame(channel) == -1;
  });
}

} // namespace

TEST_CASE("the machine's own system device type is ALSA, and making it opens "
          "nothing",
          "[engine][system]") {
  EngineFixture fixture("system-alsa-type");
  auto *type = internal::TracktionAccess::systemDeviceType(fixture.engine);
  REQUIRE(type != nullptr);
  CHECK(type->getTypeName() == "ALSA");
  // Asked again, the same one.
  CHECK(internal::TracktionAccess::systemDeviceType(fixture.engine) == type);
  CHECK(!fixture.engine.systemDevice().has_value());
  CHECK(internal::TracktionAccess::engine(fixture.engine)
            .getDeviceManager()
            .deviceManager.getCurrentAudioDevice() == nullptr);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("system devices are listed with what they offer",
          "[engine][system]") {
  EngineFixture fixture("system-list");
  const FakeSoundSystem sound({
      {.name = "Card", .sampleRates = {96000.0}, .blockSizes = {64}},
      speakers(),
      {.name = "Gone", .vanishes = true},
  });
  sound.install(fixture.engine);

  const auto devices = fixture.engine.listSystemDevices();
  REQUIRE(devices.size() == 3);
  CHECK(devices.at(0).name == "Card");
  CHECK(!devices.at(0).isDefault);
  CHECK(devices.at(0).sampleRates == std::vector{96000.0});
  CHECK(devices.at(0).blockSizes == std::vector{64});
  CHECK(devices.at(1).name == "Speakers");
  CHECK(devices.at(1).isDefault);
  CHECK(devices.at(1).sampleRates == std::vector{44100.0, 48000.0});
  CHECK(devices.at(1).blockSizes == std::vector{256, 512});
  // A device that cannot be asked is listed with nothing on offer.
  CHECK(devices.at(2).name == "Gone");
  CHECK(!devices.at(2).isDefault);
  CHECK(devices.at(2).sampleRates.empty());
  CHECK(devices.at(2).blockSizes.empty());
  // Asked, and closed again.
  CHECK(sound.devicesMade() == 2);
  CHECK(!sound.opened().has_value());
  CHECK(!fixture.engine.systemDevice().has_value());
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the default system device or a named one is opened and runs",
          "[engine][system]") {
  EngineFixture fixture("system-open");
  const FakeSoundSystem sound({speakers(), {.name = "Card"}});
  sound.install(fixture.engine);

  const auto opened = fixture.engine.openSystemDevice(request(48000.0, 512));
  REQUIRE(opened.has_value());
  const SystemDevice expected{
      .name = "Speakers",
      .format = {.sampleRate = 48000.0, .blockSize = 512},
      .outputLatency = 0,
  };
  CHECK(*opened == expected);
  CHECK(fixture.engine.systemDevice() == expected);
  CHECK(!fixture.engine.hasManualDevice());
  CHECK(!fixture.engine.systemDeviceFailure().has_value());
  // The fake was opened as the engine says, and the engine's callback is
  // on it.
  CHECK(sound.opened() == FakeSoundSystem::Opened{
                              .name = "Speakers",
                              .sampleRate = 48000.0,
                              .blockSize = 512,
                              .started = true,
                          });
  // Through the engine's hosted device, as the manual device is.
  auto *device = internal::TracktionAccess::engine(fixture.engine)
                     .getDeviceManager()
                     .deviceManager.getCurrentAudioDevice();
  REQUIRE(device != nullptr);
  CHECK(device->getTypeName() == "Hosted Device");
  CHECK(device->getCurrentSampleRate() == 48000.0);
  CHECK(device->getCurrentBufferSizeSamples() == 512);

  // Another by name: the first is closed.
  const auto card =
      fixture.engine.openSystemDevice(request(44100.0, 256, "Card"));
  REQUIRE(card.has_value());
  CHECK(card.value_or(SystemDevice{}).name == "Card");
  CHECK(sound.opened() == FakeSoundSystem::Opened{
                              .name = "Card",
                              .sampleRate = 44100.0,
                              .blockSize = 256,
                              .started = true,
                          });
  CHECK(fixture.engine.systemDevice().value_or(SystemDevice{}).format ==
        StreamFormat{.sampleRate = 44100.0, .blockSize = 256});

  fixture.engine.closeSystemDevice();
  CHECK(!fixture.engine.systemDevice().has_value());
  CHECK(!sound.opened().has_value());
  CHECK(internal::TracktionAccess::engine(fixture.engine)
            .getDeviceManager()
            .deviceManager.getCurrentAudioDevice() == nullptr);
  // Closing again changes nothing.
  fixture.engine.closeSystemDevice();
  CHECK(!fixture.engine.systemDevice().has_value());
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a system device runs at the format it offers nearest to the one "
          "asked for",
          "[engine][system]") {
  EngineFixture fixture("system-format");
  // The same offer, listed the other way round.
  const FakeSoundSystem sound({
      speakers(),
      {
          .name = "Backwards",
          .sampleRates = {48000.0, 44100.0},
          .blockSizes = {512, 256},
      },
  });
  sound.install(fixture.engine);

  const auto obtained = [&](double sampleRate, int blockSize,
                            const std::string &name = "Speakers") {
    const auto opened =
        fixture.engine.openSystemDevice(request(sampleRate, blockSize, name));
    REQUIRE(opened.has_value());
    const StreamFormat format = opened.value_or(SystemDevice{}).format;
    CHECK(sound.opened() == FakeSoundSystem::Opened{
                                .name = name,
                                .sampleRate = format.sampleRate,
                                .blockSize = format.blockSize,
                                .started = true,
                            });
    return format;
  };
  CHECK(obtained(44100.0, 256) ==
        StreamFormat{.sampleRate = 44100.0, .blockSize = 256});
  CHECK(obtained(96000.0, 4096) ==
        StreamFormat{.sampleRate = 48000.0, .blockSize = 512});
  CHECK(obtained(22050.0, 32) ==
        StreamFormat{.sampleRate = 44100.0, .blockSize = 256});
  // Halfway between two goes to the larger, in whatever order they come.
  CHECK(obtained(46050.0, 384) ==
        StreamFormat{.sampleRate = 48000.0, .blockSize = 512});
  CHECK(obtained(46050.0, 384, "Backwards") ==
        StreamFormat{.sampleRate = 48000.0, .blockSize = 512});
  CHECK(obtained(44000.0, 300, "Backwards") ==
        StreamFormat{.sampleRate = 44100.0, .blockSize = 256});
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a system device that cannot be opened is a failure returned, and "
          "leaves no device",
          "[engine][system]") {
  EngineFixture fixture("system-open-failures");
  FakeSoundSystem sound({
      speakers(),
      {.name = "Gone", .vanishes = true},
      {.name = "Mute", .sampleRates = {}},
      {.name = "Rigid", .blockSizes = {}},
      {
          .name = "Busy",
          .openError = "The device \"Busy\" is busy (another application "
                       "is using it).",
      },
      {.name = "Liar", .reportedSampleRate = 0.0},
      {.name = "Fibber", .reportedBlockSize = 0},
  });
  sound.install(fixture.engine);

  const auto refused = [&](const std::string &name, const std::string &reason) {
    CAPTURE(name);
    fixture.engine.openManualDevice({.sampleRate = 48000.0, .blockSize = 512});
    const auto opened =
        fixture.engine.openSystemDevice(request(48000.0, 512, name));
    REQUIRE(!opened.has_value());
    CAPTURE(opened.error());
    CHECK(opened.error().find(reason) != std::string::npos);
    // Whatever was open was closed first.
    CHECK(!fixture.engine.systemDevice().has_value());
    CHECK(!fixture.engine.hasManualDevice());
    CHECK(!sound.opened().has_value());
  };
  refused("Nowhere", "there is no sound output device named \"Nowhere\"");
  refused("Gone", "cannot open the sound device \"Gone\"");
  refused("Mute", "offers no format");
  refused("Rigid", "offers no format");
  refused("Busy", R"("Busy": The device "Busy" is busy)");
  refused("Liar", "does not say what format it runs at");
  refused("Fibber", "does not say what format it runs at");

  // A failure with a system device open closes that one too.
  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 512)).has_value());
  REQUIRE(sound.opened().has_value());
  const auto busy =
      fixture.engine.openSystemDevice(request(48000.0, 512, "Busy"));
  REQUIRE(!busy.has_value());
  CHECK(!fixture.engine.systemDevice().has_value());
  CHECK(!sound.opened().has_value());

  // A machine without any output device.
  const FakeSoundSystem silence({});
  silence.install(fixture.engine);
  const auto none = fixture.engine.openSystemDevice(request(48000.0, 512));
  REQUIRE(!none.has_value());
  CHECK(none.error() == "no sound output device was found");

  // A format that is no format is the caller's mistake, and changes
  // nothing.
  fixture.engine.openManualDevice({.sampleRate = 48000.0, .blockSize = 512});
  CHECK_THROWS_AS((void)fixture.engine.openSystemDevice(request(0.0, 512)),
                  std::invalid_argument);
  CHECK_THROWS_AS((void)fixture.engine.openSystemDevice(request(48000.0, 0)),
                  std::invalid_argument);
  CHECK(fixture.engine.hasManualDevice());
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the default system device is the sound system's shared one, or "
          "there is none",
          "[engine][system]") {
  EngineFixture fixture("system-default");
  // Listed first, as JUCE lists whatever comes first when there is no
  // "default" device: a card's own device, never taken for the default.
  const FakeDeviceSpec card{
      .name = "Card, Front",
      .id = "front:CARD=0",
  };
  const FakeDeviceSpec pulse{
      .name = "PulseAudio Sound Server",
      .id = "pulse",
  };
  const FakeDeviceSpec pipewire{
      .name = "PipeWire Sound Server",
      .id = "pipewire",
  };
  const auto defaults = [&](const std::vector<FakeDeviceSpec> &devices) {
    const FakeSoundSystem sound(devices);
    sound.install(fixture.engine);
    std::vector<std::string> marked;
    for (const auto &device : fixture.engine.listSystemDevices()) {
      if (device.isDefault) {
        marked.push_back(device.name);
      }
    }
    const auto opened = fixture.engine.openSystemDevice(request(48000.0, 512));
    CHECK(marked.size() <= 1);
    CHECK(opened.has_value() == !marked.empty());
    if (opened) {
      CHECK(marked == std::vector{opened->name});
      CHECK(sound.opened().value_or(FakeSoundSystem::Opened{}).name ==
            opened->name);
      fixture.engine.closeSystemDevice();
      return opened->name;
    }
    CHECK(opened.error().find("no shared default output device") !=
          std::string::npos);
    CHECK(!sound.opened().has_value());
    return std::string{};
  };
  CHECK(defaults({card, pulse, pipewire, speakers()}) == "Speakers");
  CHECK(defaults({card, pulse, pipewire}) == "PipeWire Sound Server");
  CHECK(defaults({card, pulse}) == "PulseAudio Sound Server");
  // A default that the sound system names but does not list is passed over.
  CHECK(defaults({
            card,
            {.name = "Default ALSA Output", .id = "default", .unlisted = true},
            pulse,
        }) == "PulseAudio Sound Server");
  CHECK(defaults({card}).empty());

  // No sound system at all.
  FakeSoundSystem::installNone(fixture.engine);
  CHECK(fixture.engine.listSystemDevices().empty());
  const auto none = fixture.engine.openSystemDevice(request(48000.0, 512));
  REQUIRE(!none.has_value());
  CHECK(none.error() == "this build has no sound system to open");
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a system device that throws on the way in or out leaves no device "
          "open",
          "[engine][system]") {
  EngineFixture fixture("system-throws");
  addTwoNoteSong(fixture.engine);
  const FakeSoundSystem sound({
      {.name = "Stuck", .id = "default", .startsAllowed = 0},
      {.name = "Once", .startsAllowed = 1},
  });
  sound.install(fixture.engine);

  // Thrown while attaching the device to the edit.
  fixture.engine.openManualDevice({.sampleRate = 48000.0, .blockSize = 512});
  CHECK_THROWS_AS((void)fixture.engine.openSystemDevice(request(48000.0, 512)),
                  std::runtime_error);
  CHECK(!fixture.engine.systemDevice().has_value());
  CHECK(!fixture.engine.hasManualDevice());
  CHECK(!sound.opened().has_value());
  CHECK_THROWS_AS(fixture.engine.play(), std::logic_error);

  // Thrown while a render puts the device back: the render is whole, and
  // the device is closed.
  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 512, "Once"))
              .has_value());
  const auto rendered = fixture.engine.renderOffline({
      .format = {.sampleRate = 48000.0, .blockSize = 512},
      .startFrame = 0,
      .frameCount = songFrameCount,
  });
  CHECK(firstSoundingFrame(rendered.channels.at(0)) == 24000);
  CHECK(!fixture.engine.systemDevice().has_value());
  CHECK(!fixture.engine.hasManualDevice());
  CHECK(!sound.opened().has_value());
  // The engine is fine for what comes next.
  fixture.engine.openManualDevice({.sampleRate = 48000.0, .blockSize = 512});
  fixture.engine.play();
  CHECK(firstSoundingFrame(
            fixture.engine.process(songFrameCount).channels.at(0)) == 24000);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a system device and the manual device exclude each other",
          "[engine][system]") {
  EngineFixture fixture("system-exclusive");
  const FakeSoundSystem sound({speakers()});
  sound.install(fixture.engine);

  fixture.engine.openManualDevice({.sampleRate = 44100.0, .blockSize = 64});
  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 512)).has_value());
  CHECK(!fixture.engine.hasManualDevice());
  CHECK(sound.opened().has_value());
  // The manual device is not there to close, nor to run.
  fixture.engine.closeManualDevice();
  CHECK(sound.opened().has_value());
  CHECK_THROWS_AS((void)fixture.engine.process(16), std::logic_error);

  fixture.engine.openManualDevice({.sampleRate = 44100.0, .blockSize = 64});
  CHECK(fixture.engine.hasManualDevice());
  CHECK(!fixture.engine.systemDevice().has_value());
  CHECK(!sound.opened().has_value());
  // The system device is not there to close.
  fixture.engine.closeSystemDevice();
  CHECK(fixture.engine.hasManualDevice());
  CHECK(fixture.engine.process(16).frameCount() == 16);

  // Replacing the type of system device closes one that is open.
  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 512)).has_value());
  const FakeSoundSystem other({speakers()});
  other.install(fixture.engine);
  CHECK(!fixture.engine.systemDevice().has_value());
  CHECK(!sound.opened().has_value());
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a system device plays what the manual device plays, bit for bit",
          "[engine][system]") {
  EngineFixture fixture("system-same-samples");
  addTwoNoteSong(fixture.engine);
  FakeSoundSystem sound({
      speakers(),
      {.name = "Surround", .outputChannels = 4, .nullChannel = 2},
  });
  sound.install(fixture.engine);

  fixture.engine.openManualDevice(
      {.sampleRate = songSampleRate, .blockSize = 512});
  fixture.engine.play();
  const auto manual = fixture.engine.process(songFrameCount);
  REQUIRE(firstSoundingFrame(manual.channels.at(0)) == 24000);
  REQUIRE(manual.channels.at(0).at(24000) == 1.0F);

  REQUIRE(fixture.engine.openSystemDevice(request(songSampleRate, 512))
              .has_value());
  // Running before playback: silence.
  CHECK(isSilent(sound.run(1000)));
  fixture.engine.play();
  // In blocks of 512 and one of 320 at the end, as process() runs them.
  const auto system = sound.run(songFrameCount);
  // Tolerance: none.
  CHECK(identical(system, manual));

  // Callbacks longer than a block are run in blocks of the block size, and
  // channels beyond the engine's two get silence.
  REQUIRE(
      fixture.engine.openSystemDevice(request(songSampleRate, 512, "Surround"))
          .has_value());
  fixture.engine.play();
  std::vector<std::vector<float>> surround(4);
  for (std::int64_t done = 0; done < songFrameCount; done += 1200) {
    const auto played = sound.runCallback(1200);
    REQUIRE(played.size() == 4);
    for (std::size_t channel = 0; channel < 4; ++channel) {
      surround.at(channel).insert(surround.at(channel).end(),
                                  played.at(channel).begin(),
                                  played.at(channel).end());
    }
  }
  fixture.engine.openManualDevice(
      {.sampleRate = songSampleRate, .blockSize = 512});
  fixture.engine.play();
  std::vector<std::vector<float>> pieces(2);
  for (std::int64_t done = 0; done < songFrameCount; done += 1200) {
    const auto piece = fixture.engine.process(1200);
    for (std::size_t channel = 0; channel < 2; ++channel) {
      pieces.at(channel).insert(pieces.at(channel).end(),
                                piece.channels.at(channel).begin(),
                                piece.channels.at(channel).end());
    }
  }
  // Tolerance: none.
  CHECK(surround.at(0) == pieces.at(0));
  CHECK(surround.at(1) == pieces.at(1));
  CHECK(firstSoundingFrame(surround.at(0)) == 24000);
  CHECK(surround.at(2).empty());
  CHECK(surround.at(3).size() == pieces.at(0).size());
  CHECK(firstSoundingFrame(surround.at(3)) == -1);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("play, stop and a changed edit on a system device",
          "[engine][system]") {
  EngineFixture fixture("system-play-stop");
  auto &track = addTwoNoteSong(fixture.engine);
  FakeSoundSystem sound({speakers()});
  sound.install(fixture.engine);
  REQUIRE(fixture.engine.openSystemDevice(request(songSampleRate, 512))
              .has_value());
  CHECK(!fixture.engine.isPlaying());

  fixture.engine.play();
  CHECK(fixture.engine.isPlaying());
  const auto first = sound.run(songFrameCount);
  CHECK(firstSoundingFrame(first.channels.at(0)) == 24000);

  // Stopped in the middle of the first note: silence.
  fixture.engine.play();
  CHECK(sound.run(30000).channels.at(0).at(29999) != 0.0F);
  fixture.engine.stop();
  CHECK(!fixture.engine.isPlaying());
  CHECK(isSilent(sound.run(2000)));
  // And played again, the same.
  fixture.engine.play();
  // Tolerance: none.
  CHECK(identical(sound.run(songFrameCount), first));

  // A clip added ahead of the playhead is heard on its frame: beat 2.5 is
  // frame 60000.
  fixture.engine.play();
  const auto head = sound.run(30000);
  const std::array note{
      Note{.pitch = 64, .startBeat = 0.0, .lengthBeats = 0.25, .velocity = 127},
  };
  addMidiClip(track, 2.5, 0.5, note);
  fixture.engine.syncGraph();
  CHECK(fixture.engine.isPlaying());
  const auto tail = sound.run(songFrameCount - 30000);
  CHECK(firstSoundingFrame(
            std::span(tail.channels.at(0)).subspan(54000 - 30000)) ==
        60000 - 54000);
  CHECK(tail.channels.at(0).at(60000 - 30000) == 1.0F);
  CHECK(head.channels.at(0).at(29999) != 0.0F);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the document's edits reach a system device while it plays",
          "[engine][system]") {
  ProjectionFixture fixture("system-apply-changes");
  const auto track = fixture.addToneTrack();
  FakeSoundSystem sound({speakers()});
  sound.install(fixture.engine);
  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 512)).has_value());

  fixture.engine.play();
  const auto head = sound.run(30000);
  CHECK(isSilent(head));
  // A note on beat 2, which is frame 48000 at 120 beats per minute.
  fixture.addClip(track, makeMidiClip(beat(2), beats(1),
                                      {makeNote(69, beat(0), beats(1), 127)}));
  CHECK(fixture.engine.isPlaying());
  const auto tail = sound.run(30000);
  CHECK(firstSoundingFrame(tail.channels.at(0)) == 48000 - 30000);
  CHECK(tail.channels.at(0).at(48000 - 30000) == 1.0F);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the playhead counts the frames the manual device ran",
          "[engine][system][playhead]") {
  EngineFixture fixture("playhead-manual");
  addTwoNoteSong(fixture.engine);
  CHECK(fixture.engine.playhead() == Playhead{});
  fixture.engine.openManualDevice(
      {.sampleRate = songSampleRate, .blockSize = 512});
  CHECK(fixture.engine.playhead() == Playhead{});

  // Blocks while stopped are counted and move nothing.
  std::ignore = fixture.engine.process(1000);
  CHECK(fixture.engine.playhead() == Playhead{.blocks = 2});

  // From the start frame, before and after blocks of any length.
  fixture.engine.play(20000);
  CHECK(fixture.engine.playhead() == Playhead{.playing = true,
                                              .frame = 20000,
                                              .audibleFrame = 20000,
                                              .blocks = 2});
  std::ignore = fixture.engine.process(1000);
  CHECK(fixture.engine.playhead() == Playhead{.playing = true,
                                              .frame = 21000,
                                              .audibleFrame = 21000,
                                              .blocks = 4});
  std::ignore = fixture.engine.process(1);
  CHECK(fixture.engine.playhead().frame == 21001);

  // Stopped: it stays where playback ended.
  fixture.engine.stop();
  std::ignore = fixture.engine.process(512);
  CHECK(fixture.engine.playhead() == Playhead{.playing = false,
                                              .frame = 21001,
                                              .audibleFrame = 21001,
                                              .blocks = 6});

  // Played again from the start.
  fixture.engine.play();
  CHECK(fixture.engine.playhead().frame == 0);
  std::ignore = fixture.engine.process(songFrameCount);
  CHECK(fixture.engine.playhead().frame == songFrameCount);

  // A render leaves it at the start.
  std::ignore = fixture.engine.renderOffline({
      .format = {.sampleRate = 44100.0, .blockSize = 256},
      .startFrame = 1000,
      .frameCount = 100,
  });
  CHECK(fixture.engine.playhead() == Playhead{});
  fixture.engine.closeManualDevice();
  CHECK(fixture.engine.playhead() == Playhead{});
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the playhead of a system device allows for its output latency",
          "[engine][system][playhead]") {
  EngineFixture fixture("playhead-system");
  addTwoNoteSong(fixture.engine);
  FakeSoundSystem sound({
      {
          .name = "Speakers",
          .id = "default",
          .sampleRates = {48000.0},
          .blockSizes = {256},
          .outputLatency = 300,
      },
  });
  sound.install(fixture.engine);
  const auto opened = fixture.engine.openSystemDevice(request(48000.0, 512));
  REQUIRE(opened.has_value());
  CHECK(opened.value_or(SystemDevice{}).outputLatency == 300);

  std::ignore = sound.run(512);
  CHECK(fixture.engine.playhead() == Playhead{.blocks = 2});
  fixture.engine.play(10000);
  CHECK(fixture.engine.playhead() == Playhead{.playing = true,
                                              .frame = 10000,
                                              .audibleFrame = 10000,
                                              .blocks = 2});
  // Not before the start while the first frames are still on their way.
  std::ignore = sound.run(256);
  CHECK(fixture.engine.playhead() == Playhead{.playing = true,
                                              .frame = 10256,
                                              .audibleFrame = 10000,
                                              .blocks = 3});
  std::ignore = sound.run(256);
  CHECK(fixture.engine.playhead() == Playhead{.playing = true,
                                              .frame = 10512,
                                              .audibleFrame = 10212,
                                              .blocks = 4});
  std::ignore = sound.run(25600);
  CHECK(fixture.engine.playhead().audibleFrame == 10512 + 25600 - 300);

  fixture.engine.stop();
  std::ignore = sound.run(256);
  CHECK(fixture.engine.playhead() == Playhead{.playing = false,
                                              .frame = 36112,
                                              .audibleFrame = 35812,
                                              .blocks = 105});
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the device's thread does not wait for a run request half "
          "written, and counts a block it started before the run",
          "[engine][system][playhead]") {
  EngineFixture fixture("playhead-torn");
  addTwoNoteSong(fixture.engine);
  FakeSoundSystem sound({
      {
          .name = "Speakers",
          .id = "default",
          .sampleRates = {48000.0},
          .blockSizes = {256},
          .outputLatency = 300,
      },
  });
  sound.install(fixture.engine);
  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 256)).has_value());
  auto &requests =
      internal::TracktionAccess::blockRunner(fixture.engine).runRequests();

  // play() has published its run, and a write is under way again, as when
  // the message thread is preempted half-way: the next block does not
  // wait, and goes on with the last whole request.
  fixture.engine.play(10000);
  requests.beginStore();
  CHECK(!requests.tryLoad().has_value());
  std::ignore = sound.run(256);
  // That block played from the start frame, but under the old run: the
  // playhead shows the start until it hears of the new one.
  CHECK(fixture.engine.playhead() == Playhead{.playing = true,
                                              .frame = 10000,
                                              .audibleFrame = 10000,
                                              .blocks = 1});
  requests.endStore();
  REQUIRE(requests.tryLoad().has_value());
  std::ignore = sound.run(256);
  // Both blocks count as played: 512 frames, of which 300 are on their way.
  CHECK(fixture.engine.playhead() == Playhead{.playing = true,
                                              .frame = 10512,
                                              .audibleFrame = 10212,
                                              .blocks = 2});
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("after a change of tempo the playhead keeps its musical place",
          "[engine][system][playhead]") {
  ProjectionFixture fixture("playhead-tempo");
  // 60 beats per minute: a beat is 48000 frames.
  fixture.setTempo(6'000);
  FakeSoundSystem sound({
      {
          .name = "Speakers",
          .id = "default",
          .sampleRates = {48000.0},
          .blockSizes = {500},
      },
  });
  sound.install(fixture.engine);
  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 500)).has_value());

  fixture.engine.play();
  std::ignore = sound.run(60'000);
  CHECK(fixture.engine.playhead().frame == 60'000);
  // 1.25 beats in. At 300 beats per minute that is frame 12000.
  fixture.setTempo(30'000);
  std::ignore = sound.run(500);
  CHECK(fixture.engine.playhead().frame == 12'500);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a render with a system device open leaves it as it was",
          "[engine][system]") {
  EngineFixture fixture("system-render");
  addTwoNoteSong(fixture.engine);
  FakeSoundSystem sound(
      {{.name = "Speakers", .id = "default", .outputLatency = 128}});
  sound.install(fixture.engine);
  const RenderRequest render{
      .format = {.sampleRate = 44100.0, .blockSize = 256},
      .startFrame = 0,
      .frameCount = 30000,
  };
  const auto alone = fixture.engine.renderOffline(render);
  REQUIRE(firstSoundingFrame(alone.channels.at(0)) == 22050);

  const auto opened =
      fixture.engine.openSystemDevice(request(songSampleRate, 512));
  REQUIRE(opened.has_value());
  fixture.engine.play();
  const auto played = sound.run(songFrameCount);
  fixture.engine.play();
  REQUIRE(sound.run(30000).channels.at(0).at(29999) != 0.0F);

  // The render is what it is without any device. Tolerance: none.
  CHECK(identical(fixture.engine.renderOffline(render), alone));
  // The device is still open, running again, stopped and silent.
  CHECK(fixture.engine.systemDevice() == opened.value());
  CHECK(!fixture.engine.hasManualDevice());
  CHECK(sound.opened().value_or(FakeSoundSystem::Opened{}).started);
  CHECK(!fixture.engine.isPlaying());
  const auto idle = sound.run(1000);
  CHECK(idle.sampleRate == songSampleRate);
  CHECK(isSilent(idle));
  // And it plays as before, its latency still allowed for. Tolerance: none.
  fixture.engine.play();
  CHECK(identical(sound.run(songFrameCount), played));
  CHECK(fixture.engine.playhead().audibleFrame == songFrameCount - 128);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a system device that fails stops playback and is reported",
          "[engine][system]") {
  EngineFixture fixture("system-failure");
  addTwoNoteSong(fixture.engine);
  FakeSoundSystem sound({speakers()});
  sound.install(fixture.engine);
  CHECK(!fixture.engine.systemDeviceFailure().has_value());

  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 512)).has_value());
  fixture.engine.play();
  // Into the first note, which sounds from frame 24000 to 36000.
  REQUIRE(sound.run(25600).channels.at(0).at(25599) != 0.0F);
  REQUIRE(fixture.engine.isPlaying());

  // An error: the transport no longer claims to play, the device runs on
  // without harm, and what it plays is silence, where the note would sound.
  sound.reportError("the card was unplugged");
  CHECK(isSilent(sound.run(4096)));
  CHECK(!fixture.engine.isPlaying());
  CHECK(!fixture.engine.playhead().playing);
  CHECK(fixture.engine.systemDeviceFailure() ==
        "the sound device \"Speakers\" reported an error: the card was "
        "unplugged");
  const auto blocks = fixture.engine.playhead().blocks;
  CHECK(isSilent(sound.run(1024)));
  CHECK(fixture.engine.playhead().blocks == blocks + 2);
  // The first failure is the one told.
  sound.reportError("again");
  CHECK(
      fixture.engine.systemDeviceFailure().value_or("").ends_with("unplugged"));
  fixture.engine.stop();
  fixture.engine.closeSystemDevice();
  CHECK(!fixture.engine.systemDeviceFailure().has_value());

  // A device that stops calling back, saying so.
  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 512)).has_value());
  CHECK(!fixture.engine.systemDeviceFailure().has_value());
  fixture.engine.play();
  std::ignore = sound.run(512);
  sound.stopByItself();
  CHECK(!fixture.engine.isPlaying());
  CHECK(fixture.engine.systemDeviceFailure() ==
        "the sound device \"Speakers\" stopped");
  CHECK_THROWS_AS(sound.run(512), std::logic_error);
  // Playing again plays nothing and does not claim to.
  fixture.engine.play();
  CHECK(!fixture.engine.isPlaying());
  CHECK(fixture.engine.systemDevice().has_value());

  // Opening it again starts afresh.
  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 512)).has_value());
  CHECK(!fixture.engine.systemDeviceFailure().has_value());
  fixture.engine.play();
  CHECK(fixture.engine.isPlaying());
  CHECK(firstSoundingFrame(sound.run(songFrameCount).channels.at(0)) == 24000);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("system devices are refused on any thread but the message thread",
          "[engine][system]") {
  EngineFixture fixture("system-wrong-thread");
  const FakeSoundSystem sound({speakers()});
  sound.install(fixture.engine);
  int refused = 0;
  const auto expectRefusal = [&refused](const auto &call) {
    try {
      call();
    } catch (const std::logic_error &) {
      ++refused;
    }
  };
  std::thread other([&] {
    expectRefusal([&] { std::ignore = fixture.engine.listSystemDevices(); });
    expectRefusal([&] {
      std::ignore = fixture.engine.openSystemDevice(request(48000.0, 512));
    });
    expectRefusal([&] { fixture.engine.closeSystemDevice(); });
  });
  other.join();
  CHECK(refused == 3);
  CHECK(sound.devicesMade() == 0);
  CHECK(fixture.assertions.count() == 0);
}

// Left out of the coverage run (CMakePresets.json): which retries of the
// playhead's lock-free reads it reaches depends on timing.
TEST_CASE("a system device runs on a thread of its own while the message "
          "thread plays and reads the playhead",
          "[engine][system][threads]") {
  // Aimed at ThreadSanitizer: the device's thread and the message thread
  // meet only through the engine's atomics, the engine's own, and the
  // fake's lock around each callback.
  EngineFixture fixture("system-threads");
  addTwoNoteSong(fixture.engine);
  FakeSoundSystem sound({speakers()});
  sound.install(fixture.engine);
  REQUIRE(fixture.engine.openSystemDevice(request(48000.0, 256)).has_value());

  std::atomic<bool> done{false};
  std::atomic<bool> threw{false};
  std::thread device([&] {
    try {
      while (!done.load()) {
        std::ignore = sound.runCallback(256);
      }
    } catch (...) {
      threw.store(true);
    }
  });
  // Spins until the device has run `count` more blocks, and checks that
  // the playhead never runs backwards meanwhile. Gives up, and fails, after
  // far more reads than that takes, so a device thread that stalls fails
  // the test instead of hanging it.
  const auto watch = [&](std::uint64_t count) {
    constexpr std::int64_t maxReads = 2'000'000'000;
    const std::uint64_t until = fixture.engine.playhead().blocks + count;
    std::int64_t last = fixture.engine.playhead().frame;
    bool forwards = true;
    std::int64_t reads = 0;
    for (Playhead head = fixture.engine.playhead(); head.blocks < until;
         head = fixture.engine.playhead()) {
      forwards =
          forwards && head.frame >= last && head.audibleFrame <= head.frame;
      last = head.frame;
      if (++reads > maxReads || threw.load()) {
        return false;
      }
    }
    return forwards;
  };

  fixture.engine.play();
  CHECK(watch(40));
  CHECK(fixture.engine.playhead().frame > 0);
  fixture.engine.play(24000);
  CHECK(fixture.engine.playhead().frame >= 24000);
  CHECK(watch(40));
  fixture.engine.syncGraph();
  CHECK(watch(20));
  CHECK(fixture.engine.playhead().frame > 24000);
  fixture.engine.stop();
  const std::int64_t stopped = fixture.engine.playhead().frame;
  CHECK(watch(20));
  CHECK(!fixture.engine.playhead().playing);
  CHECK(fixture.engine.playhead().frame >= stopped);

  done.store(true);
  device.join();
  CHECK(!threw.load());
  fixture.engine.closeSystemDevice();
  CHECK(fixture.assertions.count() == 0);
}
