// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/media_file.hpp"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <array>
#include <system_error>

namespace lina::engine::internal {

namespace {

/// The smallest page of memory the system maps; touching one frame in every
/// such stretch loads every page.
constexpr std::int64_t pageBytes = 4'096;

bool isUncompressed(const juce::AudioFormat &format) {
  return dynamic_cast<const juce::WavAudioFormat *>(&format) != nullptr ||
         dynamic_cast<const juce::AiffAudioFormat *>(&format) != nullptr;
}

} // namespace

std::expected<std::shared_ptr<const MediaFile>, MediaFile::Refusal>
MediaFile::open(const std::filesystem::path &file) {
  std::error_code error;
  if (!std::filesystem::is_regular_file(file, error)) {
    return std::unexpected(Refusal{.problem = MediaProblem::Missing});
  }
  const juce::File source(juce::String(file.string()));
  juce::AudioFormatManager formats;
  formats.registerBasicFormats();
  std::unique_ptr<juce::AudioFormatReader> reader(
      formats.createReaderFor(source));
  if (reader == nullptr || reader->lengthInSamples <= 0) {
    return std::unexpected(Refusal{.problem = MediaProblem::Unreadable});
  }
  const double rate = reader->sampleRate;
  for (auto *format : formats) {
    if (!isUncompressed(*format)) {
      continue;
    }
    std::unique_ptr<juce::MemoryMappedAudioFormatReader> mapped(
        format->createMemoryMappedReader(source));
    if (mapped == nullptr) {
      continue;
    }
    // A mapping that failed covers nothing.
    std::ignore = mapped->mapEntireFile();
    if (mapped->getMappedSection().getEnd() < mapped->lengthInSamples) {
      return std::unexpected(
          Refusal{.problem = MediaProblem::Unreadable, .sampleRate = 0.0});
    }
    return std::make_shared<const MediaFile>(std::move(mapped), file);
  }
  return std::unexpected(
      Refusal{.problem = MediaProblem::UnsupportedFormat, .sampleRate = rate});
}

MediaFile::MediaFile(
    std::unique_ptr<juce::MemoryMappedAudioFormatReader> reader,
    std::filesystem::path path)
    : reader_(std::move(reader)), frames_(reader_->lengthInSamples),
      sampleRate_(reader_->sampleRate),
      channels_(static_cast<int>(reader_->numChannels)),
      path_(std::move(path)) {
  const std::int64_t bytesPerFrame = std::max<std::int64_t>(
      std::int64_t{reader_->bitsPerSample} / 8 * channels_, 1);
  framesPerPage_ = std::max<std::int64_t>(pageBytes / bytesPerFrame, 1);
}

MediaFile::~MediaFile() = default;

void MediaFile::read(std::int64_t start, std::span<float> left,
                     std::span<float> right) const noexcept
    [[clang::nonblocking]] {
  const auto count = static_cast<std::int64_t>(left.size());
  std::ranges::fill(left, 0.0F);
  std::ranges::fill(right, 0.0F);
  const std::int64_t from = std::max<std::int64_t>(start, 0);
  const std::int64_t to = std::min(start + count, frames_);
  if (from >= to) {
    return;
  }
  const auto offset = static_cast<std::size_t>(from - start);
  const auto length = static_cast<int>(to - from);
  std::array<float *, 2> planes{
      left.subspan(offset).data(),
      right.subspan(offset).data(),
  };
  const int wanted = std::min(channels_, 2);
  // Reading is stateless in the mapped readers: several threads may read.
  reader_->read(planes.data(), wanted, from, length);
  if (channels_ == 1) {
    std::copy_n(left.begin() + static_cast<std::ptrdiff_t>(offset), length,
                right.begin() + static_cast<std::ptrdiff_t>(offset));
  }
}

std::int64_t MediaFile::prefault(const std::stop_token &stop) const {
  std::array<float, 1> left{};
  std::array<float, 1> right{};
  std::int64_t reads = 0;
  for (std::int64_t frame = 0; frame < frames_; frame += framesPerPage_) {
    if (stop.stop_requested()) {
      return reads;
    }
    read(frame, left, right);
    ++reads;
  }
  // The last frame, whose page the steps may have stepped over. A file has
  // one at least.
  read(frames_ - 1, left, right);
  return reads + 1;
}

} // namespace lina::engine::internal
