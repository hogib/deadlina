// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_EXPORT_CONTROLLER_HPP
#define LINA_UI_EXPORT_CONTROLLER_HPP

#include "lina/bridge/playback.hpp"
#include "lina/format/file_system.hpp"
#include "lina/media/audio_export.hpp"
#include "lina/model/project.hpp"
#include "lina/model/time.hpp"

#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QtQmlIntegration/qqmlintegration.h>

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>

namespace lina::ui {

class AutomationController;
class DocumentController;

/// The stretch of the arrangement an export covers
/// (docs/design/06-arrangement-workflow.md, "Export", rule 1): `from` and
/// a number of frames.
struct ExportStretch {
  model::TickPosition from;
  std::int64_t frames{0};
};

/// The loop range, or from the start to the end of the last clip and
/// `tailSeconds` more. No frames when there is no clip and so no end.
[[nodiscard]] ExportStretch exportStretch(const model::Project &project,
                                          bool loopRange, int tailSeconds,
                                          std::int64_t sampleRate);

/// The export dialog: what to export, how, and the export itself
/// (docs/design/06-arrangement-workflow.md, "Export").
///
/// The engine renders on the main thread only. So an export is cut into
/// slices of about sliceLength that the event loop runs one after another
/// whenever it has nothing else to do: the window goes on drawing, shows how
/// far the export is, and takes a click on Cancel. Everything else waits:
/// while the dialog is open the application's commands are suspended, and
/// an edit that arrives all the same ends the export rather than go into
/// half of it. Making sure that the file is on the disk, which can take the
/// disk a while, is left to another thread.
class ExportController final : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  Q_PROPERTY(State state READ state NOTIFY stateChanged FINAL)
  Q_PROPERTY(bool open READ isOpen NOTIFY stateChanged FINAL)
  Q_PROPERTY(bool running READ running NOTIFY stateChanged FINAL)
  Q_PROPERTY(double progress READ progress NOTIFY progressChanged FINAL)
  Q_PROPERTY(QString message READ message NOTIFY stateChanged FINAL)
  Q_PROPERTY(bool loopRange READ loopRange WRITE setLoopRange NOTIFY
                 settingsChanged FINAL)
  Q_PROPERTY(int tailSeconds READ tailSeconds WRITE setTailSeconds NOTIFY
                 settingsChanged FINAL)
  Q_PROPERTY(bool flac READ flac WRITE setFlac NOTIFY settingsChanged FINAL)
  Q_PROPERTY(
      int bitDepth READ bitDepth WRITE setBitDepth NOTIFY settingsChanged FINAL)
  Q_PROPERTY(QList<int> bitDepths READ bitDepths NOTIFY settingsChanged FINAL)
  Q_PROPERTY(int sampleRate READ sampleRate WRITE setSampleRate NOTIFY
                 settingsChanged FINAL)
  Q_PROPERTY(QList<int> sampleRates READ sampleRates CONSTANT FINAL)
  Q_PROPERTY(bool ready READ ready NOTIFY settingsChanged FINAL)
  Q_PROPERTY(QString summary READ summary NOTIFY settingsChanged FINAL)
  Q_PROPERTY(QString warning READ warning NOTIFY settingsChanged FINAL)

public:
  enum class State : std::uint8_t {
    Closed,
    /// The choices are shown.
    Settings,
    Rendering,
    /// The file is made safe on the disk; it can no longer be cancelled.
    Finishing,
    Done,
    Failed,
  };
  Q_ENUM(State)

  /// A clock that never goes back.
  using Clock = std::function<std::chrono::nanoseconds()>;

  static constexpr std::chrono::milliseconds sliceLength{10};
  static constexpr int longestTail = 600;

  /// All must outlive the controller.
  ExportController(DocumentController &document,
                   AutomationController &automation, bridge::Playback &playback,
                   format::FileSystem &files, Clock clock,
                   QObject *parent = nullptr);
  ~ExportController() override;

