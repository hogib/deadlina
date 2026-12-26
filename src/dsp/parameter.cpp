// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/dsp/parameter.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <locale>
#include <sstream>
#include <utility>

namespace lina::dsp {

namespace {

double fractionOf(const ParameterInfo &parameter, double real)
    [[clang::nonblocking]] {
  const double value = std::clamp(real, parameter.minimum, parameter.maximum);
  if (parameter.scale == Scale::Logarithmic) {
    return std::log(value / parameter.minimum) /
           std::log(parameter.maximum / parameter.minimum);
  }
  return (value - parameter.minimum) / (parameter.maximum - parameter.minimum);
}

/// Without the "-0.0" that rounding a small negative number leaves.
double rounded(double value, double perUnit) {
  return (std::round(value * perUnit) / perUnit) + 0.0;
}

std::string balanceText(double real) {
  const double percent = rounded(real * 100.0, 1.0);
  if (percent == 0.0) {
    return "C";
  }
  return std::format("{} {:.0f}", percent < 0.0 ? "L" : "R", std::abs(percent));
}

std::string levelText(const ParameterInfo &parameter, double real) {
  if (parameter.silentAtMinimum && real <= parameter.minimum) {
    return "-\u221E dB";
  }
  const double db = rounded(real, 10.0);
  return std::format("{}{:.1f} dB", db > 0.0 ? "+" : "", db);
}

/// Typed text in one form: in lower case, without blanks, with a plain minus
/// sign and a full stop.
std::string plain(std::string_view text) {
  std::string result;
  for (const char each : text) {
    if (each >= 'A' && each <= 'Z') {
      result += static_cast<char>(each - 'A' + 'a');
    } else if (each == ',') {
      result += '.';
    } else if (each != ' ' && each != '\t') {
      result += each;
    }
  }
  constexpr std::string_view minusSign = "\u2212";
  if (const auto at = result.find(minusSign); at != std::string::npos) {
    result.replace(at, minusSign.size(), "-");
  }
  return result;
}

/// All of `text` as a finite number.
std::optional<double> numberIn(const std::string &text) {
  // The classic locale, and no "inf", "nan" or anything behind the number.
  std::istringstream stream(text);
  stream.imbue(std::locale::classic());
  double value = 0.0;
  if (!(stream >> value) ||
      stream.peek() != std::istringstream::traits_type::eof()) {
    return std::nullopt;
  }
  return value;
}

/// "l30", "30l" or a number from -100 to 100.
std::optional<double> balanceIn(std::string text) {
  if (text == "c" || text == "centre" || text == "center") {
    return 0.0;
  }
  double side = 0.0;
  for (const auto &[letter, sign] :
       {std::pair{'l', -1.0}, std::pair{'r', 1.0}}) {
    if (side == 0.0 && text.starts_with(letter)) {
      text.erase(0, 1);
      side = sign;
    } else if (side == 0.0 && text.ends_with(letter)) {
      text.pop_back();
      side = sign;
    }
  }
  const auto percent = numberIn(text);
  if (!percent || (side != 0.0 && *percent < 0.0)) {
    return std::nullopt;
  }
  return (side == 0.0 ? 1.0 : side) * *percent / 100.0;
}

} // namespace

double ParameterInfo::lastPlace() const [[clang::nonblocking]] {
  return (choiceRoom > 0 ? choiceRoom : steps) - 1;
}

double ParameterInfo::toNormalised(double real) const [[clang::nonblocking]] {
  const double fraction = fractionOf(*this, real);
  return steps > 0 ? std::round(fraction * (steps - 1)) / lastPlace()
                   : fraction;
}

double ParameterInfo::toReal(double normalised) const [[clang::nonblocking]] {
  double fraction = std::clamp(normalised, 0.0, 1.0);
  if (steps > 0) {
    const double last = steps - 1;
    fraction = std::min(std::round(fraction * lastPlace()), last) / last;
  }
  // Stated, not computed: arithmetic need not land on them.
  if (fraction == 0.0) {
    return minimum;
  }
  if (fraction == 1.0) {
    return maximum;
  }
  if (normalised == toNormalised(defaultValue)) {
    return defaultValue;
  }
  if (scale == Scale::Logarithmic) {
    return minimum * std::pow(maximum / minimum, fraction);
  }
  return minimum + (fraction * (maximum - minimum));
}

double ParameterInfo::highest() const [[clang::nonblocking]] {
  return toNormalised(maximum);
}

bool ParameterInfo::knows(double normalised) const [[clang::nonblocking]] {
  return choiceRoom == 0 || std::round(normalised * lastPlace()) < steps;
}

std::string_view unitText(Unit unit) {
  if (unit == Unit::Decibels) {
    return "dB";
  }
  return unit == Unit::Percent ? "%" : "";
}

std::string valueText(const ParameterInfo &parameter, double real) {
  if (!parameter.choices.empty()) {
    const auto step = static_cast<std::size_t>(
        std::lround(fractionOf(parameter, real) * (parameter.steps - 1)));
    return std::string(parameter.choices.subspan(step).front());
  }
  if (parameter.unit == Unit::Balance) {
    return balanceText(real);
  }
  if (parameter.unit == Unit::Decibels) {
    return levelText(parameter, real);
  }
  if (parameter.unit == Unit::Percent) {
    return std::format("{:.0f} %", rounded(real, 1.0));
  }
  return std::format("{:.2f}", rounded(real, 100.0));
}

std::optional<double> valueFromText(const ParameterInfo &parameter,
                                    std::string_view text) {
  std::string typed = plain(text);
  double choice = 0.0;
  for (const std::string_view name : parameter.choices) {
    if (plain(name) == typed) {
      return parameter.minimum + (choice / (parameter.steps - 1) *
                                  (parameter.maximum - parameter.minimum));
    }
    ++choice;
  }
  if (!parameter.choices.empty()) {
    return std::nullopt;
  }
  // As written, an end may be rounded to just outside the range.
  for (const double end : {parameter.minimum, parameter.maximum}) {
    if (plain(valueText(parameter, end)) == typed) {
      return end;
    }
  }
  std::optional<double> value;
  if (parameter.unit == Unit::Balance) {
    value = balanceIn(std::move(typed));
  } else {
    const std::string unit = plain(unitText(parameter.unit));
    if (typed.ends_with(unit)) {
      typed.resize(typed.size() - unit.size());
    }
    if (parameter.silentAtMinimum && typed == "-inf") {
      return parameter.minimum;
    }
    value = numberIn(typed);
  }
  if (value && parameter.silentAtMinimum) {
    value = std::max(*value, parameter.minimum);
  }
  return value && *value >= parameter.minimum && *value <= parameter.maximum
             ? value
             : std::nullopt;
}

} // namespace lina::dsp
