// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/mixer_values.hpp"

#include "lina/model/clip.hpp"
#include "lina/model/track.hpp"

#include <QCoreApplication>
#include <QLocale>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lina::ui {

namespace {

constexpr double decibelsPerDecade = 20.0;
constexpr double percent = 100.0;
constexpr double meterFloorDb = -60.0;
constexpr double meterTopDb = 6.0;
constexpr QChar infinity(0x221E);
constexpr QChar minusSign(0x2212);

/// A number as a person types it, with a full stop or a comma.
std::optional<double> number(QString text) {
  text.replace(minusSign, QLatin1Char('-'));
  text.replace(QLatin1Char(','), QLatin1Char('.'));
  bool read = false;
  const double value = QLocale::c().toDouble(text.trimmed(), &read);
  return read && std::isfinite(value) ? std::optional(value) : std::nullopt;
}

double amplitudeDb(double amplitude) {
  return decibelsPerDecade * std::log10(amplitude);
}

} // namespace

double levelPosition(double db, double topDb) {
  if (db <= model::silenceDb) {
    return 0.0;
  }
  return std::min(1.0, std::pow(10.0, (db - topDb) / decibelsPerDecade / 3.0));
}

double levelAt(double position, double topDb) {
  if (!(position > 0.0)) {
    return model::silenceDb;
  }
  const double db =
      topDb + (3.0 * decibelsPerDecade * std::log10(std::min(position, 1.0)));
  return std::max(db, model::silenceDb);
}

QString formatLevel(double db) {
  if (db <= model::silenceDb) {
    return QStringLiteral("-%1 dB").arg(infinity);
  }
  // Rounded first, so that nothing is written as "-0.0".
  const double tenths = std::round(db * 10.0) / 10.0;
  const QString sign = tenths > 0.0 ? QStringLiteral("+") : QString();
  return QStringLiteral("%1%2 dB").arg(
      sign, QLocale::c().toString(tenths == 0.0 ? 0.0 : tenths, 'f', 1));
}

std::optional<double> parseLevel(const QString &text, double topDb) {
  QString value = text.trimmed();
  if (value.endsWith(QLatin1String("db"), Qt::CaseInsensitive)) {
    value.chop(2);
    value = value.trimmed();
  }
  value.replace(minusSign, QLatin1Char('-'));
  if (value == QStringLiteral("-%1").arg(infinity) ||
      value.compare(QLatin1String("-inf"), Qt::CaseInsensitive) == 0) {
    return model::silenceDb;
  }
  const auto db = number(value);
  if (!db || *db > topDb) {
    return std::nullopt;
  }
  return std::max(*db, model::silenceDb);
}

QString formatPan(double pan) {
  const auto share = std::lround(std::abs(pan) * percent);
  if (share == 0) {
    return QCoreApplication::translate("lina::ui", "C", "pan: centre");
  }
  return (pan < 0.0 ? QCoreApplication::translate("lina::ui", "L %1",
                                                  "pan: percent to the left")
                    : QCoreApplication::translate("lina::ui", "R %1",
                                                  "pan: percent to the right"))
      .arg(share);
}

std::optional<double> parsePan(const QString &text) {
  QString value = text.trimmed().toLower();
  if (value == QLatin1String("c") || value == QLatin1String("centre") ||
      value == QLatin1String("center")) {
    return 0.0;
  }
  double side = 1.0;
  bool sided = false;
  for (const auto &[letter, sign] : {
           std::pair{QLatin1Char('l'), -1.0},
           std::pair{QLatin1Char('r'), 1.0},
       }) {
    if (value.startsWith(letter)) {
      value.remove(0, 1);
    } else if (value.endsWith(letter)) {
      value.chop(1);
    } else {
      continue;
    }
    side = sign;
    sided = true;
    break;
  }
  const auto share = number(value);
  if (!share || std::abs(*share) > percent || (sided && *share < 0.0)) {
    return std::nullopt;
  }
  return side * *share / percent;
}

QString formatDelay(std::int64_t frames, double milliseconds) {
  if (frames == 0) {
    return QCoreApplication::translate("lina::ui", "None");
  }
  return QCoreApplication::translate("lina::ui", "%1 ms (%2 samples)")
      .arg(QLocale::c().toString(milliseconds, 'f', 1))
      .arg(frames);
}

double meterPosition(double amplitude) {
  if (!(amplitude > 0.0)) {
    return 0.0;
  }
  return std::clamp((amplitudeDb(amplitude) - meterFloorDb) /
                        (meterTopDb - meterFloorDb),
                    0.0, 1.0);
}

double meterFullScale() { return meterPosition(1.0); }

} // namespace lina::ui