  ExportController(const ExportController &) = delete;
  ExportController &operator=(const ExportController &) = delete;
  ExportController(ExportController &&) = delete;
  ExportController &operator=(ExportController &&) = delete;

  [[nodiscard]] State state() const { return state_; }
  [[nodiscard]] bool isOpen() const { return state_ != State::Closed; }
  [[nodiscard]] bool running() const {
    return state_ == State::Rendering || state_ == State::Finishing;
  }
  /// From 0 to 1.
  [[nodiscard]] double progress() const;
  /// How it ended: where the file is and how loud it became, or what went
  /// wrong.
  [[nodiscard]] QString message() const { return message_; }

  // --- The choices, kept while the application runs ---

  /// The loop range, whether playback loops or not, instead of the whole
  /// arrangement.
  [[nodiscard]] bool loopRange() const { return loopRange_; }
  void setLoopRange(bool on);
  [[nodiscard]] int tailSeconds() const { return tailSeconds_; }
  void setTailSeconds(int seconds);
  [[nodiscard]] bool flac() const {
    return format_.type == media::ExportFileType::Flac;
  }
  void setFlac(bool on);
  [[nodiscard]] int bitDepth() const { return format_.bitDepth; }
  void setBitDepth(int bits);
  [[nodiscard]] QList<int> bitDepths() const;
  [[nodiscard]] int sampleRate() const { return format_.sampleRate; }
  void setSampleRate(int rate);
  [[nodiscard]] static QList<int> sampleRates();

  /// There is something to export.
  [[nodiscard]] bool ready() const;
  /// How long the file will be, or why there is nothing to export.
  [[nodiscard]] QString summary() const;
  /// What will sound different from what is heard now; empty for nothing.
  [[nodiscard]] QString warning() const;

  // --- The export ---

  /// Shows the dialog.
  void show();
  /// Asks for the file to export to (fileWanted()), proposing one named
  /// after the project.
  Q_INVOKABLE void chooseFile();
  /// Exports to `file`, whose name gets the format's ending if it has none.
  Q_INVOKABLE void start(const QUrl &file);
  /// Stops the export and goes back to the choices; the file that was
  /// there, if any, is as it was.
  Q_INVOKABLE void cancel();
  /// Closes the dialog. An export that runs is cancelled; one that is
  /// finishing goes on by itself, and a notice tells how it went.
  Q_INVOKABLE void close();

Q_SIGNALS:
  void stateChanged();
  void progressChanged();
  void settingsChanged();
  /// A dialog for choosing a file to write is to be shown, with `proposed`
  /// in it, then start() called.
  void fileWanted(const QUrl &proposed);

private:
  using Finished = std::expected<media::ExportStatistics, format::Error>;

  void setState(State state, const QString &message = {});
  void begin(const std::filesystem::path &target);
  /// Renders and writes for about sliceLength.
  void renderSlice();
  void finish();
  void lookWhetherFinished();
  void finished(const Finished &result);
  void fail(const QString &message);
  /// Lets go of the render and of the unfinished file.
  void release();
  [[nodiscard]] ExportStretch stretch() const;
  [[nodiscard]] QString ending() const;

  DocumentController *document_;
  AutomationController *automation_;
  bridge::Playback *playback_;
  format::FileSystem *files_;
  Clock clock_;

  bool loopRange_{false};
  int tailSeconds_{2};
  media::ExportFormat format_;
  /// The folder exported to last.
  QString folder_;

  State state_{State::Closed};
  QString message_;
  QTimer slices_;
  QTimer waiting_;
  std::filesystem::path target_;
  std::int64_t total_{0};
  std::int64_t done_{0};
  std::unique_ptr<bridge::ExportSource> source_;
  std::unique_ptr<media::ExportFile> file_;
  /// Runs on file_, so after it: waited for before the file goes.
  std::future<Finished> finishing_;
};

} // namespace lina::ui

#endif // LINA_UI_EXPORT_CONTROLLER_HPP
