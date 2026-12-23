// SPDX-License-Identifier: GPL-3.0-or-later
//
// What LINA works out from an audio file once and keeps in the project's
// cache/ folder (docs/design/07-audio-clips-and-tempo-sync.md, "Source tempo"
// 3 and "Importing and displaying audio" 2; docs/design/10, "What a saved
// project consists of" 2): the waveform overview and the tempo estimate.
// Cached files are named after the content hash of the media file, so they
// are found again for the same content under any name, and a cache that is
// deleted, damaged or of another version is simply computed anew.
//
// Everything here blocks and belongs on a worker (MediaService). Nothing
// throws: failures are returned.
#ifndef LINA_MEDIA_ANALYSIS_HPP
#define LINA_MEDIA_ANALYSIS_HPP

#include "lina/format/error.hpp"
#include "lina/format/file_system.hpp"
#include "lina/media/import.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace lina::media {

// --- Waveform overview ---

// One stretch of audio as a view draws it: the lowest and the highest sample.
struct Peak {
  float low{0.0F};
  float high{0.0F};

  friend bool operator==(const Peak &, const Peak &) = default;
};

// The overview of a file: per channel, one peak for every `framesPerPeak`
// frames, the last one for what is left.
struct Overview {
  static constexpr std::uint32_t defaultFramesPerPeak = 256;

  std::uint32_t framesPerPeak{defaultFramesPerPeak};
  std::int64_t frames{0};
  // channels[c][i] covers frames [i * framesPerPeak, (i + 1) * framesPerPeak).
  std::vector<std::vector<Peak>> channels;

  friend bool operator==(const Overview &, const Overview &) = default;
};

// Reads the whole file and computes its overview.
std::expected<Overview, ImportFailure>
computeOverview(const std::filesystem::path &file,
                std::uint32_t framesPerPeak = Overview::defaultFramesPerPeak);

// The cached form: a little-endian binary file with a version, the shape
// and the peaks.
std::string encodeOverview(const Overview &overview);
// Empty for bytes that are not a whole overview of this version.
std::optional<Overview> decodeOverview(std::string_view bytes);

// --- Tempo ---

// The tempo estimate of a file, from the bundled SoundTouch's beat detector
// over all of its audio mixed to mono. Empty when it finds no steady pulse
// in the range it looks in. The same file always gives the same estimate.
std::expected<std::optional<double>, ImportFailure>
estimateTempo(const std::filesystem::path &file);

std::string encodeTempo(std::optional<double> estimate);
// Empty for bytes that are not a cached estimate of this version; an empty
// estimate inside for "no steady pulse".
std::optional<std::optional<double>> decodeTempo(std::string_view bytes);

// --- The cache ---

// Files named "<content hash>.<kind>" in the project's cache/ folder.
class AnalysisCache {
public:
  AnalysisCache(format::FileSystem &fileSystem, std::filesystem::path folder);

  // The cached bytes, or empty when there are none (or they cannot be read).
  [[nodiscard]] std::optional<std::string> load(const std::string &hash,
                                                const std::string &kind) const;
  // Stores through a temporary file and a rename, so that a reader never
  // sees half a file. Creates the folder when it is missing.
  std::expected<void, format::Error> store(const std::string &hash,
                                           const std::string &kind,
                                           std::string_view bytes) const;

  [[nodiscard]] std::filesystem::path path(const std::string &hash,
                                           const std::string &kind) const;

private:
  format::FileSystem *fileSystem_;
  std::filesystem::path folder_;
};

} // namespace lina::media

#endif // LINA_MEDIA_ANALYSIS_HPP
