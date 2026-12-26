// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/dsp/testing/test_devices.hpp"

#include "lina/dsp/levels.hpp"
#include "lina/dsp/linear_ramp.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <numbers>
#include <ranges>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace lina::dsp::testing {

namespace {

/// The content of a device that makes content only of type `Own`.
template <class Own>
const Own &own(const Content &content) [[clang::nonblocking]] {
  return dynamic_cast<const Own &>(content);
}

/// Calls `render(from, to)` for the stretches between events and
/// `handle(event)` at each.
template <class Render, class Handle>
void walk(const ProcessBlock &block, const Render &render,
          const Handle &handle) {
  std::size_t done = 0;
  for (const Event &event : block.events) {
    render(done, event.frame);
    done = event.frame;
    handle(event);
  }
  render(done, block.left.size());
}

// --- test-synth ---

class Table final : public Content {
public:
  static constexpr std::size_t size = 2'048;

  explicit Table(std::span<const double> harmonics) {
    for (std::size_t index = 0; index < size; ++index) {
      const double phase =
          2.0 * std::numbers::pi * static_cast<double>(index) / size;
      double sum = 0.0;
      double number = 1.0;
      for (const double level : harmonics) {
        sum += level * std::sin(phase * number);
        number += 1.0;
      }
      samples_.at(index) = static_cast<float>(sum);
    }
  }

  [[nodiscard]] float at(double phase) const [[clang::nonblocking]] {
    const double place = phase * size;
    const auto index = static_cast<std::size_t>(place);
    const auto part = static_cast<float>(place - static_cast<double>(index));
    const float first = samples_.at(index % size);
    const float second = samples_.at((index + 1) % size);
    return first + (part * (second - first));
  }

private:
  std::array<float, size> samples_{};
};

class SynthProcessor final : public Processor {
public:
  void prepare(double sampleRate,
               [[maybe_unused]] std::size_t maxFrames) override {
    sampleRate_ = sampleRate;
    level_.prepare(sampleRate);
    for (Voice &voice : voices_) {
      voice.envelope.prepare(sampleRate, 0.005);
    }
  }

  void reset(const Start &start) [[clang::nonblocking]] override {
    std::ranges::copy(start.values, values_.begin());
    bend_ = 1.0;
    loudness_ = 1.0;
    for (const Event &event : start.controllers) {
      control(event);
    }
    level_.jump(level());
    for (Voice &voice : voices_) {
      voice.envelope.jump(0.0);
      voice.phase = 0.0;
      voice.held = false;
    }
  }

  void process(const ProcessBlock &block) [[clang::nonblocking]] override;

private:
  struct Voice {
    NoteOn note;
    bool held{false};
    double phase{0.0};
    double step{0.0};
    LinearRamp envelope;
  };

  [[nodiscard]] double level() const [[clang::nonblocking]];
  void start(const NoteOn &note) [[clang::nonblocking]];
  void end(const Event &event) [[clang::nonblocking]];
  /// The pitch wheel bends by up to two semitones; the modulation wheel and
  /// pressure, of any channel, take the level down to a half.
  void control(const Event &event) [[clang::nonblocking]];

