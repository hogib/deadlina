// SPDX-License-Identifier: GPL-3.0-or-later
//
// Automation as the audio thread follows it (docs/design/06, "Automation").
//
// LINA drives automated parameters itself. Tracktion's own automation curves
// are not used: they are read once per block of the caller's, or per 128
// frames of it, so what is heard depends on the block size and a step lands up
// to that much late; a send's level lags by a block; and a parameter that
// becomes automated needs a new playback graph.
//
// The main thread works an envelope's points out on the device's sample grid
// (AutomationCurve), and hands the result over as an immutable object
// (hand_off.hpp). Everything the audio thread works out from it is a function
// of the frame of the timeline alone, never of how the stream is cut into
// blocks. That frame is Tracktion's edit time for the plugin, which is earlier
// than the playhead by the delay of the devices before it: the place in the
// timeline of the audio the plugin is given.
//
// Two kinds of follower:
//   - Levels (volume, pan, sends; GainAutomation): the exact gain is worked
//     out on every multiple of gainGrid frames and on every point, and runs
//     in a straight line between. A step, and a segment shorter than
//     declickSeconds, take declickSeconds from the frame they start on.
//   - Parameters of devices (DeviceAutomation, partEnd(), heldValue()): a
//     parameter takes its value at every point and, while its envelope
//     moves, on every multiple of parameterGrid frames. A stepped parameter
//     keeps the value of the last point.
#ifndef LINA_ENGINE_INTERNAL_AUTOMATION_HPP
#define LINA_ENGINE_INTERNAL_AUTOMATION_HPP

#include "lina/engine/internal/mixing.hpp"
#include "lina/engine/internal/time_map.hpp"
#include "lina/model/track.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace lina::engine::internal {

/// Exact gains are worked out this many frames apart at most.
inline constexpr std::int64_t gainGrid = 64;
/// A moving parameter of a device takes a new value this often, in frames.
inline constexpr std::int64_t parameterGrid = 64;
/// How long a step of a level takes.
inline constexpr double declickSeconds = 0.005;

/// The last multiple of `grid` at or before `frame`.
[[nodiscard]] constexpr std::int64_t gridFloor(std::int64_t frame,
                                               std::int64_t grid)
    [[clang::nonblocking]] {
  const std::int64_t rest = frame % grid;
  return frame - (rest < 0 ? rest + grid : rest);
}

/// One envelope on the sample grid: its points joined by straight lines, or,
/// for a stepped parameter, each point's value kept until the next. Before the
/// first point it has the first point's value, after the last the last's.
class AutomationCurve {
public:
  struct Point {
    std::int64_t frame{0};
    double value{0.0};

    friend bool operator==(const Point &, const Point &) = default;
  };

  /// `points` must hold one at least, in order of their frames.
  AutomationCurve(std::vector<Point> points, bool stepped);
  /// `points` as the document has them, one at least.
  [[nodiscard]] static AutomationCurve
  fromPoints(std::span<const model::AutomationPoint> points,
             const TimeMap &time, bool stepped);

  /// The value from `frame` on: of points on one frame, the last.
  [[nodiscard]] double at(std::int64_t frame) const [[clang::nonblocking]];
  /// The value `frame` is reached with: of points on one frame, the first.
  [[nodiscard]] double before(std::int64_t frame) const [[clang::nonblocking]];
  /// The first point after `frame`, or INT64_MAX.
  [[nodiscard]] std::int64_t pointAfter(std::int64_t frame) const
      [[clang::nonblocking]];
  /// The last point at or before `frame`, or INT64_MIN.
  [[nodiscard]] std::int64_t pointUpTo(std::int64_t frame) const
      [[clang::nonblocking]];
  /// True when the value changes between `frame` and the next point.
  [[nodiscard]] bool movesFrom(std::int64_t frame) const [[clang::nonblocking]];

  [[nodiscard]] std::span<const Point> points() const { return points_; }
  [[nodiscard]] bool stepped() const { return stepped_; }

  friend bool operator==(const AutomationCurve &,
                         const AutomationCurve &) = default;

private:
  std::vector<Point> points_;
  bool stepped_;
};

/// The gains of a mixer strip or a send over time, from the envelopes of its
/// volume and its pan (either may be constant). Immutable.
class GainAutomation {
public:
  /// `volume` in decibels and `pan` from -1 to 1, both on the grid of
  /// `time`. `serial` tells two objects apart.
  GainAutomation(std::uint64_t serial, const TimeMap &time,
                 const AutomationCurve &volume, const AutomationCurve &pan);

  [[nodiscard]] std::uint64_t serial() const [[clang::nonblocking]] {
    return serial_;
  }
  [[nodiscard]] const TimeMap &time() const [[clang::nonblocking]] {
    return time_;
  }

  /// The gains on one frame.
  [[nodiscard]] StereoGain at(std::int64_t frame) const [[clang::nonblocking]];
  /// The gains from `frame` on, one per frame; the spans are equally long.
  void fill(std::int64_t frame, std::span<float> left,
            std::span<float> right) const [[clang::nonblocking]];

  [[nodiscard]] const AutomationCurve &volume() const { return volume_; }
  [[nodiscard]] const AutomationCurve &pan() const { return pan_; }

private:
  /// A jump of the gains, as what is left over from before it at its frame.
  struct Step {
    std::int64_t frame{0};
    StereoGain rest;
  };

  [[nodiscard]] StereoGain exact(std::int64_t frame) const
      [[clang::nonblocking]];
  [[nodiscard]] StereoGain exactBefore(std::int64_t frame) const
      [[clang::nonblocking]];

  std::uint64_t serial_;
  TimeMap time_;
  std::int64_t declickFrames_;
  AutomationCurve volume_;
  AutomationCurve pan_;
  std::vector<Step> steps_;
};

/// The automated parameters of one device, as the document has them, for the
/// device's binding to follow (DeviceBinding::automate()). Parameters are
/// named by the identifier the document stores, whatever kind of device it is.
struct DeviceAutomation {
  struct Parameter {
    std::string id;
    /// One at least, in order of time.
    std::vector<model::AutomationPoint> points;

    friend bool operator==(const Parameter &, const Parameter &) = default;
  };

  TimeMap time;
  std::vector<Parameter> parameters;

  friend bool operator==(const DeviceAutomation &,
                         const DeviceAutomation &) = default;
};

/// A device's call is split into parts, in each of which its automated
/// parameters keep their values. The end of the part `frame` lies in: the
/// next point or, while a curve moves, the next multiple of parameterGrid;
/// `end` at the latest.
[[nodiscard]] std::int64_t partEnd(std::span<const AutomationCurve> curves,
                                   std::int64_t frame, std::int64_t end)
    [[clang::nonblocking]];
/// The value of a parameter in the part `frame` lies in. It depends on the
/// frame alone, not on where the call began.
[[nodiscard]] double heldValue(const AutomationCurve &curve, std::int64_t frame)
    [[clang::nonblocking]];

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_AUTOMATION_HPP
