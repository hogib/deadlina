// SPDX-License-Identifier: GPL-3.0-or-later
#include "device_rules.hpp"

#include "allocation_count.hpp"
#include "lina/dsp/device_runner.hpp"
#include "lina/dsp/testing/device_testing.hpp"
#include "lina/dsp/testing/test_devices.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <ranges>
#include <set>
#include <span>
#include <utility>

namespace lina::dsp::testing {

namespace {

constexpr double rate = 48'000.0;

/// A performance with a change of parameters every few frames, among them
/// several on one frame.
Performance automated(const DeviceType &type, std::size_t frames,
                      unsigned seed) {
  Performance performance = busy(type, frames, seed);
  const std::size_t count = type.description().parameters.size();
  if (count == 0) {
    return performance;
  }
  const std::vector<double> values = randomValues(type, seed);
  std::size_t change = 0;
  for (std::size_t frame = 0; frame < frames;
       frame += change % 3 == 0 ? 0 : 61) {
    const std::size_t parameter = change % count;
    performance.events.push_back({
        .frame = frame,
        .body =
            ParameterChange{
                .parameter = parameter,
                .value = std::fmod(values.at(parameter) +
                                       (0.37 * static_cast<double>(change)),
                                   1.0),
            },
    });
    ++change;
  }
  std::ranges::stable_sort(performance.events, {}, &Event::frame);
  return performance;
}

/// What is wrong with the samples themselves.
std::string faultsOf(const Played &played) {
  if (played.faults > 0) {
    return std::format("{} stretches of invalid output", played.faults);
  }
  return wellFormed(played.output) ? "" : "denormal output";
}

/// A change at `first`, back at `second` and on again soon after, and how
/// long the whole is played.
constexpr std::size_t first = 4'800;
constexpr std::size_t second = 6'400;
constexpr std::size_t third = 6'500;
constexpr std::size_t measuredFrom = 3'600;
constexpr double clickSeconds = 0.2;

/// What clicks in `changed`, which goes from `without` to `after`.
std::string clickIn(const Stereo &changed, const Stereo &without,
                    const Stereo &after) {
  const double click =
      addedClickDb(changed, without, after, measuredFrom, changed.left.size());
  return click <= addedClickLimitDb
             ? ""
             : std::format("a click of {:.1f} dB", click);
}

std::string clickOnParameter(const DeviceType &type, const std::string &state,
                             std::size_t parameter) {
  Performance low = steady(type, rate, clickSeconds, 110.0);
  low.state = state;
  low.values = defaultValues(type);
  low.values.at(parameter) = 0.0;
  Performance high = low;
  high.values.at(parameter) = 1.0;
  const Stereo atLow = play(type, low).output;
  const Stereo atHigh = play(type, high).output;
  const auto clickFrom = [&](Performance changed, double from,
                             const Stereo &without, const Stereo &after) {
    for (const auto &[frame, value] : {
             std::pair{first, 1.0 - from},
             std::pair{second, from},
             std::pair{third, 1.0 - from},
         }) {
      changed.events.push_back({
          .frame = frame,
          .body = ParameterChange{.parameter = parameter, .value = value},
      });
    }
    return clickIn(play(type, changed).output, without, after);
  };
  const std::string up = clickFrom(low, 0.0, atLow, atHigh);
  return up.empty() ? clickFrom(high, 1.0, atHigh, atLow) : up;
}

/// What content is made from.
struct Source {
  std::string state;
  std::vector<double> values;
};

/// The default content, and one of every other kind.
std::vector<Source> exampleSources(const DeviceType &type) {
  const std::vector<double> values = defaultValues(type);
  std::vector<Source> sources;
  for (const std::string &state : exampleStates(type)) {
    sources.push_back({.state = state, .values = values});
  }
  for (const auto &[index, parameter] :
       std::views::enumerate(type.description().parameters)) {
    if (parameter.shapesContent) {
      Source &source =
          sources.emplace_back(Source{.state = {}, .values = values});
      double &value = source.values.at(static_cast<std::size_t>(index));
      value = value == parameter.highest() ? 0.0 : parameter.highest();
    }
  }
  return sources;
}

/// Where the level at `sampleRate` is, for one sound.
MeasuredLevel levelAt(const DeviceType &type, double sampleRate,
                      double frequency, unsigned seed) {
  Performance performance = steady(type, sampleRate, 0.5, frequency);
  performance.values = randomValues(type, seed);
  // Once whatever starts with the sound has passed.
  return measuredLevel(play(type, performance).output, sampleRate,
                       static_cast<std::size_t>(sampleRate * 0.25));
}

/// The largest sample a sound that has ended may have.
constexpr float ended = 1e-4F;

} // namespace

std::vector<std::string> exampleStates(const DeviceType &type) {
  if (&type == &testSynth()) {
    // A sine, a third harmonic, and as bright a wave as there can be.
    std::string saw;
    for (int harmonic = 1; harmonic <= 200; ++harmonic) {
      saw += std::format("{} ", 0.5 / harmonic);
    }
    return {"", "0 0 1", saw};
  }
  if (type.description().id == "broken-content") {
    return {"", "0.25"};
  }
  return {""};
}

std::string breaksSilence(const DeviceType &type) {
  for (unsigned seed = firstSeed; seed < firstSeed + 5; ++seed) {
    const Performance silence{
        .input =
            {
                .left = std::vector<float>(4'800),
                .right = std::vector<float>(4'800),
            },
        .values = randomValues(type, seed),
    };
    const float loudest = peak(play(type, silence).output);
    if (loudest != 0.0F) {
      return std::format("seed {}: {} out of nothing", seed, loudest);
    }
  }
  return {};
}

std::string breaksOnInput(const DeviceType &type) {
  using Limits = std::numeric_limits<float>;
  const std::array inputs{
      Limits::max(),
      Limits::lowest(),
      Limits::infinity(),
      -Limits::infinity(),
      Limits::quiet_NaN(),
      Limits::denorm_min(),
      -Limits::denorm_min(),
      Limits::min(),
      1.0F,
      -1.0F,
      0.0F,
      -0.0F,
  };
  for (unsigned seed = firstSeed; seed < firstSeed + 5; ++seed) {
    // Runs of each, then all of them in turn, then a quiet end.
    Performance performance = busy(type, 48'000, seed);
    performance.values = randomValues(type, seed);
    std::size_t frame = 0;
    for (auto [left, right] :
         std::views::zip(performance.input.left, performance.input.right)) {
      const std::size_t run = frame < 12'000 ? frame / 1'000 : frame;
      left = frame < 24'000 ? inputs.at(run % inputs.size()) : 0.0F;
      right = frame < 24'000 ? inputs.at((run + 5) % inputs.size()) : 0.0F;
      ++frame;
    }
    if (const auto wrong = faultsOf(play(type, performance)); !wrong.empty()) {
      return std::format("seed {}: {}", seed, wrong);
    }
  }
  return {};
}

std::string breaksOnSettings(const DeviceType &type) {
  const auto check = [&type](std::vector<double> values, unsigned seed) {
    Performance performance = busy(type, 4'800, seed);
    performance.values = std::move(values);
    return faultsOf(play(type, performance));
  };
  const auto parameters = type.description().parameters;
  for (const double end : {0.0, 1.0}) {
    if (const auto wrong =
            check(std::vector<double>(parameters.size(), end), firstSeed);
        !wrong.empty()) {
      return std::format("everything at {}: {}", end, wrong);
    }
    for (const auto &[index, parameter] : std::views::enumerate(parameters)) {
      std::vector<double> values = defaultValues(type);
      values.at(static_cast<std::size_t>(index)) = end;
      if (const auto wrong = check(values, firstSeed); !wrong.empty()) {
        return std::format("{} at {}: {}", parameter.id, end, wrong);
      }
    }
  }
  for (unsigned seed = firstSeed; seed < firstSeed + 50; ++seed) {
    if (const auto wrong = check(randomValues(type, seed), seed);
        !wrong.empty()) {
      return std::format("seed {}: {}", seed, wrong);
    }
  }
  return {};
}

std::string dependsOnBlocks(const DeviceType &type) {
  const Performance performance = automated(type, 9'600, firstSeed);
  const Played whole = play(type, performance);
  if (peak(whole.output) == 0.0F) {
    return "it makes no sound at all";
  }
  using Blocks = std::vector<std::size_t>;
  for (const Blocks &blocks : {
           Blocks{1},
           Blocks{32},
           Blocks{333},
           // Longer than the 512 frames prepared for: cut.
           Blocks{4'096},
           Blocks{7, 512, 1, 64, 250},
       }) {
    const double apart =
        difference(play(type, performance, blocks).output, 0, whole.output, 0);
    if (apart > 1e-5) {
      return std::format("blocks of {} differ by {}", blocks.front(), apart);
    }
  }
  return {};
}

std::string dependsOnThePast(const DeviceType &type) {
  const Performance performance = automated(type, 9'600, firstSeed);
  if (play(type, performance).output != play(type, performance).output) {
    return "a second device sounds different";
  }
  // The same processor once more after a reset.
  const std::vector<double> values = randomValues(type, firstSeed);
  const auto content = type.makeContent({
                                            .state = {},
                                            .values = values,
                                            .sampleRate = rate,
                                            .previous = nullptr,
                                        })
                           .value();
  const auto processor = type.makeProcessor();
  processor->prepare(rate, 9'600);
  const auto run = [&] {
    processor->reset({
        .values = values,
        .content = content.get(),
        .controllers = {},
    });
    Stereo audio = performance.input;
    processor->process({
        .left = audio.left,
        .right = audio.right,
        .events = performance.events,
        .transport = {.playing = true},
        .content = content.get(),
        .change = {},
    });
    return audio;
  };
  const Stereo once = run();
  return run() == once ? "" : "it sounds different after a reset";
}

std::string dependsOnSampleRate(const DeviceType &type) {
  for (unsigned seed = firstSeed; seed < firstSeed + 10; ++seed) {
    for (const double frequency : {110.0, 1'760.0}) {
      const MeasuredLevel reference = levelAt(type, rate, frequency, seed);
      for (const double sampleRate :
           {44'100.0, 88'200.0, 96'000.0, 192'000.0}) {
        const MeasuredLevel level = levelAt(type, sampleRate, frequency, seed);
        const double allowed =
            rateToleranceDb +
            (chance * std::hypot(level.error, reference.error));
        // Below what can be heard, levels need not agree.
        if (std::abs(level.db - reference.db) > allowed &&
            std::max(level.db, reference.db) > -120.0) {
          return std::format("seed {}, {} Hz: {:.2f} dB at {} and {:.2f} dB at "
                             "{}, {:.2f} dB allowed",
                             seed, frequency, level.db, sampleRate,
                             reference.db, rate, allowed);
        }
      }
    }
  }
  return {};
}

std::string clicksOnParameters(const DeviceType &type) {
  // The plainest sound, and the last, which is the brightest.
  const std::vector<std::string> states = exampleStates(type);
  for (const std::string &state : std::set{states.front(), states.back()}) {
    for (const auto &[index, parameter] :
         std::views::enumerate(type.description().parameters)) {
      if (const auto click =
              clickOnParameter(type, state, static_cast<std::size_t>(index));
          !click.empty()) {
        return std::format("{}: {}", parameter.id, click);
      }
    }
  }
  return {};
}

std::string clicksOnContent(const DeviceType &type) {
  const std::vector<Source> sources = exampleSources(type);
  const auto performance = [&type](const Source &source) {
    Performance made = steady(type, rate, clickSeconds, 110.0);
    made.state = source.state;
    made.values = source.values;
    return made;
  };
  for (const auto &[from, one] : std::views::enumerate(sources)) {
    for (const auto &[to, other] : std::views::enumerate(sources)) {
      if (from == to) {
        continue;
      }
      Performance changed = performance(one);
      for (const auto &[frame, source] : {
               std::pair{first, &other},
               std::pair{second, &one},
               std::pair{third, &other},
           }) {
        changed.swaps.push_back({
            .frame = frame,
            .state = source->state,
            .values = source->values,
        });
      }
      // The values reach the processor as well, as changes.
      for (const auto &[index, value] : std::views::enumerate(other.values)) {
        const auto place = static_cast<std::size_t>(index);
        if (value != one.values.at(place)) {
          changed.events.push_back({
              .frame = first,
              .body = ParameterChange{.parameter = place, .value = value},
          });
        }
      }
      if (const auto click = clickIn(play(type, changed).output,
                                     play(type, performance(one)).output,
                                     play(type, performance(other)).output);
          !click.empty()) {
        return std::format("from content {} to {}: {}", from, to, click);
      }
    }
  }
  return {};
}

std::string clicksOnBypass(const DeviceType &type) {
  for (const std::string &state : exampleStates(type)) {
    Performance active = steady(type, rate, clickSeconds, 110.0);
    active.state = state;
    Performance bypassed = active;
    bypassed.switches = {{.frame = 0, .bypassed = true}};
    Performance there = active;
    there.switches = {{.frame = first, .bypassed = true}};
    Performance back = bypassed;
    back.switches.push_back({.frame = first, .bypassed = false});
    const Stereo heard = play(type, active).output;
    const Stereo dry = play(type, bypassed).output;
    const Stereo leaving = play(type, there).output;
    if (const auto click = clickIn(leaving, heard, dry); !click.empty()) {
      return "on the way there " + click;
    }
    if (const auto click = clickIn(play(type, back).output, dry, heard);
        !click.empty()) {
      return "on the way back " + click;
    }
    // Faded out, it passes on what went in, as late as it says it is.
    constexpr std::size_t faded = first + 1'000;
    const std::size_t latency = type.latencyFrames(rate);
    if (difference(leaving, faded, there.input, faded - latency) != 0.0) {
      return "bypassed, it does not pass its input on with its delay";
    }
  }
  return {};
}

std::string soundsPastItsTail(const DeviceType &type) {
  constexpr std::size_t end = 24'000;
  const std::size_t silent =
      end + type.latencyFrames(rate) +
      static_cast<std::size_t>(std::ceil(type.tailSeconds() * rate));
  Performance performance = busy(type, silent + 4'800, firstSeed);
  std::ranges::fill(std::span(performance.input.left).subspan(end), 0.0F);
  std::ranges::fill(std::span(performance.input.right).subspan(end), 0.0F);
  std::erase_if(performance.events,
                [](const Event &event) { return event.frame >= end; });
  performance.events.push_back({.frame = end, .body = AllNotesOff{}});
  const float left = peak(play(type, performance).output, silent);
  return left < ended ? "" : std::format("{} once the tail has passed", left);
}

std::string soundsPastPanic(const DeviceType &type) {
  if (type.description().kind != DeviceKind::Instrument) {
    return {};
  }
  constexpr std::size_t panic = 12'000;
  const std::size_t silent =
      panic + type.latencyFrames(rate) +
      static_cast<std::size_t>(std::ceil(soundOffSeconds * rate));
  for (unsigned seed = firstSeed; seed < firstSeed + 5; ++seed) {
    Performance performance = steady(type, rate, 0.5, 110.0);
    performance.values = randomValues(type, seed);
    performance.events.push_back({.frame = panic, .body = AllSoundOff{}});
    const float left = peak(play(type, performance).output, silent);
    if (left >= ended) {
      return std::format("seed {}: {} after the panic", seed, left);
    }
  }
  return {};
}

std::string forgetsControllers(const DeviceType &type) {
  if (type.description().kind != DeviceKind::Instrument) {
    return {};
  }
  constexpr std::size_t back = 4'800;
  constexpr std::size_t note = 2'400;
  constexpr std::size_t length = 9'600;
  constexpr std::uint8_t modulation = 1;
  constexpr std::uint8_t sustain = 64;
  const std::array<EventBody, 4> moves{
      PitchBend{.value = 0.5F},
      ChannelPressure{.value = 1.0F},
      ControllerChange{.controller = modulation, .value = 1.0F},
      ControllerChange{.controller = sustain, .value = 1.0F},
  };
  for (const auto &[index, move] : std::views::enumerate(moves)) {
    const auto played = [&](std::size_t start) {
      return Performance{
          .input =
              {
                  .left = std::vector<float>(start + length),
                  .right = std::vector<float>(start + length),
              },
          .events =
              {
                  {.frame = start / 2, .body = move},
                  {
                      .frame = start + note,
                      .body = NoteOn{.pitch = 57, .velocity = 0.5F},
                  },
                  {
                      .frame = start + note + 4'800,
                      .body = NoteOff{.pitch = 57, .velocity = 0.0F},
                  },
              },
          .playing = false,
      };
    };
    // A device that hears of the move, and one that is bypassed while it is
    // made and starts when the first one does.
    const Stereo heard = play(type, played(0)).output;
    Performance bypassed = played(back);
    bypassed.switches = {
        {.frame = 0, .bypassed = true},
        {.frame = back, .bypassed = false},
    };
    const double apart =
        difference(play(type, bypassed).output, back + note, heard, note);
    if (apart > ended) {
      return std::format("move {}: {} apart", index, apart);
    }
  }
  return {};
}

std::string allocates(const DeviceType &type) {
  if (!countsAllocations()) {
    return {};
  }
  const Performance performance = automated(type, 9'600, firstSeed);
  const std::vector<double> values = defaultValues(type);
  std::vector<std::shared_ptr<const Content>> contents;
  for (const Source &source : exampleSources(type)) {
    contents.push_back(type.makeContent({
                                            .state = source.state,
                                            .values = source.values,
                                            .sampleRate = rate,
                                            .previous = nullptr,
                                        })
                           .value());
  }
  DeviceRunner runner(type,
                      {.sampleRate = rate, .maxFrames = 512, .values = values});
  Stereo audio = performance.input;
  const std::uint64_t before = allocationCount();
  // Bypassed for a while in the middle, so that it fades and is reset, and
  // with other content every time.
  for (std::size_t block = 0; block < 4; ++block) {
    for (const Event &event : performance.events) {
      runner.add(event);
    }
    runner.add({.frame = 0, .body = PitchBend{.value = 0.5F}});
    runner.process({
        .left = audio.left,
        .right = audio.right,
        .content = contents.at(block % contents.size()).get(),
        .bypassed = block == 1,
    });
  }
  const std::uint64_t made = allocationCount() - before;
  return made == 0 ? "" : std::format("{} allocations", made);
}

} // namespace lina::dsp::testing
