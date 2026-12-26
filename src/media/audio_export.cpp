// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/media/audio_export.hpp"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lina::media {

namespace {

constexpr unsigned channelCount = 2;
// The middle of the encoder's levels, its own default.
constexpr int flacLevel = 5;

// What JUCE's writers write to. They look at few of the errors, and at none
// while they complete a header; the first one is kept here.
class Sink final : public juce::OutputStream {
public:
  explicit Sink(std::unique_ptr<format::OutputFile> file)
      : file_(std::move(file)) {
    buffer_.reserve(bufferSize);
  }

  [[nodiscard]] const std::optional<format::Error> &error() const {
    return error_;
  }

  // Everything to the disk.
  std::expected<void, format::Error> sync() {
    empty();
    if (error_) {
      return std::unexpected(*error_);
    }
    return file_->sync();
  }

  void flush() override { empty(); }

  // The writers go back to their header, never past the end.
  bool setPosition(juce::int64 position) override {
    empty();
    position_ = position;
    // After an error too: the writers take a stream that cannot go back for
    // a mistake in the program.
    return true;
  }

  juce::int64 getPosition() override { return position_; }

  bool write(const void *data, std::size_t size) override {
    const std::string_view bytes(static_cast<const char *>(data), size);
    if (position_ < end_) {
      // The header, once the sizes in it are known.
      if (!error_) {
        keep(file_->overwrite(static_cast<std::uint64_t>(position_), bytes));
      }
    } else {
      buffer_.append(bytes);
      if (buffer_.size() >= bufferSize) {
        empty();
      }
    }
    position_ += static_cast<juce::int64>(size);
    end_ = std::max(end_, position_);
    return !error_;
  }

private:
  static constexpr std::size_t bufferSize = 65'536;

  void empty() {
    if (!buffer_.empty()) {
      keep(file_->write(buffer_));
    }
    buffer_.clear();
  }

  void keep(std::expected<void, format::Error> result) {
    if (!result) {
      error_ = std::move(result.error());
    }
  }

  std::unique_ptr<format::OutputFile> file_;
  std::string buffer_;
  juce::int64 position_{0};
  juce::int64 end_{0};
  std::optional<format::Error> error_;
};

// The writer owns the stream it is given; this passes on to the sink, which
// outlives the writer to be asked for its error and synced.
class PassOn final : public juce::OutputStream {
public:
  explicit PassOn(Sink &sink) : sink_(&sink) {}
  void flush() override { sink_->flush(); }
  bool setPosition(juce::int64 position) override {
    return sink_->setPosition(position);
  }
  juce::int64 getPosition() override { return sink_->getPosition(); }
  bool write(const void *data, std::size_t size) override {
    return sink_->write(data, size);
  }

private:
  Sink *sink_;
};

format::Error cannotWrite(const std::filesystem::path &file,
                          std::string message) {
  return {
      .code = format::ErrorCode::Io,
      .where = file.string(),
      .message = std::move(message),
  };
}

std::unique_ptr<juce::AudioFormatWriter> writerFor(const ExportFormat &format,
                                                   Sink &sink) {
  juce::WavAudioFormat wav;
  juce::FlacAudioFormat flac;
  juce::AudioFormat *kind = &wav;
  if (format.type == ExportFileType::Flac) {
    kind = &flac;
  }
  auto stream = std::make_unique<PassOn>(sink);
  std::unique_ptr<juce::AudioFormatWriter> writer(
      kind->createWriterFor(stream.get(), format.sampleRate, channelCount,
                            format.bitDepth, {}, flacLevel));
  if (writer != nullptr) {
    // The writer has taken the stream over, which is JUCE's way.
    std::ignore = stream.release();
  }
  return writer;
}

class JuceExportFile final : public ExportFile {
public:
  JuceExportFile(format::FileSystem &files, std::filesystem::path target,
                 std::filesystem::path partial, const ExportFormat &format,
                 std::unique_ptr<format::OutputFile> file)
      : files_(&files), target_(std::move(target)),
        partial_(std::move(partial)), format_(format),
        sink_(std::make_unique<Sink>(std::move(file))),
        writer_(writerFor(format, *sink_)) {}

  ~JuceExportFile() override {
    writer_.reset();
    sink_.reset();
    if (!done_) {
      // Nobody is left to tell, and a next export takes it away.
      std::ignore = files_->removeFile(partial_);
    }
  }
  JuceExportFile(const JuceExportFile &) = delete;
  JuceExportFile &operator=(const JuceExportFile &) = delete;
  JuceExportFile(JuceExportFile &&) = delete;
  JuceExportFile &operator=(JuceExportFile &&) = delete;

  [[nodiscard]] bool opened() const { return writer_ != nullptr; }
  [[nodiscard]] const std::optional<format::Error> &error() const {
    return sink_->error();
  }

  std::expected<void, format::Error>
  write(std::span<const float> left, std::span<const float> right) override {
    if (left.size() != right.size()) {
      throw std::invalid_argument("ExportFile::write: channels of two lengths");
    }
    measure(left, right);
    const auto count = static_cast<int>(left.size());
    bool written = false;
    if (format_.bitDepth == 32) {
      const std::array<const float *, channelCount> pointers{
          left.data(),
          right.data(),
      };
      written = writer_->writeFromFloatArrays(
          pointers.data(), static_cast<int>(channelCount), count);
    } else {
      const std::array<const int *, channelCount + 1> pointers{
          dithered(left, 0),
          dithered(right, 1),
          nullptr,
      };
      // The writer changes neither the pointers nor what they point to.
      std::array<const int *, channelCount + 1> given = pointers;
      written = writer_->write(given.data(), count);
    }
    statistics_.frames += count;
    // The sink refuses what comes after an error, so the writer has failed.
    if (!written) {
      return std::unexpected(
          error().value_or(cannotWrite(target_, "writing failed")));
    }
    return {};
  }

