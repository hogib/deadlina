// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_reading.hpp"

#include <algorithm>
#include <system_error>

namespace lina::media::internal {

namespace {

juce::File juceFile(const std::filesystem::path &file) {
  return {juce::String(file.string())};
}

bool isUncompressed(const juce::AudioFormat &format) {
  return dynamic_cast<const juce::WavAudioFormat *>(&format) != nullptr ||
         dynamic_cast<const juce::AiffAudioFormat *>(&format) != nullptr;
}

ImportFailure failure(ImportProblem problem, const std::filesystem::path &file,
                      const char *what) {
  return {.problem = problem, .message = file.string() + ": " + what};
}

} // namespace

std::expected<OpenedAudio, ImportFailure>
openAudio(const std::filesystem::path &file) {
  std::error_code error;
  if (!std::filesystem::is_regular_file(file, error)) {
    return std::unexpected(
        failure(ImportProblem::NotFound, file, "there is no file here"));
  }
  juce::AudioFormatManager formats;
  formats.registerBasicFormats();
  // The format whose extension matches first, then every other: a file is
  // read for what it holds, not for what it is called.
  const juce::File source = juceFile(file);
  auto *first = formats.findFormatForFileExtension(source.getFileExtension());
  std::vector<juce::AudioFormat *> order;
  if (first != nullptr) {
    order.push_back(first);
  }
  for (auto *format : formats) {
    if (format != first) {
      order.push_back(format);
    }
  }
  for (auto *format : order) {
    // A stream that could not be opened gives no reader.
    auto stream = std::make_unique<juce::FileInputStream>(source);
    // On success the reader owns the stream; on failure it is left to us.
    std::unique_ptr<juce::AudioFormatReader> reader(
        format->createReaderFor(stream.get(), false));
    if (reader == nullptr) {
      continue;
    }
    std::ignore = stream.release();
    if (reader->lengthInSamples <= 0) {
      return std::unexpected(
          failure(ImportProblem::Empty, file, "the file holds no audio"));
    }
    return OpenedAudio{
        .reader = std::move(reader),
        .uncompressed = isUncompressed(*format),
    };
  }
  return std::unexpected(failure(ImportProblem::Unsupported, file,
                                 "this is not audio in a format LINA reads"));
}

std::expected<void, ImportFailure>
mapsWhole(const std::filesystem::path &file) {
  const juce::File source = juceFile(file);
  juce::WavAudioFormat wav;
  juce::AiffAudioFormat aiff;
  std::unique_ptr<juce::MemoryMappedAudioFormatReader> mapped(
      wav.createMemoryMappedReader(source));
  if (mapped == nullptr) {
    mapped.reset(aiff.createMemoryMappedReader(source));
  }
  // A mapping that failed covers nothing.
  if (mapped != nullptr) {
    std::ignore = mapped->mapEntireFile();
  }
  if (mapped == nullptr ||
      mapped->getMappedSection().getEnd() < mapped->lengthInSamples) {
    return std::unexpected(failure(ImportProblem::Corrupt, file,
                                   "the file is shorter than it says"));
  }
  return {};
}

std::optional<model::FileTempo>
fileTempo(const juce::StringPairArray &metadata) {
  const auto number = [&metadata](const char *key) {
    return metadata.getValue(key, {}).trim();
  };
  // Both chunks count beats in the meter's denominator; the file tempo
  // counts quarter notes. A count that is not a whole number of quarters is
  // not taken (a denominator of zero, which a chunk without a meter holds,
  // counts quarters).
  const auto quarters = [](std::int64_t beats, std::int64_t denominator) {
    if (beats <= 0 || denominator <= 0) {
      return std::max<std::int64_t>(beats, 0);
    }
    return (beats * 4) % denominator == 0 ? beats * 4 / denominator : 0;
  };
  model::FileTempo tempo;
  // The framework reads every field of a chunk that is there.
  if (metadata.containsKey(juce::WavAudioFormat::acidBeats)) {
    if (number(juce::WavAudioFormat::acidOneShot).getIntValue() != 0) {
      return std::nullopt;
    }
    tempo.beats = quarters(
        number(juce::WavAudioFormat::acidBeats).getLargeIntValue(),
        number(juce::WavAudioFormat::acidDenominator).getLargeIntValue());
    tempo.beatsPerMinute =
        number(juce::WavAudioFormat::acidTempo).getDoubleValue();
  } else if (metadata.containsKey(juce::AiffAudioFormat::appleBeats)) {
    if (number(juce::AiffAudioFormat::appleOneShot).getIntValue() != 0) {
      return std::nullopt;
    }
    tempo.beats = quarters(
        number(juce::AiffAudioFormat::appleBeats).getLargeIntValue(),
        number(juce::AiffAudioFormat::appleDenominator).getLargeIntValue());
  }
  if (!(tempo.beatsPerMinute > 0.0) || !std::isfinite(tempo.beatsPerMinute)) {
    tempo.beatsPerMinute = 0.0;
  }
  if (tempo.beats == 0 && tempo.beatsPerMinute == 0.0) {
    return std::nullopt;
  }
  return tempo;
}

} // namespace lina::media::internal