  double sampleRate_{48'000.0};
  std::array<double, testSynthParameters> values_{};
  std::array<Voice, 8> voices_{};
  LinearRamp level_;
  double bend_{1.0};
  double loudness_{1.0};
};

constexpr std::array<std::string_view, 2> shapes{"Plain", "Octave"};

const DeviceDescription &synthDescription() {
  static const auto ids = [] {
    std::array<std::string, testSynthParameters> made;
    for (std::size_t index = 0; index < made.size(); ++index) {
      made.at(index) = std::format("part-{:03}", index);
    }
    made.front() = "level";
    made.back() = "shape";
    return made;
  }();
  static const auto parameters = [] {
    std::array<ParameterInfo, testSynthParameters> made;
    for (const auto &[info, id] : std::views::zip(made, ids)) {
      info = {.id = id, .name = id, .defaultValue = 1.0};
    }
    made.front() = {
        .id = ids.front(),
        .name = "Level",
        .minimum = silenceDb,
        .maximum = 0.0,
        .defaultValue = -12.0,
        .unit = Unit::Decibels,
        .silentAtMinimum = true,
    };
    made.back() = {
        .id = ids.back(),
        .name = "Shape",
        .maximum = shapes.size() - 1.0,
        .steps = static_cast<int>(shapes.size()),
        .choices = shapes,
        .choiceRoom = 16,
        .shapesContent = true,
    };
    return made;
  }();
  static const DeviceDescription description{
      .id = "test-synth",
      .name = "Test synth",
      .kind = DeviceKind::Instrument,
      .parameters = parameters,
      .contentFollowsSampleRate = true,
  };
  return description;
}

double SynthProcessor::level() const [[clang::nonblocking]] {
  constexpr std::size_t parts = testSynthParameters - 2;
  double sum = 0.0;
  for (const double value : std::span(values_).subspan(1, parts)) {
    sum += value;
  }
  const double mean = sum / static_cast<double>(parts);
  // Real-time code may not reach the description through its first use, which
  // makes it; prepared by the time a processor exists.
  const ParameterInfo &info = synthDescription().parameters.front();
  return gainFromDb(info.toReal(values_.front())) * (0.5 + (0.5 * mean)) *
         loudness_;
}

void SynthProcessor::start(const NoteOn &note) [[clang::nonblocking]] {
  Voice &voice = *std::ranges::min_element(voices_, {}, [](const Voice &each) {
    return std::pair{each.held, each.envelope.value()};
  });
  constexpr double concertA = 69.0;
  voice.note = note;
  voice.held = true;
  voice.step = 440.0 * std::exp2((note.pitch - concertA) / 12.0) / sampleRate_;
  if (voice.envelope.value() == 0.0) {
    voice.phase = 0.0;
  }
  voice.envelope.aim(note.velocity);
}

void SynthProcessor::end(const Event &event) [[clang::nonblocking]] {
  const auto *note = std::get_if<NoteOff>(&event.body);
  // Its release is short enough for either.
  const bool all = std::holds_alternative<AllNotesOff>(event.body) ||
                   std::holds_alternative<AllSoundOff>(event.body);
  for (Voice &voice : voices_) {
    if (voice.held &&
        (all || (note != nullptr && sameNote(*note, voice.note)))) {
      voice.held = false;
      voice.envelope.aim(0.0);
    }
  }
}

void SynthProcessor::control(const Event &event) [[clang::nonblocking]] {
  if (const auto *wheel = std::get_if<PitchBend>(&event.body)) {
    bend_ = std::exp2(wheel->value * 2.0 / 12.0);
  } else if (const auto *pressed = std::get_if<ChannelPressure>(&event.body)) {
    loudness_ = 1.0 - (0.5 * pressed->value);
  } else if (const auto *moved = std::get_if<ControllerChange>(&event.body);
             moved != nullptr && moved->controller == 1) {
    loudness_ = 1.0 - (0.5 * moved->value);
  }
}

void SynthProcessor::process(const ProcessBlock &block) [[clang::nonblocking]] {
  const auto &table = own<Table>(*block.content);
  // Itself, while nothing changes.
  const auto &before = block.change.previous == nullptr
                           ? table
                           : own<Table>(*block.change.previous);
  walk(
      block,
      [&](std::size_t from, std::size_t to) {
        for (auto [frame, left, right] : std::views::zip(
                 std::views::iota(from), block.left.subspan(from, to - from),
                 block.right.subspan(from, to - from))) {
          const double share = block.change.newShare(frame);
          double sum = 0.0;
          for (Voice &voice : voices_) {
            if (voice.envelope.settled() && voice.envelope.value() == 0.0) {
              continue;
            }
            sum += voice.envelope.next() *
                   ((share * table.at(voice.phase)) +
                    ((1.0 - share) * before.at(voice.phase)));
            voice.phase += voice.step * bend_;
            voice.phase -= std::floor(voice.phase);
          }
          left = static_cast<float>(sum * level_.next());
          right = left;
        }
      },
      [&](const Event &event) {
        if (const auto *change = std::get_if<ParameterChange>(&event.body)) {
          values_.at(change->parameter) = change->value;
          level_.aim(level());
        } else if (const auto *note = std::get_if<NoteOn>(&event.body)) {
          start(*note);
        } else {
          end(event);
          control(event);
          level_.aim(level());
        }
      });
}

class SynthType final : public DeviceType {
public:
  [[nodiscard]] const DeviceDescription &description() const override {
    return synthDescription();
  }
  [[nodiscard]] std::unique_ptr<Processor> makeProcessor() const override {
    return std::make_unique<SynthProcessor>();
  }
  [[nodiscard]] double tailSeconds() const override { return 0.005; }
  [[nodiscard]] std::expected<std::shared_ptr<const Content>, std::string>
  makeContent(const ContentRequest &request) const override {
    std::vector<double> harmonics;
    std::istringstream text{std::string(request.state)};
    for (double level = 0.0; text >> level;) {
      harmonics.push_back(level);
    }
    if (!text.eof()) {
      return std::unexpected("the table is not a list of numbers");
    }
    if (harmonics.empty()) {
      harmonics.push_back(1.0);
    }
    if (synthDescription().parameters.back().toReal(request.values.back()) ==
        1.0) {
      // An octave up: every harmonic at twice its number.
      std::vector<double> octave;
      for (const double level : harmonics) {
        octave.insert(octave.end(), {0.0, level});
      }
      harmonics = std::move(octave);
    }
    // What a note at 100 Hz can have at the sample rate.
    constexpr double lowest = 100.0;
    harmonics.resize(
        std::min(harmonics.size(),
                 static_cast<std::size_t>(request.sampleRate / 2.0 / lowest)));
    return std::make_shared<Table>(harmonics);
  }
};

// --- The effects ---

constexpr std::array<ParameterInfo, 1> oneGain{
    ParameterInfo{.id = "gain", .name = "Gain", .defaultValue = 1.0},
};

/// A device of one description and one processor class.
template <class Sound> class SimpleType final : public DeviceType {
public:
  SimpleType(const DeviceDescription &description, std::size_t latency,
             double tail)
      : description_(description), latency_(latency), tail_(tail) {}

  [[nodiscard]] const DeviceDescription &description() const override {
    return description_;
  }
  [[nodiscard]] std::unique_ptr<Processor> makeProcessor() const override {
    return std::make_unique<Sound>();
  }
  [[nodiscard]] std::size_t
  latencyFrames([[maybe_unused]] double sampleRate) const override {
    return latency_;
  }
  [[nodiscard]] double tailSeconds() const override { return tail_; }

private:
  DeviceDescription description_;
  std::size_t latency_;
  double tail_;
};

class DelayProcessor final : public Processor {
public:
  void prepare(double sampleRate,
               [[maybe_unused]] std::size_t maxFrames) override {
    gain_.prepare(sampleRate);
  }
  void reset(const Start &start) [[clang::nonblocking]] override {
    gain_.jump(start.values.front());
    past_.fill({});
    at_ = 0;
  }
  void process(const ProcessBlock &block) [[clang::nonblocking]] override {
    walk(
        block,
        [&](std::size_t from, std::size_t to) {
          for (auto [left, right] :
               std::views::zip(block.left.subspan(from, to - from),
                               block.right.subspan(from, to - from))) {
            const auto gain = static_cast<float>(gain_.next());
            auto &[pastLeft, pastRight] = past_.at(at_);
            left = gain * std::exchange(pastLeft, left);
            right = gain * std::exchange(pastRight, right);
            at_ = (at_ + 1) % past_.size();
          }
        },
        [&](const Event &event) {
          if (const auto *change = std::get_if<ParameterChange>(&event.body)) {
            gain_.aim(change->value);
          }
        });
  }

private:
  std::array<std::pair<float, float>, testDelayFrames> past_{};
  std::size_t at_{0};
  LinearRamp gain_;
};

constexpr double decaySeconds = 0.01;

class DecayProcessor final : public Processor {
public:
  void prepare(double sampleRate,
               [[maybe_unused]] std::size_t maxFrames) override {
    keep_ = static_cast<float>(std::exp(-1.0 / (decaySeconds * sampleRate)));
  }
  void reset([[maybe_unused]] const Start &start)
      [[clang::nonblocking]] override {
    left_ = 0.0F;
    right_ = 0.0F;
  }
  void process(const ProcessBlock &block) [[clang::nonblocking]] override {
    for (auto [left, right] : std::views::zip(block.left, block.right)) {
      left_ = (keep_ * left_) + ((1.0F - keep_) * left);
      right_ = (keep_ * right_) + ((1.0F - keep_) * right);
      left = left_;
      right = right_;
    }
  }

private:
  float keep_{0.0F};
  float left_{0.0F};
  float right_{0.0F};
};

/// Its input times white noise, which is the same after every reset.
class NoiseProcessor final : public Processor {
public:
  void prepare([[maybe_unused]] double sampleRate,
               [[maybe_unused]] std::size_t maxFrames) override {}
  void reset([[maybe_unused]] const Start &start)
      [[clang::nonblocking]] override {
    random_ = 1;
  }
  void process(const ProcessBlock &block) [[clang::nonblocking]] override {
    for (auto [left, right] : std::views::zip(block.left, block.right)) {
      // A linear congruential generator, as good as noise needs.
      random_ = (random_ * 1'664'525U) + 1'013'904'223U;
      constexpr double middle = 2'147'483'648.0;
      const auto noise = static_cast<float>((random_ / middle) - 1.0);
      left *= noise;
      right *= noise;
    }
  }

private:
  std::uint32_t random_{1};
};

class TransportProcessor final : public Processor {
public:
  void prepare([[maybe_unused]] double sampleRate,
               [[maybe_unused]] std::size_t maxFrames) override {}
  void reset([[maybe_unused]] const Start &start)
      [[clang::nonblocking]] override {}
  void process(const ProcessBlock &block) [[clang::nonblocking]] override {
    const Transport &transport = block.transport;
    const auto written = [&](double value) {
      return transport.playing ? static_cast<float>(value) : 0.0F;
    };
    std::ranges::fill(block.left, written(transport.position));
    std::ranges::fill(block.right, written(transport.beatsPerMinute));
  }
};

/// What the two devices that break a rule share.
class BreakingProcessor : public Processor {
public:
  void prepare([[maybe_unused]] double sampleRate,
               [[maybe_unused]] std::size_t maxFrames) final {}
  void reset(const Start &start) [[clang::nonblocking]] final {
    value_ = start.values.front();
  }
  void process(const ProcessBlock &block) [[clang::nonblocking]] final {
    walk(
        block,
        [&](std::size_t from, std::size_t to) {
          const float gain = gainAt(value_);
          for (auto [left, right] :
               std::views::zip(block.left.subspan(from, to - from),
                               block.right.subspan(from, to - from))) {
            left *= gain;
            right *= gain;
          }
        },
        [&](const Event &event) {
          if (const auto *change = std::get_if<ParameterChange>(&event.body)) {
            value_ = change->value;
          }
        });
  }

private:
  [[nodiscard]] virtual float gainAt(double value) const
      [[clang::nonblocking]] = 0;

