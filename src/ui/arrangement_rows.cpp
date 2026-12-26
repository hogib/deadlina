// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/arrangement_rows.hpp"

#include <algorithm>
#include <cstddef>

namespace lina::ui {

ArrangementRows::ArrangementRows(double trackHeight, double laneHeight,
                                 const std::vector<int> &lanes)
    : trackHeight_(trackHeight), laneHeight_(laneHeight) {
  tops_.reserve(lanes.size() + 1);
  tops_.push_back(0.0);
  for (const int count : lanes) {
    tops_.push_back(tops_.back() + trackHeight + (count * laneHeight));
  }
}

double ArrangementRows::top(int row) const {
  return tops_.at(static_cast<std::size_t>(row));
}

double ArrangementRows::laneTop(int row, int lane) const {
  return top(row) + trackHeight_ + (lane * laneHeight_);
}

ArrangementRows::Place ArrangementRows::at(double y) const {
  if (y < 0.0 || y >= contentHeight()) {
    return {};
  }
  const int row =
      static_cast<int>(std::ranges::upper_bound(tops_, y) - tops_.begin()) - 1;
  const double below = y - top(row) - trackHeight_;
  return {
      .row = row,
      .lane = below < 0.0 ? -1 : static_cast<int>(below / laneHeight_),
  };
}

std::pair<int, int> ArrangementRows::between(double top, double bottom) const {
  // The first track whose bottom is below `top`.
  const auto first = static_cast<int>(
      std::ranges::upper_bound(tops_.begin() + 1, tops_.end(), top) -
      (tops_.begin() + 1));
  const auto last = static_cast<int>(
      std::ranges::lower_bound(tops_.begin(), tops_.end() - 1, bottom) -
      tops_.begin());
  return {first, std::max(first, last)};
}

} // namespace lina::ui
