// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/media/analysis.hpp"

#include "audio_reading.hpp"
#include "beat_lag.hpp"
#include "soundtouch_bpm.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <utility>

namespace lina::media {

namespace {

static_assert(std::endian::native == std::endian::little,
              "cached overviews are written in the byte order of the machine");

constexpr std::string_view overviewMagic = "LINA-OVERVIEW-1\n";
constexpr std::string_view tempoMagic = "lina-tempo 1\n";
// The fastest tempo the detector gives (MAX_BPM_VALID in BPMDetect.h).
constexpr double fastestBpm = 190.0;

/// SoundTouch's beat detector, asked for its correlation rather than for
/// its estimate (beat_lag.hpp says why).
class Correlation : public tracktion::soundtouch::BPMDetect {
public:
  using BPMDetect::BPMDetect;

  /// Beats per minute, from the lag the correlation peaks at; nothing when
  /// it has no peak, or one outside the detector's range.
  [[nodiscard]] std::optional<double> beatsPerMinute() {
    removeBias();
    const auto lag = internal::beatLag(
        std::span<const float>(xcorr, static_cast<std::size_t>(windowLen)),
        static_cast<std::size_t>(windowStart));
    if (!lag.has_value()) {
      return std::nullopt;
    }
    const double bpm =
        60.0 * static_cast<double>(sampleRate) / decimateBy / *lag;
    // The window holds lags from MAX_BPM_RANGE down to MIN_BPM: only the
    // fast end is narrower.
    if (bpm > fastestBpm) {
      return std::nullopt;
    }
    return bpm;
  }
};

template <class Value> void appendRaw(std::string &bytes, Value value) {
  const auto raw = std::bit_cast<std::array<char, sizeof(Value)>>(value);
  bytes.append(raw.data(), raw.size());
}

template <class Value> bool takeRaw(std::string_view &bytes, Value &value) {
  if (bytes.size() < sizeof(Value)) {
    return false;
  }
  std::array<char, sizeof(Value)> raw{};
  bytes.copy(raw.data(), sizeof(Value));
  value = std::bit_cast<Value>(raw);
  bytes.remove_prefix(sizeof(Value));
  return true;
}

} // namespace

std::expected<Overview, ImportFailure>
computeOverview(const std::filesystem::path &file,
                std::uint32_t framesPerPeak) {
  auto opened = internal::openAudio(file);
  if (!opened.has_value()) {
    return std::unexpected(opened.error());
  }
  const std::uint32_t step = std::max<std::uint32_t>(framesPerPeak, 1);
  Overview overview;
  overview.framesPerPeak = step;
  overview.frames = opened->reader->lengthInSamples;
  overview.channels.resize(opened->reader->numChannels);
  // Frames gathered into the peak that is being built.
  std::uint32_t inPeak = 0;
  internal::readAll(
      *opened->reader, [&](const std::vector<std::vector<float>> &planes,
                           int count, bool /*last*/) {
        for (int frame = 0; frame < count; ++frame) {
          for (std::size_t channel = 0; channel < planes.size(); ++channel) {
            const float sample =
                planes.at(channel).at(static_cast<std::size_t>(frame));
            auto &peaks = overview.channels.at(channel);
            if (inPeak == 0) {
              peaks.push_back({.low = sample, .high = sample});
            } else {
              peaks.back().low = std::min(peaks.back().low, sample);
              peaks.back().high = std::max(peaks.back().high, sample);
            }
          }
          inPeak = inPeak + 1 == step ? 0 : inPeak + 1;
        }
        return true;
      });
  return overview;
}

std::string encodeOverview(const Overview &overview) {
  std::string bytes(overviewMagic);
  appendRaw(bytes, overview.framesPerPeak);
  appendRaw(bytes, overview.frames);
  appendRaw(bytes, static_cast<std::uint32_t>(overview.channels.size()));
  const std::uint64_t peaks =
      overview.channels.empty() ? 0 : overview.channels.front().size();
  appendRaw(bytes, peaks);
  for (const auto &channel : overview.channels) {
    for (const Peak &peak : channel) {
      appendRaw(bytes, peak.low);
      appendRaw(bytes, peak.high);
    }
  }
  return bytes;
}

std::optional<Overview> decodeOverview(std::string_view bytes) {
  if (!bytes.starts_with(overviewMagic)) {
    return std::nullopt;
  }
  bytes.remove_prefix(overviewMagic.size());
  Overview overview;
  std::uint32_t channels = 0;
  std::uint64_t peaks = 0;
  if (!takeRaw(bytes, overview.framesPerPeak) ||
      !takeRaw(bytes, overview.frames) || !takeRaw(bytes, channels) ||
      !takeRaw(bytes, peaks) || overview.framesPerPeak == 0 ||
      overview.frames < 0) {
    return std::nullopt;
  }
  const std::uint64_t expected = (static_cast<std::uint64_t>(overview.frames) +
                                  overview.framesPerPeak - 1) /
                                 overview.framesPerPeak;
  constexpr std::uint64_t peakBytes = 2 * sizeof(float);
  if (peaks != expected ||
      bytes.size() !=
          static_cast<std::uint64_t>(channels) * peaks * peakBytes) {
    return std::nullopt;
  }
  overview.channels.assign(channels, std::vector<Peak>(peaks));
  for (auto &channel : overview.channels) {
    for (Peak &peak : channel) {
      takeRaw(bytes, peak.low);
      takeRaw(bytes, peak.high);
    }
  }
  return overview;
}

std::expected<std::optional<double>, ImportFailure>
estimateTempo(const std::filesystem::path &file) {
  auto opened = internal::openAudio(file);
  if (!opened.has_value()) {
    return std::unexpected(opened.error());
  }
  Correlation detector(
      1, static_cast<int>(std::lround(opened->reader->sampleRate)));
  std::vector<float> mono(static_cast<std::size_t>(internal::pieceFrames));
  internal::readAll(
      *opened->reader, [&](const std::vector<std::vector<float>> &planes,
                           int count, bool /*last*/) {
        const auto scale = 1.0F / static_cast<float>(planes.size());
        for (int frame = 0; frame < count; ++frame) {
          float sum = 0.0F;
          for (const auto &plane : planes) {
            sum += plane.at(static_cast<std::size_t>(frame));
          }
          mono.at(static_cast<std::size_t>(frame)) = sum * scale;
        }
        detector.inputSamples(mono.data(), count);
        return true;
      });
  return detector.beatsPerMinute();
}

std::string encodeTempo(std::optional<double> estimate) {
  std::string bytes(tempoMagic);
  if (!estimate.has_value()) {
    bytes.append("none\n");
    return bytes;
  }
  std::array<char, 64> text{};
  // Shortest form that reads back as the same double.
  const auto written = std::to_chars(text.begin(), text.end(), *estimate);
  bytes.append(text.data(), written.ptr);
  bytes.push_back('\n');
  return bytes;
}

std::optional<std::optional<double>> decodeTempo(std::string_view bytes) {
  if (bytes.size() <= tempoMagic.size() || !bytes.starts_with(tempoMagic) ||
      !bytes.ends_with('\n')) {
    return std::nullopt;
  }
  bytes.remove_prefix(tempoMagic.size());
  bytes.remove_suffix(1);
  if (bytes == "none") {
    return std::optional<double>{};
  }
  double value = 0.0;
  const auto parsed = std::from_chars(bytes.begin(), bytes.end(), value);
  if (parsed.ec != std::errc{} || parsed.ptr != bytes.end() || !(value > 0.0) ||
      !std::isfinite(value)) {
    return std::nullopt;
  }
  return std::optional<double>{value};
}

AnalysisCache::AnalysisCache(format::FileSystem &fileSystem,
                             std::filesystem::path folder)
    : fileSystem_(&fileSystem), folder_(std::move(folder)) {}

std::filesystem::path AnalysisCache::path(const std::string &hash,
                                          const std::string &kind) const {
  return folder_ / (hash + "." + kind);
}

std::optional<std::string> AnalysisCache::load(const std::string &hash,
                                               const std::string &kind) const {
  auto in =
      fileSystem_->openForReading(path(hash, kind), format::Links::Refuse);
  if (!in.has_value()) {
    return std::nullopt;
  }
  std::string bytes;
  std::array<char, 65'536> buffer{};
  for (;;) {
    auto got = (*in)->read(buffer);
    if (!got.has_value()) {
      return std::nullopt;
    }
    if (*got == 0) {
      return bytes;
    }
    bytes.append(buffer.data(), *got);
  }
}

std::expected<void, format::Error>
AnalysisCache::store(const std::string &hash, const std::string &kind,
                     std::string_view bytes) const {
  if (auto made = fileSystem_->createDirectory(folder_); !made.has_value()) {
    return std::unexpected(made.error());
  }
  const std::filesystem::path target = path(hash, kind);
  std::filesystem::path temporary = target;
  temporary += ".tmp";
  // One left behind by a store that was cut short.
  std::ignore = fileSystem_->removeFile(temporary);
  auto out = fileSystem_->createFile(temporary, std::nullopt);
  if (!out.has_value()) {
    return std::unexpected(out.error());
  }
  auto written = (*out)->write(bytes);
  out->reset();
  if (written.has_value()) {
    written = fileSystem_->rename(temporary, target);
  }
  if (!written.has_value()) {
    std::ignore = fileSystem_->removeFile(temporary);
  }
  return written;
}

} // namespace lina::media
