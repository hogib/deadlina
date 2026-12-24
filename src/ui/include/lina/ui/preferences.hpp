// SPDX-License-Identifier: GPL-3.0-or-later
//
// The application's own preferences: one setting for all projects, kept
// between sessions in a file of the desktop's settings folder, never in a
// project file or its view file. So far the metronome
// and the length of the count-in (docs/design/04, "Metronome").
#ifndef LINA_UI_PREFERENCES_HPP
#define LINA_UI_PREFERENCES_HPP

#include <QString>

#include <array>

namespace lina::ui {

class Preferences {
public:
  /// The count-in lengths offered, in bars.
  static constexpr std::array<int, 4> countInChoices{0, 1, 2, 4};

  /// Read from `file`, an INI file, and written there on every change. An
  /// empty name keeps them for the session only. A file that is missing or
  /// holds values that are not allowed gives the defaults: the metronome
  /// off, no count-in.
  explicit Preferences(QString file = {});

  [[nodiscard]] bool metronome() const { return metronome_; }
  void setMetronome(bool on);

  [[nodiscard]] int countInBars() const { return countInBars_; }
  /// False, and nothing changes, for a length that is not offered.
  bool setCountInBars(int bars);

private:
  void save() const;

  QString file_;
  bool metronome_{false};
  int countInBars_{0};
};

} // namespace lina::ui

#endif // LINA_UI_PREFERENCES_HPP
