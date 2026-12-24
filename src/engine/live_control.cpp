// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/live_control.hpp"

#include <algorithm>

namespace lina::engine::internal {

namespace {

// Bits of a packed TrackInputSettings.
constexpr std::uint64_t armedBit = 1U;
constexpr unsigned monitoringShift = 1;
constexpr unsigned kindShift = 3;
constexpr unsigned stereoShift = 5;
constexpr unsigned deviceShift = 8;
constexpr unsigned channelShift = 32;
constexpr std::uint64_t twoBits = 3U;
constexpr std::uint64_t sixteenBits = 0xFFFFU;
constexpr std::uint64_t thirtyTwoBits = 0xFFFF'FFFFU;

} // namespace

std::uint64_t TrackInputSettings::pack() const [[clang::nonblocking]] {
  return (armed ? armedBit : 0U) |
         (static_cast<std::uint64_t>(monitoring) << monitoringShift) |
         (static_cast<std::uint64_t>(kind) << kindShift) |
         (static_cast<std::uint64_t>(stereo ? 1U : 0U) << stereoShift) |
         (static_cast<std::uint64_t>(device) << deviceShift) |
         (static_cast<std::uint64_t>(channel) << channelShift);
}

TrackInputSettings TrackInputSettings::unpack(std::uint64_t word)
    [[clang::nonblocking]] {
  return {
      .armed = (word & armedBit) != 0,
      .monitoring =
          static_cast<model::Monitoring>((word >> monitoringShift) & twoBits),
      .kind = static_cast<Kind>((word >> kindShift) & twoBits),
      .channel =
          static_cast<std::uint32_t>((word >> channelShift) & thirtyTwoBits),
      .stereo = ((word >> stereoShift) & 1U) != 0,
      .device = static_cast<std::uint16_t>((word >> deviceShift) & sixteenBits),
  };
}

bool hearsInput(const TrackInputSettings &settings, bool clipSounds,
                bool rendering) [[clang::nonblocking]] {
  if (rendering || settings.monitoring == model::Monitoring::Off) {
    return false;
  }
  if (settings.monitoring == model::Monitoring::On) {
    return true;
  }
  return settings.armed && !clipSounds;
}

std::uint16_t LiveControl::midiDevice(std::string_view name) {
  constexpr std::size_t last = 0xFFFF;
  const auto number =
      static_cast<std::uint16_t>(std::min(midiDevices_.size(), last));
  return midiDevices_.try_emplace(std::string(name), number).first->second;
}

InputCursor::Part InputCursor::next(const InputBlock &block,
                                    std::int64_t frames)
    [[clang::nonblocking]] {
  if (block.number != number_) {
    number_ = block.number;
    used_ = 0;
  }
  const Part part{
      .offset = used_,
      .frames = std::clamp<std::int64_t>(frames, 0, block.frames - used_),
  };
  used_ += part.frames;
  return part;
}

} // namespace lina::engine::internal
