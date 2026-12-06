// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/bridge/engine_playback.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

namespace lina::bridge {

namespace {

// 128-bit integers are a compiler extension that both supported compilers
// have; the keyword silences the pedantic warning about it. A tick count
// (up to 2^53) times a rate does not fit 64 bits.
__extension__ using Wide = __int128;

/// floor(numerator / denominator + 1/2) for a numerator that is not
/// negative and a positive denominator: ticks, frames and elapsed time are
/// never negative here.
Wide roundedQuotient(Wide numerator, Wide denominator) {
  return ((2 * numerator) + denominator) / (2 * denominator);
}

constexpr std::int64_t secondsPerMinute = 60;
/// Tempo is stored in hundredths of a beat per minute.
constexpr std::int64_t tempoScale = 100;

/// Above any rate a sound device runs at, and small enough for the tick
/// arithmetic.
constexpr double maxSampleRate = 1.0e7;

std::int64_t wholeSampleRate(double rate) {
  if (!(rate > 0.0) || std::floor(rate) != rate || rate > maxSampleRate) {
    throw std::invalid_argument(
        "EnginePlayback needs a whole-number sample rate");
  }
  return static_cast<std::int64_t>(rate);
}

} // namespace

std::int64_t frameOfTick(model::TickPosition position, model::Tempo tempo,
                         std::int64_t sampleRate) {
  // frames = ticks / ticksPerQuarter * 60 / bpm * rate
  const Wide numerator =
      Wide{position.ticks} * secondsPerMinute * tempoScale * Wide{sampleRate};
  const Wide denominator = Wide{tempo.hundredths()} * model::ticksPerQuarter;
  return static_cast<std::int64_t>(roundedQuotient(numerator, denominator));
}

model::TickPosition tickOfFrame(std::int64_t frame, model::Tempo tempo,
                                std::int64_t sampleRate) {
  const Wide numerator =
      Wide{frame} * tempo.hundredths() * model::ticksPerQuarter;
  const Wide denominator = Wide{sampleRate} * secondsPerMinute * tempoScale;
  return {static_cast<std::int64_t>(roundedQuotient(numerator, denominator))};
}

EnginePlayback::EnginePlayback(engine::Engine &engine, QObject *parent)
    : QObject(parent), engine_(&engine) {
  timer_.setInterval(paceInterval);
  connect(&timer_, &QTimer::timeout, this, [this] {
    if (engine_->hasManualDevice()) {
      pace();
    } else {
      watch();
    }
  });
}

EnginePlayback::~EnginePlayback() { closeOutput(); }

void EnginePlayback::openSilentOutput(const engine::StreamFormat &format,
                                      Clock clock) {
  const std::int64_t rate = wholeSampleRate(format.sampleRate);
  if (!clock) {
    throw std::invalid_argument("EnginePlayback needs a clock");
  }
  stop();
  engine_->openManualDevice(format);
  sampleRate_ = rate;
  clock_ = std::move(clock);
}

std::expected<engine::SystemDevice, std::string>
EnginePlayback::openSystemOutput(const engine::SystemDeviceRequest &request,
                                 Clock clock) {
  if (!clock) {
    throw std::invalid_argument("EnginePlayback needs a clock");
  }
  stop();
  // A request the engine refuses throws before anything is closed, and the
  // output that was open stays as it was.
  auto opened = engine_->openSystemDevice(request);
  clock_ = nullptr;
  sampleRate_ = 0;
  loss_.reset();
  failureTold_ = false;
  if (!opened) {
    return opened;
  }
  const double rate = opened->format.sampleRate;
  if (std::floor(rate) != rate || rate > maxSampleRate) {
    engine_->closeSystemDevice();
    return std::unexpected("the sound device \"" + opened->name +
                           "\" runs at " + std::to_string(rate) +
                           " Hz, which is not a whole number of frames a "
                           "second");
  }
  sampleRate_ = static_cast<std::int64_t>(rate);
  clock_ = std::move(clock);
  return opened;
}

void EnginePlayback::closeOutput() {
  if (!hasOutput()) {
    return;
  }
  stop();
  engine_->closeManualDevice();
  engine_->closeSystemDevice();
  clock_ = nullptr;
  sampleRate_ = 0;
}

void EnginePlayback::advance(std::int64_t frames) {
  if (frames <= 0 || !engine_->isPlaying() || !engine_->hasManualDevice()) {
    return;
  }
  // The audio goes nowhere: see the header.
  static_cast<void>(engine_->process(frames));
}

void EnginePlayback::setProject(const model::Project &project,
                                const std::filesystem::path &mediaFolder) {
  engine_->setProject(project, mediaFolder);
}

void EnginePlayback::applyChanges(const model::Project &project,
                                  const model::ChangeSet &changes) {
  engine_->applyChanges(project, changes);
}

bool EnginePlayback::hasOutput() const {
  return engine_->hasManualDevice() || engine_->systemDevice().has_value();
}

void EnginePlayback::play(const model::Project &project,
                          model::TickPosition from) {
  if (!hasOutput()) {
    throw std::logic_error("EnginePlayback::play needs an output");
  }
  engine_->play(frameOfTick(from, project.tempo, sampleRate_));
  paceBase_ = clock_();
  paced_ = 0;
  watchedBlocks_ = engine_->playhead().blocks;
  watchedSince_ = paceBase_;
  timer_.start();
}

void EnginePlayback::stop() {
  timer_.stop();
  // Also when the engine says it is not playing because its device failed:
  // the transport underneath is stopped all the same.
  if (hasOutput()) {
    engine_->stop();
  }
}

PlaybackState EnginePlayback::state(const model::Project &project) const {
  const engine::Playhead head = engine_->playhead();
  if (!head.playing) {
    return {};
  }
  return {
      .playing = true,
      .position = tickOfFrame(head.audibleFrame, project.tempo, sampleRate_),
  };
}

void EnginePlayback::pace() {
  const std::chrono::nanoseconds now = clock_();
  const std::int64_t elapsed = std::max<std::int64_t>(
      0, std::chrono::duration_cast<std::chrono::nanoseconds>(now - paceBase_)
             .count());
  const auto due = static_cast<std::int64_t>(
      roundedQuotient(Wide{elapsed} * sampleRate_, Wide{1'000'000'000}));
  const std::int64_t behind = due - paced_;
  const std::int64_t limit = sampleRate_ / 4;
  const std::int64_t frames = std::min(behind, limit);
  advance(frames);
  paced_ += frames;
  if (behind > limit) {
    paceBase_ = now;
    paced_ = 0;
  }
}

void EnginePlayback::watch() {
  if (engine_->systemDeviceFailure()) {
    noteFailure();
    stop();
    return;
  }
  const std::chrono::nanoseconds now = clock_();
  const std::uint64_t blocks = engine_->playhead().blocks;
  if (blocks != watchedBlocks_) {
    watchedBlocks_ = blocks;
    watchedSince_ = now;
    return;
  }
  if (now - watchedSince_ >= stallLimit) {
    loss_ = "the sound device \"" +
            engine_->systemDevice().value_or(engine::SystemDevice{}).name +
            "\" stopped running";
    stop();
  }
}

bool EnginePlayback::noteFailure() {
  auto failure = engine_->systemDeviceFailure();
  if (!failure || failureTold_) {
    return false;
  }
  failureTold_ = true;
  loss_ = std::move(failure);
  return true;
}

std::optional<std::string> EnginePlayback::takeOutputLoss() {
  noteFailure();
  return std::exchange(loss_, std::nullopt);
}

} // namespace lina::bridge
