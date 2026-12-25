// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_ENGINE_LEVELS_HPP
#define LINA_ENGINE_LEVELS_HPP

#include "lina/model/ids.hpp"

namespace lina::engine {

/// How loud a track was: the highest amplitude that left its mixer strip on
/// each side, 1 being full scale
/// (docs/design/09-mixer-routing-and-devices.md, "The mixer strip", rule 6).
struct TrackLevel {
  model::TrackId track;
  float left{0.0F};
  float right{0.0F};

  friend bool operator==(const TrackLevel &, const TrackLevel &) = default;
};

} // namespace lina::engine

#endif // LINA_ENGINE_LEVELS_HPP
