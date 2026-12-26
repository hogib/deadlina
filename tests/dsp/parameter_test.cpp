// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "lina/dsp/device.hpp"
#include "lina/dsp/event.hpp"
#include "lina/dsp/levels.hpp"
#include "lina/dsp/linear_ramp.hpp"
#include "lina/dsp/parameter.hpp"

#include <array>
#include <cmath>
#include <string_view>

using namespace lina::dsp;

TEST_CASE("a linear parameter maps by equal differences", "[dsp][parameter]") {
  const ParameterInfo info{
      .id = "x",
      .name = "X",
      .minimum = -10.0,
      .maximum = 30.0,
      .defaultValue = 0,
  };
  CHECK(info.toReal(0.5) == 10.0);
  CHECK(info.toNormalised(20.0) == 0.75);
  CHECK(info.toReal(-1.0) == -10.0);
  CHECK(info.toReal(2.0) == 30.0);
  CHECK(info.toNormalised(-50.0) == 0.0);
  CHECK(info.toNormalised(50.0) == 1.0);
}

TEST_CASE("a logarithmic parameter maps by equal ratios", "[dsp][parameter]") {
  const ParameterInfo info{
      .id = "x",
      .name = "X",
      .minimum = 20.0,
      .maximum = 20'000.0,
      .defaultValue = 1'000.0,
      .scale = Scale::Logarithmic,
  };
  CHECK(std::abs(info.toReal(1.0 / 3.0) - 200.0) < 1e-9);
  CHECK(std::abs(info.toNormalised(2'000.0) - (2.0 / 3.0)) < 1e-12);
  CHECK(info.toReal(info.toNormalised(1'000.0)) == 1'000.0);
}

TEST_CASE("a stepped parameter takes its nearest step", "[dsp][parameter]") {
  const ParameterInfo info{
      .id = "x",
      .name = "X",
      .minimum = -2.0,
      .maximum = 2.0,
      .steps = 5,
  };
  CHECK(info.toReal(0.30) == -1.0);
  CHECK(info.toReal(0.50) == 0.0);
  CHECK(info.toReal(0.99) == 2.0);
  CHECK(info.toNormalised(1.2) == 0.75);
}

TEST_CASE("a list of choices grows at its end and keeps what is stored",
          "[dsp][parameter]") {
  const auto listOf = [](int choices) {
    return ParameterInfo{
        .id = "x",
        .name = "X",
        .maximum = choices - 1.0,
        .defaultValue = 1.0,
        .steps = choices,
        .choiceRoom = 32,
    };
  };
  const ParameterInfo released = listOf(10);
  const ParameterInfo grown = listOf(16);
  for (int choice = 0; choice < 10; ++choice) {
    INFO("choice " << choice);
    const double stored = released.toNormalised(choice);
    CHECK(released.toReal(stored) == choice);
    CHECK(grown.toReal(stored) == choice);
    CHECK(released.knows(stored));
  }
  // The other way round the older one knows that it does not.
  CHECK(!released.knows(grown.toNormalised(10.0)));
  CHECK(grown.knows(grown.toNormalised(15.0)));
  // Automation above the last choice holds it.
  CHECK(released.highest() == 9.0 / 31.0);
  CHECK(released.toReal(0.7) == 9.0);
  CHECK(released.toReal(1.0) == 9.0);
  CHECK(released.toReal(0.0) == 0.0);
  // Without room every value stands for something.
  CHECK(ParameterInfo{.id = "x", .name = "X", .steps = 2}.knows(1.0));
  CHECK(ParameterInfo{.id = "x", .name = "X"}.highest() == 1.0);
}

TEST_CASE("values are written with their units", "[dsp][parameter]") {
  constexpr std::array<std::string_view, 3> names{"Low", "Mid", "High"};
  const ParameterInfo level{
      .id = "x",
      .name = "X",
      .minimum = -96.0,
      .maximum = 24.0,
      .unit = Unit::Decibels,
      .silentAtMinimum = true,
  };
  CHECK(valueText(level, -96.0) == "-∞ dB");
  CHECK(valueText(level, -6.02) == "-6.0 dB");
  CHECK(valueText(level, -0.01) == "0.0 dB");
  CHECK(valueText(level, 3.0) == "+3.0 dB");
  const ParameterInfo threshold{
      .id = "x",
      .name = "X",
      .minimum = -60.0,
      .maximum = 0.0,
      .unit = Unit::Decibels,
  };
  CHECK(valueText(threshold, -60.0) == "-60.0 dB");
  const ParameterInfo pan{
      .id = "x",
      .name = "X",
      .minimum = -1.0,
      .maximum = 1.0,
      .unit = Unit::Balance,
  };
  CHECK(valueText(pan, 0.0) == "C");
  CHECK(valueText(pan, -0.3) == "L 30");
  CHECK(valueText(pan, 1.0) == "R 100");
  const ParameterInfo width{
      .id = "x",
      .name = "X",
      .maximum = 200.0,
      .unit = Unit::Percent,
  };
  CHECK(valueText(width, 149.6) == "150 %");
  CHECK(valueText({}, 0.256) == "0.26");
  const ParameterInfo choice{
      .id = "x",
      .name = "X",
      .maximum = 2.0,
      .steps = 3,
      .choices = names,
  };
  CHECK(valueText(choice, 1.0) == "Mid");
  CHECK(valueText(choice, 2.0) == "High");
  ParameterInfo roomy = choice;
  roomy.choiceRoom = 8;
  CHECK(valueText(roomy, roomy.toReal(1.0 / 7.0)) == "Mid");
  CHECK(valueText(roomy, 2.0) == "High");
  CHECK(unitText(Unit::Decibels) == "dB");
  CHECK(unitText(Unit::Percent) == "%");
  CHECK(unitText(Unit::Balance).empty());
  CHECK(unitText(Unit::None).empty());
}

TEST_CASE("typed values are read in the parameter's unit", "[dsp][parameter]") {
  constexpr std::array<std::string_view, 3> names{"Low", "Mid", "Very High"};
  const ParameterInfo level{
      .id = "x",
      .name = "X",
      .minimum = -96.0,
      .maximum = 24.0,
      .unit = Unit::Decibels,
      .silentAtMinimum = true,
  };
  for (const std::string_view six : {
           "-6",
           "-6 dB",
           " -6,0 DB ",
           "\u22126.0db",
           "-0.6e1",
       }) {
    INFO(six);
    CHECK(valueFromText(level, six) == -6.0);
  }
  CHECK(valueFromText(level, "+3.0 dB") == 3.0);
  for (const std::string_view silence : {
           "-inf",
           "-INF dB",
           "-\u221E dB",
           "\u2212\u221E dB",
           "-96",
           "-120 dB",
       }) {
    INFO(silence);
    CHECK(valueFromText(level, silence) == -96.0);
  }
  for (const std::string_view none : {
           "",
           "dB",
           "loud",
           "6 %",
           "24.1",
           "1 2x",
           "inf",
           "nan",
           "1e999",
           "--6",
       }) {
    INFO(none);
    CHECK(valueFromText(level, none) == std::nullopt);
  }
  const ParameterInfo pan{
      .id = "x",
      .name = "X",
      .minimum = -1.0,
      .maximum = 1.0,
      .unit = Unit::Balance,
  };
  for (const std::string_view left : {"L 30", "30 l", "-30"}) {
    INFO(left);
    CHECK(valueFromText(pan, left) == -0.3);
  }
  CHECK(valueFromText(pan, "r100") == 1.0);
  CHECK(valueFromText(pan, "30") == 0.3);
  CHECK(valueFromText(pan, "Centre") == 0.0);
  CHECK(valueFromText(pan, "center") == 0.0);
  CHECK(valueFromText(pan, "c") == 0.0);
  for (const std::string_view none : {"L", "L -30", "R 101", "l30r", "up"}) {
    INFO(none);
    CHECK(valueFromText(pan, none) == std::nullopt);
  }
  const ParameterInfo choice{
      .id = "x",
      .name = "X",
      .maximum = 2.0,
      .steps = 3,
      .choices = names,
      .choiceRoom = 16,
  };
  const ParameterInfo width{
      .id = "x",
      .name = "X",
      .maximum = 200.0,
      .unit = Unit::Percent,
  };
  CHECK(valueFromText(width, "150\t%") == 150.0);
  CHECK(valueFromText(width, "-1 %") == std::nullopt);
  CHECK(valueFromText(width, "201") == std::nullopt);
  CHECK(valueFromText(choice, "mid") == 1.0);
  CHECK(valueFromText(choice, "very high") == 2.0);
  CHECK(valueFromText(choice, "2") == std::nullopt);
  // An end that is written as a number just outside the range.
  const ParameterInfo seconds{
      .id = "x",
      .name = "X",
      .minimum = 0.018,
      .maximum = 9.996,
      .defaultValue = 1.0,
      .scale = Scale::Logarithmic,
  };
  CHECK(valueFromText(seconds, "10.00") == 9.996);
  CHECK(valueFromText(seconds, "0.02") == 0.018);
  CHECK(valueFromText(seconds, "0.5") == 0.5);
}

TEST_CASE("a description finds its parameters by identity",
          "[dsp][parameter]") {
  constexpr std::array<ParameterInfo, 2> parameters{
      ParameterInfo{.id = "a", .name = "A"},
      ParameterInfo{.id = "b", .name = "B"},
  };
  const DeviceDescription description{
      .id = "d",
      .name = "D",
      .parameters = parameters,
  };
  CHECK(description.indexOf("b") == 1);
  CHECK(description.indexOf("c") == std::nullopt);
}

TEST_CASE("levels and the balance are exact where it counts", "[dsp][levels]") {
  CHECK(gainFromDb(0.0) == 1.0);
  CHECK(gainFromDb(20.0) == 10.0);
  CHECK(gainFromDb(silenceDb) == 0.0);
  CHECK(std::abs(gainFromDb(-6.0) - 0.501'187'233'627'272) < 1e-12);
  CHECK(constantPowerBalance(0.0) == Balance{.left = 1.0, .right = 1.0});
  CHECK(constantPowerBalance(-1.0).right == 0.0);
  CHECK(constantPowerBalance(1.0).left == 0.0);
  for (int step = -10; step <= 10; ++step) {
    const Balance balance = constantPowerBalance(step / 10.0);
    CHECK(std::abs((balance.left * balance.left) +
                   (balance.right * balance.right) - 2.0) < 1e-12);
  }
}

TEST_CASE("a ramp is a straight line that ends on its target", "[dsp][ramp]") {
  LinearRamp ramp;
  ramp.prepare(1'000.0, 0.010);
  ramp.jump(1.0);
  CHECK(ramp.settled());
  CHECK(ramp.next() == 1.0);
  ramp.aim(0.3);
  for (int frame = 1; frame <= 10; ++frame) {
    CHECK(!ramp.settled());
    CHECK(std::abs(ramp.next() - (1.0 - (0.07 * frame))) < 1e-12);
  }
  CHECK(ramp.settled());
  CHECK(ramp.value() == 0.3);

  SECTION("aiming at the same target does not start it again") {
    ramp.aim(1.3);
    std::ignore = ramp.next();
    ramp.aim(1.3);
    CHECK(std::abs(ramp.next() - 0.5) < 1e-12);
  }
  SECTION("a new target on the way starts from where the ramp is") {
    ramp.aim(1.3);
    for (int frame = 0; frame < 5; ++frame) {
      std::ignore = ramp.next();
    }
    ramp.aim(0.0);
    CHECK(std::abs(ramp.next() - 0.72) < 1e-12);
  }
}

TEST_CASE("events and gains compare by everything they hold",
          "[dsp][parameter]") {
  CHECK(NoteOn{.pitch = 1, .velocity = 1.0F} !=
        NoteOn{.pitch = 2, .velocity = 1.0F});
  CHECK(NoteOff{.pitch = 1, .velocity = 1.0F} !=
        NoteOff{.pitch = 2, .velocity = 1.0F});
  CHECK(KeyPressure{.pitch = 1, .value = 1.0F} !=
        KeyPressure{.pitch = 2, .value = 1.0F});
  CHECK(ControllerChange{.controller = 1, .value = 1.0F} !=
        ControllerChange{.controller = 2, .value = 1.0F});
  CHECK(Balance{.left = 0.5, .right = 1.0} !=
        Balance{.left = 1.0, .right = 1.0});
}
