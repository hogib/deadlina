// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every device of dsp::builtInDevices() and the test devices against the
// rules (device_rules.hpp), so a new device is under all of them once it
// joins the list, and every rule against a device that breaks it. What a
// device does is tested in a file of its own.
#include <catch2/catch_test_macros.hpp>

#include "allocation_count.hpp"
#include "broken_devices.hpp"
#include "device_rules.hpp"
#include "lina/dsp/devices.hpp"
#include "lina/dsp/testing/device_testing.hpp"
#include "lina/dsp/testing/test_devices.hpp"

#include <array>
#include <cstddef>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <new>
#include <ranges>
#include <set>
#include <string>
#include <string_view>

using namespace lina::dsp;
using namespace lina::dsp::testing;

namespace {

/// Calls `check` for every device, named in what a failure prints.
template <class Check> void forEachDevice(const Check &check) {
  for (const auto &devices : {builtInDevices(), testDevices()}) {
    for (const DeviceType *type : devices) {
      INFO("device " << type->description().id);
      check(*type);
    }
  }
}

using Rule = std::string (*)(const DeviceType &type);

/// Every device keeps the rule, and those that break it are found out.
void checkRule(Rule rule, std::initializer_list<Breaks> breaking) {
  forEachDevice([rule](const DeviceType &type) { CHECK(rule(type).empty()); });
  for (const Breaks each : breaking) {
    INFO("the device that breaks rule " << static_cast<int>(each));
    CHECK(!rule(broken(each)).empty());
  }
}

/// " in 2 of 16 steps (Off, On)".
std::string stepsOf(const ParameterInfo &parameter) {
  if (parameter.steps == 0) {
    return {};
  }
  std::string text = std::format(" in {}", parameter.steps);
  if (parameter.choiceRoom > 0) {
    text += std::format(" of {}", parameter.choiceRoom);
  }
  text += " steps";
  std::string_view before = " (";
  for (const std::string_view choice : parameter.choices) {
    text += std::format("{}{}", before, choice);
    before = ", ";
  }
  return text + (parameter.choices.empty() ? "" : ")");
}

/// A device's identity as the checked-in list has it.
std::string identityOf(const DeviceType &type) {
  const DeviceDescription &description = type.description();
  std::string text = std::format(
      "{} {} version {}\n", description.id,
      description.kind == DeviceKind::Instrument ? "instrument" : "effect",
      description.version);
  for (const ParameterInfo &parameter : description.parameters) {
    text +=
        std::format("  {}: {} from {} to {}{}{}, default {}{}\n", parameter.id,
                    parameter.scale == Scale::Linear ? "linear" : "logarithmic",
                    parameter.minimum, parameter.maximum, stepsOf(parameter),
                    parameter.silentAtMinimum ? ", silent at the minimum" : "",
                    parameter.defaultValue,
                    parameter.automatable ? "" : ", not automatable");
  }
  return text;
}

} // namespace

TEST_CASE("the identities of the built-in devices are the checked-in ones",
          "[dsp][rules]") {
  // Projects refer to devices and parameters by these, and store values that
  // mean something only with these ranges. A line of a released device never
  // changes, but for new choices at the end of a list with room and the number
  // of its steps; a new device or parameter adds lines. When this fails after
  // such an addition, copy what it prints into the file.
  std::ifstream file(LINA_DEVICE_IDENTITIES);
  const std::string listed{std::istreambuf_iterator<char>(file), {}};
  std::string now;
  for (const DeviceType *type : builtInDevices()) {
    now += identityOf(*type);
  }
  CHECK(now == listed);
}

TEST_CASE("every device describes itself in full", "[dsp][rules]") {
  std::set<std::string_view> devices;
  forEachDevice([&](const DeviceType &type) {
    const DeviceDescription &description = type.description();
    CHECK(devices.insert(description.id).second);
    CHECK(!description.name.empty());
    CHECK(description.version >= 1);
    std::set<std::string_view> ids;
    for (const ParameterInfo &parameter : description.parameters) {
      INFO("parameter " << parameter.id);
      CHECK(!parameter.id.empty());
      CHECK(ids.insert(parameter.id).second);
      CHECK(!parameter.name.empty());
      CHECK(parameter.minimum < parameter.maximum);
      CHECK((parameter.scale == Scale::Linear || parameter.minimum > 0.0));
      CHECK((parameter.steps == 0 || parameter.steps >= 2));
      CHECK((parameter.choices.empty() ||
             std::ssize(parameter.choices) == parameter.steps));
      // Room is for choices, which are numbered from 0.
      CHECK((parameter.choiceRoom == 0 ||
             (parameter.choiceRoom >= parameter.steps &&
              !parameter.choices.empty() && parameter.minimum == 0.0 &&
              parameter.maximum == parameter.steps - 1.0)));
      // The ends and the default are exact.
      CHECK(parameter.toReal(0.0) == parameter.minimum);
      CHECK(parameter.toReal(1.0) == parameter.maximum);
      CHECK(parameter.toReal(parameter.toNormalised(parameter.defaultValue)) ==
            parameter.defaultValue);
      // What is written can be typed.
      for (int step = 0; step <= 20; ++step) {
        const std::string text =
            valueText(parameter, parameter.toReal(step / 20.0));
        INFO(text);
        CHECK(!text.empty());
        const auto typed = valueFromText(parameter, text);
        CHECK(typed.has_value());
        CHECK(valueText(parameter, typed.value_or(parameter.minimum)) == text);
      }
    }
  });
}

