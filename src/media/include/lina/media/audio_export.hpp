// SPDX-License-Identifier: GPL-3.0-or-later
//
// The file an export writes (docs/design/06, "Export", rules 3 and 4): the
// rendered audio, in floating point, goes to a WAV or FLAC file piece by
// piece, never all in memory. The file is made beside its target as
// "<name>.lina-partial" and takes the target's place only when it is
// complete and on the disk; a file that was there stays until then, and
// whatever fails, nothing half-written is left.
//
// Where the format has fewer bits than the audio, the difference is dithered:
// noise of two evenly spread random numbers, each as wide as one step of the
// format, is added before rounding, which turns the rounding error into a
// steady hiss instead of distortion. The noise is a function of the frame
// and the channel alone, so the same audio always gives the same file.
#ifndef LINA_MEDIA_AUDIO_EXPORT_HPP
#define LINA_MEDIA_AUDIO_EXPORT_HPP

#include "lina/format/error.hpp"
#include "lina/format/file_system.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>

namespace lina::media {

enum class ExportFileType : std::uint8_t { Wav, Flac };

struct ExportFormat {
  ExportFileType type{ExportFileType::Wav};
  // 16, 24 or, for WAV alone, 32: floating point.
  int bitDepth{24};
  int sampleRate{48'000};

  friend bool operator==(const ExportFormat &, const ExportFormat &) = default;
};

// What was written.
struct ExportStatistics {
  std::int64_t frames{0};
  // The largest sample, 1 being full scale.
  double peak{0.0};
  // Frames with a sample beyond full scale. A format of whole numbers cuts
  // them off there; floating point keeps them.
  std::int64_t framesOver{0};

  friend bool operator==(const ExportStatistics &,
                         const ExportStatistics &) = default;
};

// One sample as a whole number of `bitDepth` bits, dithered with the noise
// of its frame and channel and held inside the range. Something that is not
// a number gives silence.
std::int32_t ditheredSample(float sample, int bitDepth, std::int64_t frame,
                            int channel);

// A stereo file being written. Destroyed before finish() succeeded, it takes
// its partial file with it.
class ExportFile {
public:
  // `files` must outlive the object. Throws std::invalid_argument for a
  // format that is not offered; fails where the partial file cannot be made,
  // or something that is not a file is at `target` or in the way.
  static std::expected<std::unique_ptr<ExportFile>, format::Error>
  create(format::FileSystem &files, const std::filesystem::path &target,
         const ExportFormat &format);

  ExportFile() = default;
  ExportFile(const ExportFile &) = delete;
  ExportFile &operator=(const ExportFile &) = delete;
  ExportFile(ExportFile &&) = delete;
  ExportFile &operator=(ExportFile &&) = delete;
  virtual ~ExportFile() = default;

  // Appends frames; both channels must be as long. After a failure only the
  // destructor may follow.
  virtual std::expected<void, format::Error>
  write(std::span<const float> left, std::span<const float> right) = 0;

  // Completes the file, waits until it is on the disk and puts it in place
  // of the target. May be called on another thread than the rest, once.
  virtual std::expected<ExportStatistics, format::Error> finish() = 0;
};

} // namespace lina::media

#endif // LINA_MEDIA_AUDIO_EXPORT_HPP
