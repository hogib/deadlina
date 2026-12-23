// SPDX-License-Identifier: GPL-3.0-or-later
//
// Test support for the media tier: audio files written and read with the
// engine's framework, signals computed from formulas, and a sine fit.
#ifndef LINA_TESTS_MEDIA_MEDIA_SUPPORT_HPP
#define LINA_TESTS_MEDIA_MEDIA_SUPPORT_HPP

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <numbers>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace lina::media::testing {

struct Audio {
  double sampleRate{48'000.0};
  std::vector<std::vector<float>> channels;

  [[nodiscard]] std::size_t frames() const {
    return channels.empty() ? 0 : channels.front().size();
  }
};

inline Audio sine(double sampleRate, std::size_t frames, double frequency,
                  float amplitude, std::size_t channels = 2) {
  Audio audio{.sampleRate = sampleRate, .channels = {}};
  audio.channels.assign(channels, std::vector<float>(frames));
  for (auto &channel : audio.channels) {
    for (std::size_t frame = 0; frame < frames; ++frame) {
      channel.at(frame) =
          amplitude *
          static_cast<float>(std::sin(2.0 * std::numbers::pi * frequency *
                                      static_cast<double>(frame) / sampleRate));
    }
  }
  return audio;
}

// Seeded noise, quantised to 16 bits so that it survives any integer format.
inline Audio noise(double sampleRate, std::size_t frames, unsigned seed,
                   std::size_t channels = 2) {
  std::mt19937 random(seed);
  Audio audio{.sampleRate = sampleRate, .channels = {}};
  audio.channels.assign(channels, std::vector<float>(frames));
  for (auto &channel : audio.channels) {
    for (float &sample : channel) {
      sample =
          static_cast<float>(static_cast<int>(random() % 30'001) - 15'000) /
          32'768.0F;
    }
  }
  return audio;
}

inline void writeWith(juce::AudioFormat &format,
                      const std::filesystem::path &file, const Audio &audio,
                      int bits,
                      const std::map<std::string, std::string> &metadata = {}) {
  std::filesystem::remove(file);
  juce::StringPairArray values;
  for (const auto &[key, value] : metadata) {
    values.set(key, value);
  }
  auto stream = std::make_unique<juce::FileOutputStream>(
      juce::File(juce::String(file.string())));
  std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(
      stream.get(), audio.sampleRate,
      static_cast<unsigned>(audio.channels.size()), bits, values, 0));
  if (writer == nullptr) {
    throw std::runtime_error("cannot write " + file.string());
  }
  std::ignore = stream.release();
  std::vector<const float *> pointers;
  pointers.reserve(audio.channels.size());
  for (const auto &channel : audio.channels) {
    pointers.push_back(channel.data());
  }
  writer->writeFromFloatArrays(pointers.data(),
                               static_cast<int>(pointers.size()),
                               static_cast<int>(audio.frames()));
}

inline void writeWav(const std::filesystem::path &file, const Audio &audio,
                     int bits = 24,
                     const std::map<std::string, std::string> &metadata = {}) {
  juce::WavAudioFormat format;
  writeWith(format, file, audio, bits, metadata);
}

inline void writeAiff(const std::filesystem::path &file, const Audio &audio,
                      int bits = 24) {
  juce::AiffAudioFormat format;
  writeWith(format, file, audio, bits);
}

// Reads any format the framework knows; throws when it cannot.
inline Audio readAudio(const std::filesystem::path &file) {
  juce::AudioFormatManager formats;
  formats.registerBasicFormats();
  std::unique_ptr<juce::AudioFormatReader> reader(
      formats.createReaderFor(juce::File(juce::String(file.string()))));
  if (reader == nullptr) {
    throw std::runtime_error("cannot read " + file.string());
  }
  Audio audio{.sampleRate = reader->sampleRate, .channels = {}};
  audio.channels.assign(
      reader->numChannels,
      std::vector<float>(static_cast<std::size_t>(reader->lengthInSamples)));
  std::vector<float *> pointers;
  pointers.reserve(audio.channels.size());
  for (auto &channel : audio.channels) {
    pointers.push_back(channel.data());
  }
  reader->read(pointers.data(), static_cast<int>(pointers.size()), 0,
               static_cast<int>(reader->lengthInSamples));
  return audio;
}

struct SineFit {
  double amplitude{0.0};
  // What is left after the fitted sine is taken away, in decibels relative
  // to it.
  double residualDb{0.0};
  // The fitted sine's phase as a delay, in frames.
  double delayFrames{0.0};
};

// Least squares fit of a * sin + b * cos at `frequency` over `count` frames
// from `from`, with phase counted from frame 0.
inline SineFit fitSine(std::span<const float> played, std::size_t from,
                       std::size_t count, double sampleRate, double frequency) {
  double ss = 0.0;
  double cc = 0.0;
  double sc = 0.0;
  double xs = 0.0;
  double xc = 0.0;
  const auto angle = [&](std::size_t frame) {
    return 2.0 * std::numbers::pi * frequency * static_cast<double>(frame) /
           sampleRate;
  };
  for (std::size_t frame = from; frame < from + count; ++frame) {
    const double s = std::sin(angle(frame));
    const double c = std::cos(angle(frame));
    const double x = played.subspan(frame).front();
    ss += s * s;
    cc += c * c;
    sc += s * c;
    xs += x * s;
    xc += x * c;
  }
  const double determinant = (ss * cc) - (sc * sc);
  const double a = ((xs * cc) - (xc * sc)) / determinant;
  const double b = ((xc * ss) - (xs * sc)) / determinant;
  double residual = 0.0;
  for (std::size_t frame = from; frame < from + count; ++frame) {
    const double error =
        played.subspan(frame).front() -
        ((a * std::sin(angle(frame))) + (b * std::cos(angle(frame))));
    residual += error * error;
  }
  const double power = ((a * a) + (b * b)) / 2.0;
  return {
      .amplitude = std::sqrt((a * a) + (b * b)),
      .residualDb =
          10.0 *
          std::log10(((residual / static_cast<double>(count)) + 1e-30) / power),
      .delayFrames =
          -std::atan2(b, a) * sampleRate / (2.0 * std::numbers::pi * frequency),
  };
}

} // namespace lina::media::testing

#endif // LINA_TESTS_MEDIA_MEDIA_SUPPORT_HPP