TEST_CASE("nothing in, nothing out", "[dsp][rules]") {
  checkRule(breaksSilence, {Breaks::Silence});
}

TEST_CASE("no input makes invalid or denormal output", "[dsp][rules]") {
  checkRule(breaksOnInput, {Breaks::Input, Breaks::Denormals});
}

TEST_CASE("no setting makes invalid or denormal output", "[dsp][rules]") {
  checkRule(breaksOnSettings, {Breaks::Settings, Breaks::Denormals});
}

TEST_CASE("the output does not depend on the block size", "[dsp][rules]") {
  checkRule(dependsOnBlocks, {Breaks::Blocks});
}

TEST_CASE("a device sounds the same every time", "[dsp][rules]") {
  checkRule(dependsOnThePast, {Breaks::Reset});
}

TEST_CASE("a device sounds the same at every sample rate", "[dsp][rules]") {
  checkRule(dependsOnSampleRate, {Breaks::SampleRate});
}

TEST_CASE("no parameter clicks when it jumps", "[dsp][rules]") {
  checkRule(clicksOnParameters, {Breaks::Parameters, Breaks::BrightParameters});
}

TEST_CASE("new content does not click while the device sounds",
          "[dsp][rules]") {
  checkRule(clicksOnContent, {Breaks::Content});
}

TEST_CASE("bypassing a device does not click and leaves its delay in place",
          "[dsp][rules]") {
  // The runner sees to it, so no device can break it.
  checkRule(clicksOnBypass, {});
}

TEST_CASE("a device is silent once its tail has passed", "[dsp][rules]") {
  checkRule(soundsPastItsTail, {Breaks::Tail});
}

TEST_CASE("an instrument falls silent on a panic", "[dsp][rules]") {
  checkRule(soundsPastPanic, {Breaks::Panic});
}

TEST_CASE("an instrument that comes back from a bypass knows how the "
          "controllers stand",
          "[dsp][rules]") {
  checkRule(forgetsControllers, {Breaks::Controllers});
}

TEST_CASE("a device allocates nothing while it plays", "[dsp][rules]") {
  if (countsAllocations()) {
    checkRule(allocates, {Breaks::Allocation});
  }
}

TEST_CASE("the count of allocations sees every form of new and delete",
          "[dsp][rules]") {
  struct alignas(64) Wide {
    std::array<float, 16> samples{};
  };
  const auto counted = [](const auto &use) {
    const std::uint64_t before = allocationCount();
    use();
    return allocationCount() - before;
  };
  // Through a volatile, or the compiler leaves out a pair it sees through.
  const auto seen = [](void *memory) {
    void *volatile kept = memory;
    return kept;
  };
  constexpr std::align_val_t alignment{64};
  const std::uint64_t each = countsAllocations() ? 2 : 0;
  CHECK(counted([&] { ::operator delete(seen(::operator new(8))); }) == each);
  CHECK(counted([&] {
          ::operator delete(seen(::operator new(64, alignment)), alignment);
        }) == each);
  CHECK(counted([&] {
          ::operator delete(seen(::operator new(64, alignment)), 64, alignment);
        }) == each);
  // By way of a container, as a device would.
  CHECK(counted([&] {
          std::vector<Wide> wide(3);
          CHECK(seen(wide.data()) != nullptr);
        }) >= each);
}

TEST_CASE("the measure of clicks finds jumps, and no others", "[dsp][rules]") {
  Performance steadily = steady(testClicker(), 48'000.0, 0.3, 110.0);
  steadily.values = {1.0};
  Performance after = steadily;
  after.values = {0.5};
  Performance jumping = steadily;
  // 6 dB down in one step, which is a small one.
  jumping.events.push_back(
      {.frame = 6'000, .body = ParameterChange{.parameter = 0, .value = 0.5}});
  const auto audio = [](const Performance &performance) {
    return play(testClicker(), performance).output;
  };
  CHECK(clickDb(audio(steadily), 4'800, 14'400) < clickLimitDb);
  CHECK(clickDb(audio(jumping), 4'800, 14'400) > clickLimitDb + 20.0);
  CHECK(addedClickDb(audio(jumping), audio(steadily), audio(after), 4'800,
                     14'400) > addedClickLimitDb + 10.0);
  // The brightest of tones, left alone.
  Performance bright = steady(testSynth(), 48'000.0, 0.3, 110.0);
  bright.state = exampleStates(testSynth()).back();
  const Stereo tone = play(testSynth(), bright).output;
  CHECK(clickDb(tone, 4'800, 14'400) > clickLimitDb + 20.0);
  CHECK(addedClickDb(tone, tone, tone, 4'800, 14'400) < -200.0);
  // Ending on another pitch, so that no frame is like another.
  Performance bent = bright;
  bent.events.push_back({.frame = 6'000, .body = PitchBend{.value = 0.5F}});
  Performance higher = bright;
  higher.events.insert(higher.events.begin(),
                       {.frame = 0, .body = PitchBend{.value = 0.5F}});
  CHECK(addedClickDb(play(testSynth(), bent).output, tone,
                     play(testSynth(), higher).output, 4'800,
                     14'400) < addedClickLimitDb);
}
