// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_TESTS_QML_HARNESS_HPP
#define LINA_UI_TESTS_QML_HARNESS_HPP

#include "lina/format/file_system.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_playback.hpp"

#include <QObject>
#include <QQuickItem>
#include <QUrl>
#include <QtQmlIntegration/qqmlintegration.h>

#include <memory>
#include <vector>

namespace lina::ui::testing {

/// What the QML tests reach beyond the shell: fresh shells over a fake
/// engine, and the parts of the world a test plays (the engine's position,
/// whether there is an output, what the desktop asks for).
class Harness : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON

public:
  explicit Harness(QObject *parent = nullptr);
  ~Harness() override;

  Harness(const Harness &) = delete;
  Harness &operator=(const Harness &) = delete;
  Harness(Harness &&) = delete;
  Harness &operator=(Harness &&) = delete;

  /// A shell of its own for one test function. It lives as long as the
  /// harness; QML never owns it.
  Q_INVOKABLE lina::ui::Shell *makeShell();

  Q_INVOKABLE void setOutput(lina::ui::Shell *shell, bool output);
  /// Where the fake engine says it is, in quarter notes.
  Q_INVOKABLE void setEnginePosition(lina::ui::Shell *shell, int quarters);
  Q_INVOKABLE [[nodiscard]] bool enginePlaying(lina::ui::Shell *shell);
  Q_INVOKABLE void setDesktopDark(lina::ui::Shell *shell, bool dark);
  Q_INVOKABLE void setReducedMotion(lina::ui::Shell *shell, bool reduced);
  /// Where the fake engine was last told to start, in quarter notes; -1
  /// when it never was.
  Q_INVOKABLE [[nodiscard]] double lastPlayedFrom(lina::ui::Shell *shell);

  // --- For the heavy views ---

  /// Adds an empty MIDI clip to the arrangement of the track at `track`, in
  /// quarter notes, with one note of pitch 60 a quarter long at its start.
  Q_INVOKABLE void addMidiClip(lina::ui::Shell *shell, int track, int at,
                               int length);
  /// Sets a track's volume, as its fader does.
  Q_INVOKABLE static void setVolume(lina::ui::Shell *shell, int track,
                                    double decibels);
  /// A file in the folder tests write to; nothing is there.
  Q_INVOKABLE [[nodiscard]] static QUrl scratchFile(const QString &name);
  /// The starts of the arrangement clips of the track at `track`, in quarter
  /// notes.
  Q_INVOKABLE [[nodiscard]] QList<double> clipStarts(lina::ui::Shell *shell,
                                                     int track);
  Q_INVOKABLE [[nodiscard]] bool slotHasClip(lina::ui::Shell *shell, int track,
                                             int scene);
  /// The last session request the fake engine was given, or "".
  Q_INVOKABLE [[nodiscard]] QString lastSessionRequest(lina::ui::Shell *shell);
  /// Makes the fake engine say every track is suspended, or none.
  Q_INVOKABLE void setSuspended(lina::ui::Shell *shell, bool suspended);
  /// The pitches of the notes of the clip the clip editor shows.
  Q_INVOKABLE [[nodiscard]] QList<int> notePitches(lina::ui::Shell *shell);
  Q_INVOKABLE [[nodiscard]] QList<int> noteVelocities(lina::ui::Shell *shell);

  // --- For the mixer and the devices ---
  //
  // Tracks are named by their column: the tracks, the return tracks, the
  // master.

  /// The peak the fake engine tells next.
  Q_INVOKABLE void setLevel(lina::ui::Shell *shell, int column, double left,
                            double right);
  Q_INVOKABLE void setDelay(lina::ui::Shell *shell, int frames,
                            double milliseconds);
  Q_INVOKABLE [[nodiscard]] double volume(lina::ui::Shell *shell, int column);
  Q_INVOKABLE [[nodiscard]] bool soloed(lina::ui::Shell *shell, int column);
  /// Makes an instrument "Organ" and effects of these names known, and a
  /// plugin "Bad.vst3" that failed.
  Q_INVOKABLE void setPlugins(lina::ui::Shell *shell,
                              const QStringList &effects);
  /// The names of a track's devices.
  Q_INVOKABLE [[nodiscard]] QStringList devices(lina::ui::Shell *shell,
                                                int column);
  /// Gives a device's plugin `count` parameters at a half, and an editor.
  Q_INVOKABLE void setParameters(lina::ui::Shell *shell, int column, int device,
                                 int count);
  /// What the project stores for a parameter, or -1.
  Q_INVOKABLE [[nodiscard]] double parameter(lina::ui::Shell *shell, int column,
                                             int device, const QString &id);
  /// Holds a key down over the window of `item`: a press, a repeat and
  /// the release.
  Q_INVOKABLE static void holdKey(QQuickItem *item, int key);
  Q_INVOKABLE void setMissing(lina::ui::Shell *shell, int column, int device);

private:
  struct Rig {
    FakePlayback playback;
    format::PosixFileSystem files;
    Shell shell{playback, files, "LINA test"};
  };

  Rig &rigOf(const Shell *shell);
  [[nodiscard]] const model::Track &track(const Shell *shell, int column);

  std::vector<std::unique_ptr<Rig>> rigs_;
};

} // namespace lina::ui::testing

#endif // LINA_UI_TESTS_QML_HARNESS_HPP
