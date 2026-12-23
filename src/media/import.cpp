// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/media/import.hpp"

#include "audio_reading.hpp"
#include "resampling.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace lina::media {

namespace {

static_assert(std::endian::native == std::endian::little,
              "converted files are written in the byte order of the machine");

// Frames decoded, converted and written in one piece.
constexpr int chunkFrames = 32'768;

ImportFailure diskFailure(const format::Error &error) {
  return {.problem = ImportProblem::Disk, .message = format::describe(error)};
}

void appendLittle(std::string &bytes, std::uint32_t value, int size) {
  for (int index = 0; index < size; ++index) {
    bytes.push_back(static_cast<char>(
        (value >> (8U * static_cast<unsigned>(index))) & 0xFFU));
  }
}

// The header of a WAV file of 32-bit floating-point samples.
std::string wavHeader(std::uint32_t channels, std::uint32_t sampleRate,
                      std::uint64_t dataBytes) {
  constexpr std::uint32_t floatingPoint = 3;
  constexpr std::uint32_t bytesPerSample = 4;
  std::string header;
  header.append("RIFF");
  appendLittle(header, static_cast<std::uint32_t>(dataBytes + 36), 4);
  header.append("WAVEfmt ");
  appendLittle(header, 16, 4);
  appendLittle(header, floatingPoint, 2);
  appendLittle(header, channels, 2);
  appendLittle(header, sampleRate, 4);
  appendLittle(header, sampleRate * channels * bytesPerSample, 4);
  appendLittle(header, channels * bytesPerSample, 2);
  appendLittle(header, bytesPerSample * 8, 2);
  header.append("data");
  appendLittle(header, static_cast<std::uint32_t>(dataBytes), 4);
  return header;
}

std::string asBytes(std::span<const float> samples) {
  std::string bytes(samples.size() * sizeof(float), '\0');
  std::memcpy(bytes.data(), samples.data(), bytes.size());
  return bytes;
}

// The temporary files of one conversion, removed when it goes.
class Scratch {
public:
  Scratch(format::FileSystem &fileSystem, std::filesystem::path folder)
      : fileSystem_(&fileSystem), folder_(std::move(folder)) {}
  Scratch(const Scratch &) = delete;
  Scratch &operator=(const Scratch &) = delete;
  Scratch(Scratch &&) = delete;
  Scratch &operator=(Scratch &&) = delete;
  ~Scratch() {
    for (const auto &file : files_) {
      std::ignore = fileSystem_->removeFile(file);
    }
    std::ignore = fileSystem_->removeDirectory(folder_);
  }

  std::expected<void, format::Error> create() {
    // One left behind by an import that was cut short.
    if (const auto names = fileSystem_->list(folder_); names.has_value()) {
      for (const std::string &name : *names) {
        std::ignore = fileSystem_->removeFile(folder_ / name);
      }
    }
    return fileSystem_->createDirectory(folder_);
  }

  std::filesystem::path file(const std::string &name) {
    files_.push_back(folder_ / name);
    return files_.back();
  }

private:
  format::FileSystem *fileSystem_;
  std::filesystem::path folder_;
  std::vector<std::filesystem::path> files_;
};

// Decodes the whole file, converting its rate when asked, into a file of
// interleaved samples. Returns how many frames it wrote.
std::expected<std::int64_t, ImportFailure>
decodeInto(juce::AudioFormatReader &reader, std::uint32_t projectSampleRate,
           format::OutputFile &out) {
  const auto channels = static_cast<int>(reader.numChannels);
  const auto sourceRate =
      static_cast<std::uint32_t>(std::lround(reader.sampleRate));
  std::optional<internal::Resampler> resampler;
  if (sourceRate != projectSampleRate) {
    resampler.emplace(channels, static_cast<double>(projectSampleRate) /
                                    static_cast<double>(sourceRate));
  }
  std::vector<float> interleaved;
  std::vector<float> converted;
  std::int64_t written = 0;
  std::optional<format::Error> failed;
  // False once a write has failed.
  const auto emit = [&](std::span<const float> frames) {
    if (auto wrote = out.write(asBytes(frames)); !wrote.has_value()) {
      failed = wrote.error();
      return false;
    }
    written += static_cast<std::int64_t>(frames.size()) / channels;
    return true;
  };

  internal::readAll(reader, [&](const std::vector<std::vector<float>> &planes,
                                int count, bool last) {
    interleaved.resize(static_cast<std::size_t>(count) *
                       static_cast<std::size_t>(channels));
    for (int frame = 0; frame < count; ++frame) {
      for (int channel = 0; channel < channels; ++channel) {
        interleaved.at((static_cast<std::size_t>(frame) *
                        static_cast<std::size_t>(channels)) +
                       static_cast<std::size_t>(channel)) =
            planes.at(static_cast<std::size_t>(channel))
                .at(static_cast<std::size_t>(frame));
      }
    }
    // The converter's tail comes with the last piece.
    if (resampler.has_value()) {
      resampler->process(interleaved, last, converted);
    }
    return emit(resampler.has_value() ? converted : interleaved);
  });
  if (failed.has_value()) {
    return std::unexpected(diskFailure(*failed));
  }
  return written;
}

// Writes the WAV file: the header, then exactly `frames` frames of the raw
// file, padded with silence where it holds fewer.
std::expected<void, ImportFailure>
writeWav(format::FileSystem &fileSystem, const std::filesystem::path &raw,
         const std::filesystem::path &wav, std::uint32_t channels,
         std::uint32_t sampleRate, std::int64_t frames) {
  const std::uint64_t dataBytes =
      static_cast<std::uint64_t>(frames) * channels * sizeof(float);
  auto out = fileSystem.createFile(wav, std::nullopt);
  if (!out.has_value()) {
    return std::unexpected(diskFailure(out.error()));
  }
  if (auto wrote = (*out)->write(wavHeader(channels, sampleRate, dataBytes));
      !wrote.has_value()) {
    return std::unexpected(diskFailure(wrote.error()));
  }
  auto in = fileSystem.openForReading(raw, format::Links::Refuse);
  if (!in.has_value()) {
    return std::unexpected(diskFailure(in.error()));
  }
  std::vector<char> buffer(static_cast<std::size_t>(chunkFrames) * channels *
                           sizeof(float));
  std::uint64_t left = dataBytes;
  while (left > 0) {
    const auto want =
        static_cast<std::size_t>(std::min<std::uint64_t>(left, buffer.size()));
    auto got = (*in)->read(std::span(buffer).first(want));
    if (!got.has_value()) {
      return std::unexpected(diskFailure(got.error()));
    }
    // Past the end of what was decoded: silence.
    std::fill(buffer.begin() + static_cast<std::ptrdiff_t>(*got),
              buffer.begin() + static_cast<std::ptrdiff_t>(want), char{0});
    if (auto wrote = (*out)->write({buffer.data(), want}); !wrote.has_value()) {
      return std::unexpected(diskFailure(wrote.error()));
    }
    left -= want;
  }
  return {};
}

} // namespace

