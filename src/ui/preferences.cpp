// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/preferences.hpp"

#include <QSettings>

#include <algorithm>
#include <iterator>
#include <utility>

namespace lina::ui {

namespace {

const char *const metronomeKey = "transport/metronome";
const char *const countInKey = "transport/countInBars";

bool offered(int bars) {
  return std::ranges::find(Preferences::countInChoices, bars) !=
         Preferences::countInChoices.end();
}

} // namespace

Preferences::Preferences(QString file) : file_(std::move(file)) {
  if (file_.isEmpty()) {
    return;
  }
  const QSettings settings(file_, QSettings::IniFormat);
  metronome_ = settings.value(metronomeKey, false).toBool();
  bool number = false;
  const int bars = settings.value(countInKey, 0).toInt(&number);
  countInBars_ = number && offered(bars) ? bars : 0;
}

void Preferences::setMetronome(bool on) {
  metronome_ = on;
  save();
}

bool Preferences::setCountInBars(int bars) {
  if (!offered(bars)) {
    return false;
  }
  countInBars_ = bars;
  save();
  return true;
}

void Preferences::save() const {
  if (file_.isEmpty()) {
    return;
  }
  QSettings settings(file_, QSettings::IniFormat);
  settings.setValue(metronomeKey, metronome_);
  settings.setValue(countInKey, countInBars_);
  settings.sync();
}

} // namespace lina::ui
