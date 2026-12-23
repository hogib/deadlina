// SPDX-License-Identifier: GPL-3.0-or-later
//
// An audio file as the player reads it: an uncompressed WAV or AIFF file
// mapped whole into memory on the main thread, read on audio threads.
//
// Real time. Reading copies from the mapping and converts to floating point;
// it neither allocates nor locks, and several audio threads may read one
// file at once. A file is mapped when a clip first uses it, and a worker
// then reads a frame on every page of it (prefault(), prefaulter.hpp), so
// that the operating system has loaded the pages before playback reads
// them. What is left is memory pressure: the system may drop pages it has
// loaded, as they are clean copies of the file, and a page dropped is
// loaded again when it is next read, on the audio thread, as with any
// memory-mapped player. Files larger than the memory that is free are the
// likely case; the remedy there is more memory.
#ifndef LINA_ENGINE_INTERNAL_MEDIA_FILE_HPP
#define LINA_ENGINE_INTERNAL_MEDIA_FILE_HPP

#include "lina/engine/project_report.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <stop_token>

namespace juce {
class MemoryMappedAudioFormatReader;
} // namespace juce

namespace lina::engine::internal {

class MediaFile {
public:
  /// Maps the file. Missing, Unreadable (not audio, no frames, or shorter
  /// than it says) or UnsupportedFormat (audio, but not a file that can be
  /// mapped: FLAC, MP3, Ogg Vorbis). The sample rate is that found, or 0.
  struct Refusal {
    MediaProblem problem{MediaProblem::Missing};
    double sampleRate{0.0};
  };
  static std::expected<std::shared_ptr<const MediaFile>, Refusal>
  open(const std::filesystem::path &file);

  MediaFile(std::unique_ptr<juce::MemoryMappedAudioFormatReader> reader,
            std::filesystem::path path);
  ~MediaFile();
  MediaFile(const MediaFile &) = delete;
  MediaFile &operator=(const MediaFile &) = delete;
  MediaFile(MediaFile &&) = delete;
  MediaFile &operator=(MediaFile &&) = delete;

  [[nodiscard]] std::int64_t frames() const noexcept { return frames_; }
  [[nodiscard]] double sampleRate() const noexcept { return sampleRate_; }

  /// Reads `left.size()` frames from `start` into two planes of equal
  /// length. A mono file reads the same into both; a file of more channels
  /// gives its first two. Frames outside the file are silence.
  void read(std::int64_t start, std::span<float> left,
            std::span<float> right) const noexcept [[clang::nonblocking]];

  /// A worker's: reads a frame on every page of the file's sound, first to
  /// last, so that each is loaded; returns how many frames it read. Stops
  /// early when `stop` is asked to.
  [[nodiscard]] std::int64_t prefault(const std::stop_token &stop) const;
  /// Frames to a page of memory, at least one.
  [[nodiscard]] std::int64_t framesPerPage() const noexcept {
    return framesPerPage_;
  }
  /// The file as opened.
  [[nodiscard]] const std::filesystem::path &path() const noexcept {
    return path_;
  }

private:
  std::unique_ptr<juce::MemoryMappedAudioFormatReader> reader_;
  std::int64_t frames_{0};
  double sampleRate_{0.0};
  int channels_{0};
  /// Frames to a page of memory, at least one.
  std::int64_t framesPerPage_{1};
  std::filesystem::path path_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_MEDIA_FILE_HPP
