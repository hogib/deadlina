// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_DSP_LEVELS_HPP
#define LINA_DSP_LEVELS_HPP

namespace lina::dsp {

/// The level that stands for silence, as in the mixer (docs/design/09).
inline constexpr double silenceDb = -96.0;

/// 10^(db / 20); exactly 0 at and below `silenceDb`.
[[nodiscard]] double gainFromDb(double db) [[clang::nonblocking]];

struct Balance {
  double left{1.0};
  double right{1.0};

  friend bool operator==(const Balance &, const Balance &) = default;
};

/// The gains of a constant-power balance with unity gain at the centre, for
/// a place from -1 (left) to 1 (right): the mixer's law (docs/design/09,
/// "The mixer strip", 2). Exact at the centre and at both ends.
[[nodiscard]] Balance constantPowerBalance(double pan) [[clang::nonblocking]];

} // namespace lina::dsp

#endif // LINA_DSP_LEVELS_HPP