  double value_{0.0};
};

class ClickerProcessor final : public BreakingProcessor {
  [[nodiscard]] float gainAt(double value) const
      [[clang::nonblocking]] override {
    return static_cast<float>(value);
  }
};

class FaultyProcessor final : public BreakingProcessor {
  [[nodiscard]] float gainAt(double value) const
      [[clang::nonblocking]] override {
    using Limits = std::numeric_limits<float>;
    if (value < 0.5) {
      return 1.0F;
    }
    return value < 0.9 ? Limits::max() : Limits::quiet_NaN();
  }
};

} // namespace

const DeviceType &testSynth() {
  static const SynthType type;
  return type;
}

const DeviceType &testDelay() {
  static const SimpleType<DelayProcessor> type(
      {.id = "test-delay", .name = "Test delay", .parameters = oneGain},
      testDelayFrames, 0.0);
  return type;
}

const DeviceType &testDecay() {
  // To -100 dB: a fall by e takes `decaySeconds`.
  static const SimpleType<DecayProcessor> type(
      {.id = "test-decay", .name = "Test decay", .parameters = {}}, 0,
      decaySeconds * 5.0 * std::numbers::ln10);
  return type;
}

const DeviceType &testTransport() {
  static const SimpleType<TransportProcessor> type(
      {.id = "test-transport", .name = "Test transport", .parameters = {}}, 0,
      0.0);
  return type;
}

const DeviceType &testLateTransport() {
  static const SimpleType<TransportProcessor> type(
      {
          .id = "test-late-transport",
          .name = "Test late transport",
          .parameters = {},
      },
      testDelayFrames, 0.0);
  return type;
}

const DeviceType &testNoise() {
  static const SimpleType<NoiseProcessor> type(
      {.id = "test-noise", .name = "Test noise", .parameters = {}}, 0, 0.0);
  return type;
}

std::span<const DeviceType *const> testDevices() {
  static const std::array<const DeviceType *, 4> devices{
      &testSynth(),
      &testDelay(),
      &testDecay(),
      &testNoise(),
  };
  return devices;
}

const DeviceType &testClicker() {
  static const SimpleType<ClickerProcessor> type(
      {.id = "test-clicker", .name = "Test clicker", .parameters = oneGain}, 0,
      0.0);
  return type;
}

const DeviceType &testFaulty() {
  static constexpr std::array<ParameterInfo, 1> fault{
      ParameterInfo{.id = "fault", .name = "Fault"},
  };
  static const SimpleType<FaultyProcessor> type(
      {.id = "test-faulty", .name = "Test faulty", .parameters = fault}, 0,
      0.0);
  return type;
}

} // namespace lina::dsp::testing
