// SPDX-License-Identifier: GPL-3.0-or-later
//
// Opening audio files with the engine's framework, for the media library's
// own sources. JUCE types stay behind this header; nothing above the media
// library sees them.
#ifndef LINA_MEDIA_INTERNAL_AUDIO_READING_HPP
#define LINA_MEDIA_INTERNAL_AUDIO_READING_HPP

#include "lina/media/import.hpp"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace lina::media::internal {

struct OpenedAudio {
  std::unique_ptr<juce::AudioFormatReader> reader;
  // Uncompressed WAV or AIFF.
  bool uncompressed{false};
};

// Opens any of the import formats, by content: the extension decides only
// which decoder is tried first. NotFound, Unsupported or Empty otherwise.
std::expected<OpenedAudio, ImportFailure>
openAudio(const std::filesystem::path &file);

// Checks that the engine can map the whole of an uncompressed WAV or AIFF
// file into memory: the file holds every frame its header promises.
// Corrupt otherwise.
std::expected<void, ImportFailure> mapsWhole(const std::filesystem::path &file);

// Reads the whole of an opened file in pieces of `pieceFrames` frames and
// hands each to `each(planes, count, last)`, which returns false to stop.
// What a decoder cannot give, at a damage in the file or past where it was
// cut short, reads as silence.
inline constexpr int pieceFrames = 65'536;

template <class Each> void readAll(juce::AudioFormatReader &reader, Each each) {
  const auto channels = static_cast<int>(reader.numChannels);
  std::vector<std::vector<float>> planes(
      static_cast<std::size_t>(channels),
      std::vector<float>(static_cast<std::size_t>(pieceFrames)));
  std::vector<float *> pointers;
  pointers.reserve(planes.size());
  for (auto &plane : planes) {
    pointers.push_back(plane.data());
  }
  for (std::int64_t position = 0; position < reader.lengthInSamples;
       position += pieceFrames) {
    const auto count = static_cast<int>(
        std::min<std::int64_t>(pieceFrames, reader.lengthInSamples - position));
    for (auto &plane : planes) {
      std::ranges::fill(plane, 0.0F);
    }
    std::ignore = reader.read(pointers.data(), channels, position, count);
    if (!each(planes, count, position + count >= reader.lengthInSamples)) {
      return;
    }
  }
}

// Tempo that the file's metadata states, if any.
std::optional<model::FileTempo>
fileTempo(const juce::StringPairArray &metadata);

} // namespace lina::media::internal

#endif // LINA_MEDIA_INTERNAL_AUDIO_READING_HPP