  std::expected<ExportStatistics, format::Error> finish() override {
    // Completes the header.
    writer_.reset();
    if (auto synced = sink_->sync(); !synced) {
      return std::unexpected(std::move(synced.error()));
    }
    sink_.reset();
    if (auto moved = files_->rename(partial_, target_); !moved) {
      return std::unexpected(std::move(moved.error()));
    }
    done_ = true;
    // The file is whole and in place; that its name survives a power loss
    // too is worth asking for, and no reason to call the export failed.
    std::ignore = files_->syncDirectory(target_.parent_path());
    return statistics_;
  }

private:
  void measure(std::span<const float> left, std::span<const float> right) {
    for (const auto &[one, other] : std::views::zip(left, right)) {
      const double level = std::max(std::abs(static_cast<double>(one)),
                                    std::abs(static_cast<double>(other)));
      statistics_.peak = std::max(statistics_.peak, level);
      if (level > 1.0) {
        ++statistics_.framesOver;
      }
    }
  }

  // JUCE's writers take whole numbers in the high bits of 32.
  const int *dithered(std::span<const float> samples, int channel) {
    std::vector<int> &out = whole_.at(static_cast<std::size_t>(channel));
    out.clear();
    std::int64_t frame = statistics_.frames;
    const auto factor =
        static_cast<int>(1U << (32U - static_cast<unsigned>(format_.bitDepth)));
    for (const float sample : samples) {
      out.push_back(ditheredSample(sample, format_.bitDepth, frame, channel) *
                    factor);
      ++frame;
    }
    return out.data();
  }

  format::FileSystem *files_;
  std::filesystem::path target_;
  std::filesystem::path partial_;
  ExportFormat format_;
  std::unique_ptr<Sink> sink_;
  std::unique_ptr<juce::AudioFormatWriter> writer_;
  std::array<std::vector<int>, channelCount> whole_;
  ExportStatistics statistics_;
  bool done_{false};
};

// SplitMix64 (Steele, Lea and Flood, public-domain reference code by
// Sebastiano Vigna), used as a function of its counter.
std::uint64_t noiseBits(std::uint64_t counter) {
  std::uint64_t bits = (counter + 1) * 0x9E37'79B9'7F4A'7C15U;
  bits = (bits ^ (bits >> 30U)) * 0xBF58'476D'1CE4'E5B9U;
  bits = (bits ^ (bits >> 27U)) * 0x94D0'49BB'1331'11EBU;
  return bits ^ (bits >> 31U);
}

} // namespace

std::int32_t ditheredSample(float sample, int bitDepth, std::int64_t frame,
                            int channel) {
  if (std::isnan(sample)) {
    return 0;
  }
  const double scale = std::ldexp(1.0, bitDepth - 1);
  const std::uint64_t bits =
      noiseBits((static_cast<std::uint64_t>(frame) * channelCount) +
                static_cast<std::uint64_t>(channel));
  constexpr double step = 1.0 / 4'294'967'296.0;
  const double first = static_cast<double>(bits >> 32U) * step;
  const double second = static_cast<double>(bits & 0xFFFF'FFFFU) * step;
  // Between -1 and 1 steps of the format, most often near 0.
  const double noise = first - second;
  const double rounded =
      std::floor((static_cast<double>(sample) * scale) + noise + 0.5);
  return static_cast<std::int32_t>(std::clamp(rounded, -scale, scale - 1.0));
}

std::expected<std::unique_ptr<ExportFile>, format::Error>
ExportFile::create(format::FileSystem &files,
                   const std::filesystem::path &target,
                   const ExportFormat &format) {
  const bool whole = format.bitDepth == 16 || format.bitDepth == 24;
  if ((!whole &&
       (format.bitDepth != 32 || format.type != ExportFileType::Wav)) ||
      format.sampleRate <= 0) {
    throw std::invalid_argument("ExportFile::create: a format not offered");
  }
  if (const auto there = files.info(target);
      there && there->kind == format::FileKind::Directory) {
    return std::unexpected(cannotWrite(target, "it is a folder"));
  }
  auto partial = target;
  partial += ".lina-partial";
  // A file of that name is what an export that was cut short left behind.
  // Anything else is not ours to remove.
  if (const auto there = files.info(partial)) {
    if (there->kind != format::FileKind::Regular) {
      return std::unexpected(cannotWrite(partial, "it is in the way"));
    }
    if (auto removed = files.removeFile(partial); !removed) {
      return std::unexpected(std::move(removed.error()));
    }
  }
  auto created = files.createFile(partial, std::nullopt);
  if (!created) {
    return std::unexpected(std::move(created.error()));
  }
  auto file = std::make_unique<JuceExportFile>(files, target, partial, format,
                                               std::move(*created));
  if (!file->opened()) {
    return std::unexpected(
        cannotWrite(target, "this format cannot be written"));
  }
  return file;
}

} // namespace lina::media
