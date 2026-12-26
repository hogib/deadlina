// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where the arrangement's rows are: every track has one row for its clips,
// all of one height, and under it the automation lanes shown for it, all of
// one height too. Heights are in content coordinates, from the top of the
// first track. A plain value, worked out once per use.
#ifndef LINA_UI_ARRANGEMENT_ROWS_HPP
#define LINA_UI_ARRANGEMENT_ROWS_HPP

#include <utility>
#include <vector>

namespace lina::ui {

class ArrangementRows {
public:
  /// `lanes` holds the number of lanes under each track.
  ArrangementRows(double trackHeight, double laneHeight,
                  const std::vector<int> &lanes);

  struct Place {
    /// The track, or -1 above the first and below the last.
    int row{-1};
    /// The lane under it, or -1 for the track's own row.
    int lane{-1};

    friend bool operator==(const Place &, const Place &) = default;
  };

  [[nodiscard]] int count() const { return static_cast<int>(tops_.size()) - 1; }
  [[nodiscard]] double trackHeight() const { return trackHeight_; }
  [[nodiscard]] double laneHeight() const { return laneHeight_; }
  /// The top of a track's row; of one past the last, the bottom of it all.
  [[nodiscard]] double top(int row) const;
  [[nodiscard]] double laneTop(int row, int lane) const;
  [[nodiscard]] double contentHeight() const { return tops_.back(); }
  [[nodiscard]] Place at(double y) const;
  /// The tracks with a part between two heights, first and one past the
  /// last.
  [[nodiscard]] std::pair<int, int> between(double top, double bottom) const;

private:
  double trackHeight_;
  double laneHeight_;
  /// One more than there are tracks.
  std::vector<double> tops_;
};

} // namespace lina::ui

#endif // LINA_UI_ARRANGEMENT_ROWS_HPP
