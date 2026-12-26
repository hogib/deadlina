// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a device says about one of its parameters.
//
// Every parameter has two values: the real one, in its unit, and the
// normalised one, from 0 to 1, which is what a document stores, what
// automation moves and what a processor is sent. The description maps one to
// the other. Since stored values are normalised, the range, the scale and the
// number of steps are part of a parameter's identity: once a device is
// released, changing any of them changes how every project that uses it
// sounds (docs/design/17-built-in-devices.md, "Rules every device follows",
// 1). A checked-in list guards them (tests/dsp/device-identities.txt).
//
// The exception is a list of choices that says how long it may become
// (`choiceRoom`): it can grow at its end, and what was stored keeps its
// meaning.
#ifndef LINA_DSP_PARAMETER_HPP
#define LINA_DSP_PARAMETER_HPP

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace lina::dsp {

/// How equal steps of the normalised value move the real one.
enum class Scale : std::uint8_t {
  /// By equal differences.
  Linear,
  /// By equal ratios: for frequencies and times. The minimum is above 0.
  Logarithmic,
};

/// What the real value counts, which decides how it is written.
enum class Unit : std::uint8_t {
  None,
  Decibels,
  /// 100 is the whole.
  Percent,
  /// A place between left (-1) and right (1).
  Balance,
};

struct ParameterInfo {
  /// Stable, and never shown: what documents and automation refer to.
  std::string_view id;
  /// For people, in English.
  std::string_view name;
  double minimum{0.0};
  double maximum{1.0};
  double defaultValue{0.0};
  Unit unit{Unit::None};
  Scale scale{Scale::Linear};
  /// The minimum of a level stands for silence and is written "-∞ dB".
  bool silentAtMinimum{false};
  /// How many values a stepped parameter has, evenly spaced from the
  /// minimum to the maximum; 0 for a continuous one.
  int steps{0};
  /// The names of a stepped parameter's values, one per step, or none.
  // Often left out, which GCC warns of without an initialiser.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::span<const std::string_view> choices{};
  /// For a list of choices that later versions may add to: how many it can
  /// ever have, which never changes once released. Choice k is stored as
  /// k / (choiceRoom - 1), whatever the list's length, so the choices there
  /// are fill only the lower part of 0 to 1, up to highest(); automation
  /// above that holds the last one. The minimum is 0 and the maximum the last
  /// choice's number. 0 for a parameter whose steps are final.
  int choiceRoom{0};
  /// DeviceType::makeContent() looks at it, so content is made anew when its
  /// stored value changes. (Automation moves only what the processor makes of
  /// it.)
  bool shapesContent{false};
  /// Whether automation may move it.
  bool automatable{true};

  /// The real value a normalised one stands for. A stepped parameter gives
  /// its nearest step. The ends and the default come back exactly.
  [[nodiscard]] double toReal(double normalised) const [[clang::nonblocking]];
  /// The normalised value of a real one, which is held to the range.
  [[nodiscard]] double toNormalised(double real) const [[clang::nonblocking]];

  /// The normalised value of the maximum: 1 but for a list with room.
  [[nodiscard]] double highest() const [[clang::nonblocking]];
  /// False for a stored choice that this version does not have: one that a
  /// later version added.
  [[nodiscard]] bool knows(double normalised) const [[clang::nonblocking]];

private:
  [[nodiscard]] double lastPlace() const [[clang::nonblocking]];
};

/// The unit as text ("dB", "%"); empty for one that has none.
[[nodiscard]] std::string_view unitText(Unit unit);

/// A real value written for people, with its unit, as the mixer writes levels
/// and pans: "+3.0 dB", "L 30", "150 %", or a choice's name.
[[nodiscard]] std::string valueText(const ParameterInfo &parameter,
                                    double real);

/// The real value that typed text means: what valueText() writes, in any
/// letter case, or a number with or without the unit ("-6", "30 l"). Nothing
/// for any other text and for a value outside the range, but a level below
/// one that stands for silence is silence.
[[nodiscard]] std::optional<double>
valueFromText(const ParameterInfo &parameter, std::string_view text);

} // namespace lina::dsp

#endif // LINA_DSP_PARAMETER_HPP
