// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where an Engine's system devices come from, and which of them is the
// default output.
//
// JUCE's ALSA device type (JUCE 8.0.6, juce_ALSA_linux.cpp, the "PCM
// devices" variant) lists ALSA's PCM name hints, the list `aplay -L`
// prints, by their descriptions and never by their ids, and its
// getDefaultDeviceIndex() is the index of the "default" id or, when there
// is none, 0, which can be any PCM device, a card's own included. So the
// engine works out the default itself: from the same hints, the name JUCE
// gives to the PCM device "default", which is whatever the machine's ALSA
// configuration routes sound to by default; on a desktop with PipeWire or
// PulseAudio that is the sound server, shared with other applications
// (docs/design/11, "Working with the Linux audio system", rule 1). Failing
// that, "pipewire" and then "pulse", the sound servers' own PCM devices,
// which share the sound card in the same way. Nothing else is taken for
// the default: no card's own device, which another application may hold or
// which would hold the card for itself.
#ifndef LINA_ENGINE_INTERNAL_SYSTEM_DEVICES_HPP
#define LINA_ENGINE_INTERNAL_SYSTEM_DEVICES_HPP

#include <juce_audio_devices/juce_audio_devices.h>

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lina::engine::internal {

/// A PCM device as ALSA's name hints give it.
struct PcmHint {
  std::string id;
  /// Empty when the hint has none.
  std::string description;
};

/// The ids that may serve as the default output, best first.
inline constexpr std::array<std::string_view, 3> sharedDefaultIds{
    "default",
    "pipewire",
    "pulse",
};

/// The names under which JUCE's ALSA type lists the devices of
/// sharedDefaultIds, in that order, as far as `hints` holds them or JUCE
/// adds them itself. JUCE names a hinted device by its description, with
/// line breaks made "; ", or by its id when the description is empty; it
/// adds "default" as "Default ALSA Output" and "pulse" as "Pulseaudio
/// output" when they are not hinted but can be opened. Whether JUCE did is
/// for the caller to check against the names JUCE lists.
std::vector<std::string> alsaDefaultNames(const std::vector<PcmHint> &hints);

/// The three calls of ALSA's library that read its name hints, so that
/// tests can stand in for them: ALSA's own read each sound card's name
/// through the card's control device, which tests must not open.
struct AlsaHintCalls {
  /// snd_device_name_hint: 0 and a null-terminated array, or an error.
  int (*hint)(int card, const char *iface, void ***hints);
  /// snd_device_name_get_hint: a field, allocated with malloc, or null.
  char *(*get)(const void *hint, const char *field);
  /// snd_device_name_free_hint.
  int (*free)(void **hints);
};

/// ALSA's name hints for PCM devices, as JUCE's ALSA type reads them,
/// through `calls`. With ALSA's own calls it reads ALSA's configuration
/// and each card's name; it opens no PCM device.
std::vector<PcmHint> readAlsaHints(const AlsaHintCalls &calls);

/// What an Engine lists and opens as system devices.
struct SystemDeviceSource {
  /// Null when the build or the machine has no sound system.
  std::unique_ptr<juce::AudioIODeviceType> type;
  /// The names among those `type` lists that may be opened as the default,
  /// best first.
  std::function<std::vector<std::string>()> defaultNames;
};

/// The machine's own: JUCE's ALSA type and alsaDefaultNames().
SystemDeviceSource alsaDeviceSource();

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SYSTEM_DEVICES_HPP
