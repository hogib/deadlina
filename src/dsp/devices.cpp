// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/dsp/devices.hpp"

#include <algorithm>
#include <array>
#include <iterator>

namespace lina::dsp {

std::optional<std::size_t>
DeviceDescription::indexOf(std::string_view parameter) const {
  const auto found =
      std::ranges::find(parameters, parameter, &ParameterInfo::id);
  if (found == parameters.end()) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(std::distance(parameters.begin(), found));
}

std::span<const DeviceType *const> builtInDevices() {
  static const std::array<const DeviceType *, 1> devices{&gainStereo()};
  return devices;
}

} // namespace lina::dsp
