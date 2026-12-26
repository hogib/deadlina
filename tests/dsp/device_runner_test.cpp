// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "lina/dsp/denormals.hpp"
#include "lina/dsp/device_runner.hpp"
#include "lina/dsp/devices.hpp"
#include "lina/dsp/testing/device_testing.hpp"
#include "lina/dsp/testing/test_devices.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <ranges>
#include <span>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

using namespace lina::dsp;
using namespace lina::dsp::testing;

namespace {

/// A runner and one long input, played piece by piece.
struct Playing {
  Playing(const DeviceType &type, std::vector<double> values)
      : runner(type,
               {
                   .sampleRate = 48'000.0,
                   .maxFrames = 256,
                   .maxEvents = 8,
                   .values = values,
               }),
        input(steady(testDelay(), 48'000.0, 1.0, 110.0).input), audio(input) {}

  void play(std::size_t frames, bool bypassed) {
    runner.process({
        .left = std::span(audio.left).subspan(at, frames),
        .right = std::span(audio.right).subspan(at, frames),
        .bypassed = bypassed,
    });
    at += frames;
  }
  /// Whether [from, to) of the output is the input times `gain`, `delay`
  /// frames late.
  [[nodiscard]] bool is(std::size_t from, std::size_t to, float gain,
                        std::size_t delay) const {
    return std::ranges::all_of(
        std::views::iota(from, to), [&](std::size_t frame) {
          return audio.left.at(frame) == gain * input.left.at(frame - delay) &&
                 audio.right.at(frame) == gain * input.right.at(frame - delay);
        });
  }

  DeviceRunner runner;
  Stereo input;
  Stereo audio;
  std::size_t at{0};
};

/// 10 ms at 48 kHz.
constexpr std::size_t fade = 480;

/// Keeps the controllers it was started with last. An AllSoundOff makes it
/// fault.
class StartRecorder final : public DeviceType {
public:
  [[nodiscard]] const DeviceDescription &description() const override {
    return description_;
  }
  [[nodiscard]] std::unique_ptr<Processor> makeProcessor() const override {
    return std::make_unique<Sound>(*this);
  }
  [[nodiscard]] std::vector<EventBody> controllers() const {
    const auto kept = std::span(controllers_).first(count_);
    return {kept.begin(), kept.end()};
  }

private:
  class Sound final : public Processor {
  public:
    explicit Sound(const StartRecorder &type) : type_(&type) {}
    void prepare([[maybe_unused]] double sampleRate,
                 [[maybe_unused]] std::size_t maxFrames) override {}
    void reset(const Start &start) [[clang::nonblocking]] override {
      type_->count_ = start.controllers.size();
      for (const auto &[kept, event] :
           std::views::zip(type_->controllers_, start.controllers)) {
        kept = event.body;
      }
    }
    void process(const ProcessBlock &block) [[clang::nonblocking]] override {
      for (const Event &event : block.events) {
        if (std::holds_alternative<AllSoundOff>(event.body)) {
          block.left.front() = std::numeric_limits<float>::infinity();
        }
      }
    }

  private:
    const StartRecorder *type_;
  };

  DeviceDescription description_{
      .id = "start-recorder",
      .name = "Start recorder",
      .parameters = {},
  };
  mutable std::array<EventBody, 16> controllers_{};
  mutable std::size_t count_{0};
};

/// Writes out the number its content is, mixed as ContentChange asks.
class ChangeRecorder final : public DeviceType {
public:
  [[nodiscard]] const DeviceDescription &description() const override {
    return description_;
  }
  [[nodiscard]] std::unique_ptr<Processor> makeProcessor() const override {
    return std::make_unique<Sound>();
  }
  [[nodiscard]] static std::shared_ptr<const Content> contentOf(float number) {
    return std::make_shared<Number>(number);
  }

private:
  class Number final : public Content {
  public:
    explicit Number(float number) : number_(number) {}
    static float of(const Content *content) [[clang::nonblocking]] {
      const auto *number = dynamic_cast<const Number *>(content);
      return number == nullptr ? 0.0F : number->number_;
    }

  private:
    float number_;
  };
  class Sound final : public Processor {
  public:
    void prepare([[maybe_unused]] double sampleRate,
                 [[maybe_unused]] std::size_t maxFrames) override {}
    void reset([[maybe_unused]] const Start &start)
        [[clang::nonblocking]] override {}
    void process(const ProcessBlock &block) [[clang::nonblocking]] override {
      std::size_t frame = 0;
      for (float &sample : block.left) {
        const auto share = static_cast<float>(block.change.newShare(frame++));
        sample = (share * Number::of(block.content)) +
                 ((1.0F - share) * Number::of(block.change.previous));
      }
    }
  };

  DeviceDescription description_{
      .id = "change-recorder",
      .name = "Change recorder",
      .parameters = {},
  };
};

} // namespace

TEST_CASE("a bypassed device passes its input bit for bit, and fades on the "
          "way there and back",
          "[dsp][runner]") {
  // The gain tool at a fourth of the level... of its width's side: -12 dB.
  std::vector<double> values = defaultValues(gainStereo());
  const ParameterInfo &gain = gainStereo().description().parameters.front();
  values.front() = gain.toNormalised(-12.0);
  const auto level = static_cast<float>(std::pow(10.0, -12.0 / 20.0));
  Playing playing(gainStereo(), values);
  playing.play(4'800, false);
  CHECK(playing.is(0, 4'800, level, 0));
  playing.play(4'800, true);
  CHECK(playing.is(4'800 + fade, 9'600, 1.0F, 0));
  playing.play(4'800, false);
  CHECK(playing.is(9'600 + fade, 14'400, level, 0));
  CHECK(clickDb(playing.audio, 1, playing.at) < clickLimitDb);
}

TEST_CASE("bypassing a device that delays leaves the delay as it is",
          "[dsp][runner]") {
  Playing playing(testDelay(), {0.25});
  CHECK(playing.runner.latencyFrames() == testDelayFrames);
  playing.play(4'800, false);
  CHECK(playing.is(testDelayFrames, 4'800, 0.25F, testDelayFrames));
  playing.play(4'800, true);
  CHECK(playing.is(4'800 + fade, 9'600, 1.0F, testDelayFrames));
  // Back again: the device starts empty, so its input goes on being heard
  // until the device gives something, and the fade starts then.
  playing.play(4'800, false);
  CHECK(playing.is(9'600, 9'600 + testDelayFrames, 1.0F, testDelayFrames));
  CHECK(playing.is(9'600 + testDelayFrames + fade, 14'400, 0.25F,
                   testDelayFrames));
  CHECK(clickDb(playing.audio, testDelayFrames + 1, playing.at) < clickLimitDb);
}

TEST_CASE("a device that is switched back and forth does not click",
          "[dsp][runner]") {
  Playing playing(testDelay(), {0.25});
  playing.play(4'800, false);
  bool bypassed = false;
  for (const std::size_t frames :
       {50U, 90U, 300U, 700U, 30U, 600U, 60U, 2'000U}) {
    bypassed = !bypassed;
    playing.play(frames, bypassed);
  }
  CHECK(clickDb(playing.audio, testDelayFrames + 1, playing.at) < clickLimitDb);
}

TEST_CASE("a device bypassed again before it gave anything was never heard",
          "[dsp][runner]") {
  Playing playing(testDelay(), {0.25});
  playing.play(1'000, true);
  playing.play(testDelayFrames / 2, false);
  playing.play(1'000, true);
  CHECK(playing.is(testDelayFrames, playing.at, 1.0F, testDelayFrames));
}

TEST_CASE("a device that starts bypassed is silent work, and takes the "
          "changes it was told of",
          "[dsp][runner]") {
  Playing playing(testDelay(), {1.0});
  playing.play(1'000, true);
  CHECK(playing.is(testDelayFrames, 1'000, 1.0F, testDelayFrames));
  CHECK(playing.runner.add(
      {.frame = 0, .body = ParameterChange{.parameter = 0, .value = 0.5}}));
  playing.play(1'000, true);
  CHECK(playing.is(1'000, 2'000, 1.0F, testDelayFrames));
  playing.play(4'000, false);
  CHECK(
      playing.is(2'000 + testDelayFrames + fade, 6'000, 0.5F, testDelayFrames));
}

TEST_CASE("a device starts from what is moved on its first frame, without a "
          "ramp",
          "[dsp][runner]") {
  const auto firstPlayed = [](std::size_t frame) {
    Playing playing(testDelay(), {1.0});
    CHECK(playing.runner.add(
        {.frame = frame,
         .body = ParameterChange{.parameter = 0, .value = 0.5}}));
    playing.play(1'000, false);
    return playing.is(testDelayFrames, 1'000, 0.5F, testDelayFrames);
  };
  CHECK(firstPlayed(0));
  CHECK(!firstPlayed(1));
}

TEST_CASE("events are taken in any order, up to the room there is",
          "[dsp][runner]") {
  const std::vector<double> values{1.0};
  DeviceRunner runner(testClicker(),
                      {.maxFrames = 4, .maxEvents = 4, .values = values});
  const auto change = [&runner](std::size_t frame, double value) {
    return runner.add({
        .frame = frame,
        .body = ParameterChange{.parameter = 0, .value = value},
    });
  };
  CHECK(change(6, 0.25));
  CHECK(change(2, 0.75));
  // Of two on one frame the later one stands.
  CHECK(change(6, 0.5));
  // Behind the end: on the last frame.
  CHECK(change(100, 0.0));
  CHECK(!change(3, 0.1));
  std::array<float, 10> left{};
  std::array<float, 10> right{};
  left.fill(1.0F);
  right.fill(1.0F);
  // An empty block keeps them.
  runner.process({});
  runner.process({.left = left, .right = right});
  CHECK(left == std::array{1.0F, 1.0F, 0.75F, 0.75F, 0.75F, 0.75F, 0.5F, 0.5F,
                           0.5F, 0.0F});
  CHECK(right == left);
  // There is room again; what names no parameter or value is not taken.
  CHECK(!change(0, std::numeric_limits<double>::quiet_NaN()));
  CHECK(!runner.add(
      {.frame = 0, .body = ParameterChange{.parameter = 1, .value = 0.5}}));
  CHECK(change(0, 1.0));
}

TEST_CASE("invalid output is silenced, and the device goes on",
          "[dsp][runner]") {
  Playing playing(testFaulty(), {0.0});
  playing.play(256, false);
  CHECK(playing.is(0, 256, 1.0F, 0));
  const auto fault = [&playing](double value) {
    return playing.runner.add(
        {.frame = 0, .body = ParameterChange{.parameter = 0, .value = value}});
  };
  CHECK(fault(1.0));
  playing.play(256, false);
  CHECK(playing.runner.faults() == 1);
  CHECK(std::ranges::all_of(std::span(playing.audio.left).subspan(256, 256),
                            [](float sample) { return sample == 0.0F; }));
  CHECK(fault(0.0));
  playing.play(256, false);
  CHECK(playing.runner.faults() == 1);
  CHECK(playing.is(512, 768, 1.0F, 0));

  // One bad sample among good ones is enough, and so is one on one side.
  CHECK(fault(1.0));
  CHECK(playing.runner.add(
      {.frame = 1, .body = ParameterChange{.parameter = 0, .value = 0.0}}));
  playing.play(256, false);
  CHECK(playing.runner.faults() == 2);
  CHECK(fault(0.7));
  std::array<float, 8> left{};
  std::array<float, 8> right{};
  right.fill(2.0F);
  playing.runner.process({.left = left, .right = right});
  CHECK(playing.runner.faults() == 3);
  CHECK(right == left);
}

TEST_CASE("the transport moves on inside a block that is cut",
          "[dsp][runner]") {
  DeviceRunner runner(testTransport(),
                      {.sampleRate = 48'000.0, .maxFrames = 240});
  std::array<float, 480> left{};
  std::array<float, 480> right{};
  const Transport transport{
      .playing = true,
      .beatsPerMinute = 100.0,
      .position = 8.0,
  };
  runner.process({.left = left, .right = right, .transport = transport});
  CHECK(left.front() == 8.0F);
  // 5 ms at 100 beats per minute.
  CHECK(std::abs(left.back() - (8.0F + (0.005F * 100.0F / 60.0F))) < 1e-6F);
  CHECK(right.back() == 100.0F);
  runner.process({.left = left, .right = right});
  CHECK(left.back() == 0.0F);
}

TEST_CASE("denormal numbers count as zero only while they are flushed",
          "[dsp][runner]") {
  // Read through a volatile, so that the compiler does not work it out.
  const volatile float small = std::numeric_limits<float>::min();
  {
    const FlushDenormals flush;
    CHECK(small * 0.5F == 0.0F);
  }
  CHECK(small * 0.5F > 0.0F);
}

TEST_CASE("content is made from state, or refused with a reason",
          "[dsp][runner]") {
  const auto made = [](const DeviceType &type, std::string_view state) {
    const std::vector<double> values = defaultValues(type);
    return type.makeContent({
        .state = state,
        .values = values,
        .sampleRate = 48'000.0,
        .previous = nullptr,
    });
  };
  CHECK(made(gainStereo(), "").value_or(nullptr) == nullptr);
  CHECK(!made(gainStereo(), "anything").has_value());
  CHECK(!made(testSynth(), "1 x").has_value());
  const auto table = made(testSynth(), "1 0 0.5");
  REQUIRE(table.has_value());
  CHECK(*table != nullptr);
  // Another table is another sound.
  Performance note = steady(testSynth(), 48'000.0, 0.1, 440.0);
  const Played sine = play(testSynth(), note);
  note.state = "1 0 0.5";
  CHECK(play(testSynth(), note).output != sine.output);
}

TEST_CASE("the wheels, pressure and controllers are remembered by channel, "
          "until they are reset",
          "[dsp][runner]") {
  const StartRecorder recorder;
  DeviceRunner runner(recorder, {.maxFrames = 64});
  std::array<float, 64> left{};
  std::array<float, 64> right{};
  const auto play = [&](bool bypassed) {
    runner.process({.left = left, .right = right, .bypassed = bypassed});
  };
  const auto tell = [&](const EventBody &body) {
    return runner.add({.frame = 5, .body = body});
  };
  const auto started = [&] {
    play(true);
    for (int block = 0; block < 20; ++block) {
      play(true);
    }
    play(false);
    return recorder.controllers();
  };
  using Controllers = std::vector<EventBody>;
  play(false);
  CHECK(recorder.controllers().empty());
  CHECK(tell(PitchBend{.value = 0.5F, .channel = 2}));
  CHECK(tell(NoteOn{.pitch = 60, .velocity = 1.0F}));
  CHECK(tell(ChannelPressure{.value = 0.25F}));
  CHECK(tell(ControllerChange{.controller = 7, .value = 0.75F}));
  CHECK(tell(ControllerChange{.controller = 1, .value = 1.0F}));
  CHECK(tell(PitchBend{.value = -0.5F, .channel = 2}));
  CHECK(started() == Controllers{
                         PitchBend{.value = -0.5F, .channel = 2},
                         ChannelPressure{.value = 0.25F},
                         ControllerChange{.controller = 7, .value = 0.75F},
                         ControllerChange{.controller = 1, .value = 1.0F},
                     });
  // Reset on channel 0: the volume stays, and so does the other channel.
  CHECK(tell(ControllerChange{.controller = 121}));
  CHECK(tell(ControllerChange{.controller = 1, .value = 0.5F, .channel = 2}));
  const Controllers left0 = started();
  CHECK(left0.size() == 3);
  for (const EventBody &body : Controllers{
           PitchBend{.value = -0.5F, .channel = 2},
           ControllerChange{.controller = 7, .value = 0.75F},
           ControllerChange{.controller = 1, .value = 0.5F, .channel = 2},
       }) {
    CHECK(std::ranges::contains(left0, body));
  }
  // What was forgotten can move again.
  CHECK(tell(ChannelPressure{.value = 1.0F}));
  CHECK(started().size() == 4);

  // There are 16 channels and 128 controllers.
  CHECK(!tell(PitchBend{.value = 0.0F, .channel = 16}));
  CHECK(!tell(ChannelPressure{.value = 0.0F, .channel = 16}));
  CHECK(!tell(ControllerChange{.controller = 1, .value = 0, .channel = 16}));
  CHECK(!tell(ControllerChange{.controller = 128}));
}

TEST_CASE("a note, pressure or controller outside MIDI's range is dropped",
          "[dsp][runner]") {
  const StartRecorder recorder;
  DeviceRunner runner(recorder, {.maxFrames = 64});
  const auto tell = [&](const EventBody &body) {
    return runner.add({.frame = 0, .body = body});
  };
  constexpr float none = std::numeric_limits<float>::quiet_NaN();
  CHECK(tell(NoteOn{.pitch = 127, .velocity = 1.0F, .channel = 15}));
  CHECK(tell(NoteOff{.pitch = 127, .velocity = 1.0F, .channel = 15}));
  CHECK(tell(KeyPressure{.pitch = 127, .value = 1.0F, .channel = 15}));
  CHECK(!tell(NoteOn{.pitch = 128, .velocity = 1.0F}));
  CHECK(!tell(NoteOn{.pitch = 60, .velocity = 1.0F, .channel = 16}));
  CHECK(!tell(NoteOn{.pitch = 60, .velocity = none}));
  CHECK(!tell(NoteOff{.pitch = 128}));
  CHECK(!tell(NoteOff{.pitch = 60, .channel = 16}));
  CHECK(!tell(NoteOff{.pitch = 60, .velocity = none}));
  CHECK(!tell(KeyPressure{.pitch = 128}));
  CHECK(!tell(KeyPressure{.pitch = 60, .channel = 16}));
  CHECK(!tell(KeyPressure{.pitch = 60, .value = none}));
  CHECK(!tell(ChannelPressure{.value = none}));
  CHECK(!tell(PitchBend{.value = none}));
  CHECK(!tell(ControllerChange{.controller = 1, .value = none}));
  // What names no channel always passes.
  CHECK(tell(AllNotesOff{}));
  CHECK(tell(AllSoundOff{}));
}

TEST_CASE("a device that faults goes on with its controllers where they were",
          "[dsp][runner]") {
  const StartRecorder recorder;
  DeviceRunner runner(recorder, {.maxFrames = 64});
  std::array<float, 64> left{};
  std::array<float, 64> right{};
  CHECK(runner.add({.frame = 0, .body = PitchBend{.value = 0.5F}}));
  // Not a number for this device.
  CHECK(runner.add({.frame = 0, .body = AllSoundOff{}}));
  runner.process({.left = left, .right = right});
  CHECK(runner.faults() == 1);
  CHECK(recorder.controllers() ==
        std::vector<EventBody>{PitchBend{.value = 0.5F}});
}

TEST_CASE("a note that sounds when its instrument is bypassed ends there",
          "[dsp][runner]") {
  Performance performance = steady(testSynth(), 48'000.0, 0.5, 440.0);
  performance.switches = {
      {.frame = 4'800, .bypassed = true},
      {.frame = 9'600, .bypassed = false},
  };
  // Its end finds nothing, and the next note plays.
  performance.events.push_back({.frame = 12'000, .body = NoteOff{.pitch = 69}});
  performance.events.push_back(
      {.frame = 14'400, .body = NoteOn{.pitch = 69, .velocity = 0.5F}});
  const Stereo played = play(testSynth(), performance).output;
  const auto loudest = [&](std::size_t from, std::size_t to) {
    return std::ranges::max(std::span(played.left).subspan(from, to - from));
  };
  CHECK(loudest(0, 4'800) > 0.1F);
  CHECK(loudest(4'800 + fade, 14'400) == 0.0F);
  CHECK(loudest(14'400, 24'000) > 0.1F);
}

TEST_CASE("a note's end and pressure mean the note of their channel, pitch "
          "and id",
          "[dsp][runner]") {
  const NoteOn started{.pitch = 60, .velocity = 1.0F, .channel = 3, .id = 7};
  CHECK(sameNote(NoteOff{.pitch = 60, .channel = 3}, started));
  CHECK(sameNote(NoteOff{.pitch = 60, .channel = 3, .id = 7}, started));
  CHECK(sameNote(KeyPressure{.pitch = 60, .channel = 3, .id = 7}, started));
  CHECK(!sameNote(NoteOff{.pitch = 60, .channel = 3, .id = 8}, started));
  CHECK(!sameNote(NoteOff{.pitch = 60, .channel = 2, .id = 7}, started));
  CHECK(!sameNote(NoteOff{.pitch = 61, .channel = 3, .id = 7}, started));

  // One of two notes of a pitch ends.
  Performance both = steady(testSynth(), 48'000.0, 0.2, 440.0);
  both.events = {
      {.frame = 0, .body = NoteOn{.pitch = 69, .velocity = 0.5F, .id = 1}},
      {.frame = 0, .body = NoteOn{.pitch = 69, .velocity = 0.25F, .id = 2}},
      {.frame = 4'800, .body = NoteOff{.pitch = 69, .id = 1}},
  };
  Performance second = both;
  second.events = {both.events.at(1)};
  const Stereo played = play(testSynth(), both).output;
  CHECK(difference(played, 0, play(testSynth(), second).output, 0) > 0.05);
  CHECK(difference(played, 5'100, play(testSynth(), second).output, 5'100) <
        1e-6);
}

TEST_CASE("a change of content is told frame by frame, and the next one "
          "waits for its end",
          "[dsp][runner]") {
  // 5 ms at 48 kHz are 240 frames.
  const ChangeRecorder recorder;
  const std::array<std::shared_ptr<const Content>, 3> contents{
      ChangeRecorder::contentOf(1.0F),
      ChangeRecorder::contentOf(2.0F),
      ChangeRecorder::contentOf(4.0F),
  };
  DeviceRunner runner(recorder, {.maxFrames = 100});
  const auto play = [&runner](const std::shared_ptr<const Content> &content,
                              std::size_t frames, bool bypassed = false) {
    std::vector<float> left(frames);
    std::vector<float> right(frames);
    runner.process({
        .left = left,
        .right = right,
        .content = content.get(),
        .bypassed = bypassed,
    });
    return left;
  };
  const auto all = [](const std::vector<float> &samples, float value) {
    return std::ranges::all_of(
        samples, [value](float sample) { return sample == value; });
  };
  // The first content is there at once.
  CHECK(all(play(contents.at(0), 300), 1.0F));
  CHECK(!runner.changingContent());
  const std::vector<float> start = play(contents.at(1), 150);
  CHECK(runner.changingContent());
  CHECK(std::abs(start.front() - (1.0F + (1.0F / 240.0F))) < 1e-6F);
  CHECK(std::abs(start.at(119) - 1.5F) < 1e-6F);
  // The third waits until the second has arrived, inside this block.
  const std::vector<float> next = play(contents.at(2), 400);
  CHECK(std::abs(next.at(89) - 2.0F) < 1e-6F);
  CHECK(std::abs(next.at(90) - (2.0F + (2.0F / 240.0F))) < 1e-6F);
  CHECK(std::abs(next.at(329) - 4.0F) < 1e-6F);
  CHECK(next.back() == 4.0F);
  CHECK(!runner.changingContent());

  // A bypass that has faded out ends it, and no one hears another.
  std::ignore = play(contents.at(0), 10);
  CHECK(runner.changingContent());
  std::ignore = play(contents.at(0), 1'000, true);
  CHECK(!runner.changingContent());
  std::ignore = play(contents.at(1), 10, true);
  CHECK(!runner.changingContent());
  CHECK(play(contents.at(1), 1'000).back() == 2.0F);
}
