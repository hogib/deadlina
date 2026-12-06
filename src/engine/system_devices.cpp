// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/system_devices.hpp"

#include <alsa/asoundlib.h>

#include <algorithm>
#include <cstdlib>
#include <optional>

namespace lina::engine::internal {

namespace {

/// The name JUCE gives a hinted PCM device.
std::string juceName(const PcmHint &hint) {
  if (hint.description.empty()) {
    return hint.id;
  }
  std::string name;
  for (const char c : hint.description) {
    if (c == '\n') {
      name += "; ";
    } else {
      name += c;
    }
  }
  return name;
}

std::optional<std::string> nameOf(const std::vector<PcmHint> &hints,
                                  std::string_view id) {
  const auto found = std::ranges::find(hints, id, &PcmHint::id);
  if (found == hints.end()) {
    return std::nullopt;
  }
  return juceName(*found);
}

/// One field of a hint; ALSA hands it over to be freed.
std::string hintField(const AlsaHintCalls &calls, const void *hint,
                      const char *field) {
  char *text = calls.get(hint, field);
  std::string value = text == nullptr ? "" : text;
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory)
  std::free(text);
  return value;
}

/// ALSA's own.
constexpr AlsaHintCalls alsaLibrary{
    .hint = snd_device_name_hint,
    .get = snd_device_name_get_hint,
    .free = snd_device_name_free_hint,
};

} // namespace

std::vector<std::string> alsaDefaultNames(const std::vector<PcmHint> &hints) {
  std::vector<std::string> names;
  // What JUCE's scan adds itself when ALSA does not hint the device.
  const std::array<const char *, sharedDefaultIds.size()> added{
      "Default ALSA Output",
      nullptr,
      "Pulseaudio output",
  };
  for (std::size_t index = 0; index < sharedDefaultIds.size(); ++index) {
    if (const auto name = nameOf(hints, sharedDefaultIds.at(index))) {
      names.push_back(*name);
    } else if (added.at(index) != nullptr) {
      names.emplace_back(added.at(index));
    }
  }
  return names;
}

std::vector<PcmHint> readAlsaHints(const AlsaHintCalls &calls) {
  std::vector<PcmHint> hints;
  void **list = nullptr;
  if (calls.hint(-1, "pcm", &list) != 0) {
    return hints;
  }
  // ALSA hands over an array that ends with a null pointer.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  for (void *const *hint = list; *hint != nullptr; ++hint) {
    hints.push_back({
        .id = hintField(calls, *hint, "NAME"),
        .description = hintField(calls, *hint, "DESC"),
    });
  }
  calls.free(list);
  return hints;
}

SystemDeviceSource alsaDeviceSource() {
  return {
      // JUCE hands the type over as a pointer made with new; null without
      // ALSA support.
      .type = std::unique_ptr<juce::AudioIODeviceType>(
          juce::AudioIODeviceType::createAudioIODeviceType_ALSA()),
      .defaultNames =
          [] { return alsaDefaultNames(readAlsaHints(alsaLibrary)); },
  };
}

} // namespace lina::engine::internal
