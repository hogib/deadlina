// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/export_controller.hpp"

#include "lina/bridge/engine_playback.hpp"
#include "lina/ui/automation_controller.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/units.hpp"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>
#include <exception>
#include <utility>

namespace lina::ui {

namespace {

/// One block of the engine's: the least that can be rendered at once, so
/// that a slice is over soon after its time also in a project that is slow
/// to render.
constexpr std::int64_t pieceFrames = bridge::EnginePlayback::exportBlockSize;

/// How often a finishing file is looked after.
constexpr std::chrono::milliseconds lookInterval{20};

QString duration(double seconds) {
  constexpr std::int64_t perMinute = 60;
  const auto tenths = static_cast<std::int64_t>(std::llround(seconds * 10.0));
  const std::int64_t whole = tenths / 10;
  return QStringLiteral("%1:%2.%3")
      .arg(whole / perMinute)
      .arg(whole % perMinute, 2, 10, QLatin1Char('0'))
      .arg(tenths % 10);
}

} // namespace

ExportStretch exportStretch(const model::Project &project, bool loopRange,
                            int tailSeconds, std::int64_t sampleRate) {
  const auto frameAt = [&](model::TickPosition position) {
    return bridge::frameOfTick(position, project.tempo, sampleRate);
  };
  if (loopRange) {
    const model::TickPosition end = project.loop.start + project.loop.length;
    return {
        .from = project.loop.start,
        .frames = frameAt(end) - frameAt(project.loop.start),
    };
  }
  model::TickPosition end;
  for (const model::Track &track : project.tracks) {
    if (!track.arrangement.empty()) {
      end = std::max(end, track.arrangement.back().end());
    }
  }
  if (end == model::TickPosition{}) {
    return {};
  }
  return {.from = {}, .frames = frameAt(end) + (tailSeconds * sampleRate)};
}

ExportController::ExportController(DocumentController &document,
                                   AutomationController &automation,
                                   bridge::Playback &playback,
                                   format::FileSystem &files, Clock clock,
                                   QObject *parent)
    : QObject(parent), document_(&document), automation_(&automation),
      playback_(&playback), files_(&files), clock_(std::move(clock)) {
  slices_.setInterval(0);
  connect(&slices_, &QTimer::timeout, this, &ExportController::renderSlice);
  waiting_.setInterval(lookInterval);
  connect(&waiting_, &QTimer::timeout, this,
          &ExportController::lookWhetherFinished);
  const auto changed = [this] {
    if (state_ == State::Rendering) {
      fail(tr("The project changed while it was being exported. Nothing was "
              "written; export it again."));
    }
    if (isOpen()) {
      Q_EMIT settingsChanged();
    }
  };
  connect(document_, &DocumentController::projectChanged, this, changed);
  connect(document_, &DocumentController::projectReset, this, changed);
}

ExportController::~ExportController() { release(); }

void ExportController::release() {
  slices_.stop();
  waiting_.stop();
  source_.reset();
  if (finishing_.valid()) {
    finishing_.wait();
    finishing_ = {};
  }
  file_.reset();
}

void ExportController::setState(State state, const QString &message) {
  if (state == state_ && message == message_) {
    return;
  }
  state_ = state;
  message_ = message;
  Q_EMIT stateChanged();
}

double ExportController::progress() const {
  return total_ == 0 ? 0.0
                     : static_cast<double>(done_) / static_cast<double>(total_);
}

// --- The choices ---

void ExportController::setLoopRange(bool on) {
  if (on != loopRange_) {
    loopRange_ = on;
    Q_EMIT settingsChanged();
  }
}

void ExportController::setTailSeconds(int seconds) {
  const int held = std::clamp(seconds, 0, longestTail);
  if (held != tailSeconds_) {
    tailSeconds_ = held;
    Q_EMIT settingsChanged();
  }
}

void ExportController::setFlac(bool on) {
  if (on == flac()) {
    return;
  }
  format_.type = on ? media::ExportFileType::Flac : media::ExportFileType::Wav;
  if (!bitDepths().contains(format_.bitDepth)) {
    format_.bitDepth = bitDepths().constLast();
  }
  Q_EMIT settingsChanged();
}

QList<int> ExportController::bitDepths() const {
  return flac() ? QList<int>{16, 24} : QList<int>{16, 24, 32};
}

void ExportController::setBitDepth(int bits) {
  if (bits != format_.bitDepth && bitDepths().contains(bits)) {
    format_.bitDepth = bits;
    Q_EMIT settingsChanged();
  }
}

QList<int> ExportController::sampleRates() {
  return {44'100, 48'000, 88'200, 96'000, 176'400, 192'000};
}

void ExportController::setSampleRate(int rate) {
  if (rate != format_.sampleRate && sampleRates().contains(rate)) {
    format_.sampleRate = rate;
    Q_EMIT settingsChanged();
  }
}

ExportStretch ExportController::stretch() const {
  return exportStretch(document_->project(), loopRange_, tailSeconds_,
                       format_.sampleRate);
}

bool ExportController::ready() const { return stretch().frames > 0; }

QString ExportController::summary() const {
  const ExportStretch covered = stretch();
  if (covered.frames <= 0) {
    return tr("There is no clip in the arrangement to export.");
  }
  const QString length =
      duration(static_cast<double>(covered.frames) / format_.sampleRate);
  if (!loopRange_) {
    return tr("Length: %1").arg(length);
  }
  const model::Project &project = document_->project();
  return tr("From %1 to %2, length: %3")
      .arg(formatPosition(project.loop.start, project.timeSignature),
           formatPosition(project.loop.start + project.loop.length,
                          project.timeSignature),
           length);
}

QString ExportController::warning() const {
  QStringList warnings;
  if (const int overridden = automation_->overriddenCount(); overridden > 0) {
    warnings << tr("Controls moved by hand are not used: %n of them will "
                   "follow the automation.",
                   nullptr, overridden);
  }
  if (const auto problems = playback_->deviceProblems(); !problems.empty()) {
    warnings << tr("Devices that do not play now are missing from the file "
                   "too: %n of them.",
                   nullptr, static_cast<int>(problems.size()));
  }
  return warnings.join(QLatin1Char('\n'));
}

// --- The export ---

void ExportController::show() {
  if (isOpen()) {
    return;
  }
  // What a drag has done so far is kept, as when saving.
  document_->endGesture();
  // The last one may still be on its way to the disk.
  setState(finishing_.valid() ? State::Finishing : State::Settings);
  Q_EMIT settingsChanged();
}

QString ExportController::ending() const {
  return flac() ? QStringLiteral(".flac") : QStringLiteral(".wav");
}

void ExportController::chooseFile() {
  if (!isOpen() || running() || !ready()) {
    return;
  }
  const QString folder =
      folder_.isEmpty()
          ? QStandardPaths::writableLocation(QStandardPaths::MusicLocation)
          : folder_;
  QString name = document_->title();
  name.replace(QLatin1Char('/'), QLatin1Char('_'));
  Q_EMIT fileWanted(
      QUrl::fromLocalFile(QDir(folder).filePath(name + ending())));
}

void ExportController::start(const QUrl &file) {
  if (!isOpen() || running() || !ready()) {
    return;
  }
  QString path = file.toLocalFile();
  if (path.isEmpty()) {
    fail(tr("An export goes to a file on this computer."));
    return;
  }
  if (!path.endsWith(ending(), Qt::CaseInsensitive)) {
    path += ending();
    // Whoever chose the shorter name was not asked about this one.
    if (QFileInfo::exists(path)) {
      fail(tr("%1 is there already. Choose it by its full name to replace it.")
               .arg(path));
      return;
    }
  }
  const std::filesystem::path target(path.toStdString());
  if (document_->keeps(target)) {
    fail(tr("%1 belongs to this project, and exporting there would destroy "
            "what the project uses. Choose another place.")
             .arg(path));
    return;
  }
  folder_ = QFileInfo(path).absolutePath();
  begin(target);
}

void ExportController::begin(const std::filesystem::path &target) {
  target_ = target;
  auto file = media::ExportFile::create(*files_, target, format_);
  if (!file) {
    fail(QString::fromStdString(format::describe(file.error())));
    return;
  }
  file_ = std::move(*file);
  const ExportStretch covered = stretch();
  total_ = covered.frames;
  done_ = 0;
  try {
    source_ = playback_->startExport(document_->project(), covered.from,
                                     format_.sampleRate);
  } catch (const std::exception &problem) {
    fail(QString::fromUtf8(problem.what()));
    return;
  }
  setState(State::Rendering);
  Q_EMIT progressChanged();
  slices_.start();
}

void ExportController::renderSlice() {
  const std::chrono::nanoseconds from = clock_();
  try {
    // One piece at least, however late it is.
    for (bool more = true; more;
         more = done_ < total_ && clock_() - from < sliceLength) {
      const std::int64_t count = std::min(pieceFrames, total_ - done_);
      const engine::AudioBuffer audio = source_->next(count);
      if (auto written =
              file_->write(audio.channels.at(0), audio.channels.at(1));
          !written) {
        fail(QString::fromStdString(format::describe(written.error())));
        return;
      }
      done_ += count;
    }
  } catch (const std::exception &problem) {
    fail(QString::fromUtf8(problem.what()));
    return;
  }
  Q_EMIT progressChanged();
  if (done_ == total_) {
    finish();
  }
}

void ExportController::finish() {
  slices_.stop();
  // The engine is free again while the disk is busy.
  source_.reset();
  finishing_ = std::async(std::launch::async,
                          [file = file_.get()] { return file->finish(); });
  setState(State::Finishing);
  waiting_.start();
}

void ExportController::lookWhetherFinished() {
  if (finishing_.wait_for(std::chrono::seconds(0)) ==
      std::future_status::ready) {
    const Finished result = finishing_.get();
    finished(result);
  }
}

void ExportController::finished(const Finished &result) {
  const bool watched = isOpen();
  if (!result) {
    const QString problem =
        QString::fromStdString(format::describe(result.error()));
    if (watched) {
      fail(problem);
    } else {
      release();
      document_->notify(tr("The export failed: %1").arg(problem), true);
    }
    return;
  }
  release();
  QString message =
      tr("Exported to %1.").arg(QString::fromStdString(target_.string()));
  constexpr double perDecade = 20.0;
  if (result->peak > 0.0) {
    message +=
        QLatin1Char('\n') +
        tr("The loudest sample is at %1 dBFS.")
            .arg(QString::number(perDecade * std::log10(result->peak), 'f', 1));
  }
  if (result->framesOver > 0 && format_.bitDepth != 32) {
    message += QLatin1Char('\n') +
               tr("It was too loud for the format and is distorted there. "
                  "Turn the master down, or export 32-bit floating point.");
  }
  if (watched) {
    setState(State::Done, message);
  } else {
    document_->notify(message, false);
  }
}

void ExportController::fail(const QString &message) {
  release();
  setState(State::Failed, message);
}

void ExportController::cancel() {
  if (state_ == State::Rendering) {
    release();
    setState(State::Settings);
  }
}

void ExportController::close() {
  if (!isOpen()) {
    return;
  }
  if (state_ != State::Finishing) {
    release();
  }
  // Nothing waits for the disk here: the file is finished all the same, and
  // finished() says how it went.
  setState(State::Closed);
}

} // namespace lina::ui