std::expected<ImportedAudio, ImportFailure>
importAudio(format::ProjectFolder &folder, const std::filesystem::path &source,
            std::uint32_t projectSampleRate) {
  auto opened = internal::openAudio(source);
  if (!opened.has_value()) {
    return std::unexpected(opened.error());
  }
  juce::AudioFormatReader &reader = *opened->reader;
  const auto sourceRate =
      static_cast<std::uint32_t>(std::lround(reader.sampleRate));
  const std::uint32_t channels = reader.numChannels;
  const std::string name = source.stem().string();
  // What the import put into the project, once it is there.
  const auto described = [&](format::ImportedMedia media, std::int64_t frames,
                             bool converted) {
    ImportedAudio result;
    result.media = std::move(media);
    result.sampleRate = projectSampleRate;
    result.frames = frames;
    result.channels = channels;
    result.sourceSampleRate = sourceRate;
    result.sourceFormat = reader.getFormatName().toStdString();
    result.converted = converted;
    result.fileTempo = internal::fileTempo(reader.metadataValues);
    result.name = name;
    return result;
  };

  if (opened->uncompressed && sourceRate == projectSampleRate) {
    if (auto whole = internal::mapsWhole(source); !whole.has_value()) {
      return std::unexpected(whole.error());
    }
    auto copied = folder.importMedia(source);
    if (!copied.has_value()) {
      return std::unexpected(diskFailure(copied.error()));
    }
    return described(std::move(*copied), reader.lengthInSamples, false);
  }

  // Converted: frames at the project's rate, to the nearest frame.
  const double ratio =
      static_cast<double>(projectSampleRate) / static_cast<double>(sourceRate);
  const auto frames = static_cast<std::int64_t>(
      std::llround(static_cast<double>(reader.lengthInSamples) * ratio));
  if (static_cast<double>(frames) * channels * sizeof(float) >
      static_cast<double>(maxConvertedBytes)) {
    return std::unexpected(ImportFailure{
        .problem = ImportProblem::TooLarge,
        .message = source.string() + ": the converted file would exceed 4 GiB",
    });
  }
  if (sourceRate != projectSampleRate &&
      channels >
          static_cast<std::uint32_t>(internal::Resampler::mostChannels)) {
    return std::unexpected(ImportFailure{
        .problem = ImportProblem::Unsupported,
        .message = source.string() + ": " + std::to_string(channels) +
                   " channels, and LINA converts the sample rate of at most " +
                   std::to_string(internal::Resampler::mostChannels),
    });
  }
  // An uncompressed file cut short is refused at any rate, rather than
  // converted with silence where its frames are missing.
  if (opened->uncompressed) {
    if (auto whole = internal::mapsWhole(source); !whole.has_value()) {
      return std::unexpected(whole.error());
    }
  }
  format::FileSystem &fileSystem = folder.fileSystem();
  Scratch scratch(fileSystem, folder.cacheFolder() / "import.tmp");
  if (auto made = scratch.create(); !made.has_value()) {
    return std::unexpected(diskFailure(made.error()));
  }
  const std::filesystem::path raw = scratch.file("samples.raw");
  {
    auto out = fileSystem.createFile(raw, std::nullopt);
    if (!out.has_value()) {
      return std::unexpected(diskFailure(out.error()));
    }
    auto decoded = decodeInto(reader, projectSampleRate, **out);
    if (!decoded.has_value()) {
      return std::unexpected(decoded.error());
    }
  }
  const std::filesystem::path wav = scratch.file(name + ".wav");
  if (auto wrote =
          writeWav(fileSystem, raw, wav, channels, projectSampleRate, frames);
      !wrote.has_value()) {
    return std::unexpected(wrote.error());
  }
  auto stored = folder.importMedia(wav);
  if (!stored.has_value()) {
    return std::unexpected(diskFailure(stored.error()));
  }
  return described(std::move(*stored), frames, true);
}

} // namespace lina::media
