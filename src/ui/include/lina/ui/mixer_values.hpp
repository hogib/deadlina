// SPDX-License-Identifier: GPL-3.0-or-later
//
// The mixer's values as they are shown, typed and dragged
// (docs/design/12-interaction-principles.md, principle 8; the ranges are
// those of docs/design/09-mixer-routing-and-devices.md). As every value of
// the interface (units.hpp), the text does not depend on the system's
// language: written with a full stop, read with a full stop or a comma.
#ifndef LINA_UI_MIXER_VALUES_HPP
#define LINA_UI_MIXER_VALUES_HPP

#include <QString>

#include <cstdint>
#include <optional>

namespace lina::ui {

/// Where a level stands on a control that runs from silence (0) to
/// `topDb` (1). The control follows the cube root of the gain, which gives
/// the loud end, where levels are set, most of the way.
[[nodiscard]] double levelPosition(double db, double topDb);
/// The level at a position; silence at 0 and below the quietest level a
/// document holds.
[[nodiscard]] double levelAt(double position, double topDb);

/// "-6.0 dB", "+2.5 dB", "0.0 dB"; "-∞ dB" for silence.
[[nodiscard]] QString formatLevel(double db);
/// Reads "-6", "-6 dB", "+2,5", "-inf" or "-∞" as a level up to `topDb`;
/// anything below the quietest level is silence. Empty for anything else and
/// for a level above `topDb`.
[[nodiscard]] std::optional<double> parseLevel(const QString &text,
                                               double topDb);

/// "C", "L 30", "R 100": the side and how far to it, in percent.
[[nodiscard]] QString formatPan(double pan);
/// Reads what formatPan() writes, in either order and either case ("30L"),
/// "centre", and a number from -100 (left) to 100 (right).
[[nodiscard]] std::optional<double> parsePan(const QString &text);

/// "10.7 ms (512 samples)" and "None", for the delay being compensated.
[[nodiscard]] QString formatDelay(std::int64_t frames, double milliseconds);

/// Where an amplitude stands on a meter that runs from -60 dB (0) to +6 dB
/// (1).
[[nodiscard]] double meterPosition(double amplitude);
/// Full scale on that meter.
[[nodiscard]] double meterFullScale();

} // namespace lina::ui

#endif // LINA_UI_MIXER_VALUES_HPP
