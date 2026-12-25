// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_MIXER_CONTROLLER_HPP
#define LINA_UI_MIXER_CONTROLLER_HPP

#include "lina/bridge/playback.hpp"
#include "lina/model/ids.hpp"
#include "lina/ui/track_list_model.hpp"

#include <QObject>
#include <QString>
#include <QtQmlIntegration/qqmlintegration.h>

#include <map>

namespace lina::ui {

class DocumentController;

/// The mixer (docs/design/09-mixer-routing-and-devices.md, "The mixer
/// strip"): the strips it shows, mute and solo, the return tracks, the meters
/// and the delay being compensated. Volume, pan and sends are ControlEditor's.
///
/// Meters. The engine tells the highest level since it was last asked, so
/// however seldom poll() comes no peak is missed. A meter jumps to a new peak
/// and falls at a steady rate; its over indicator lights when a side goes
/// above full scale and stays lit until the user clears it.
class MixerController final : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  /// One row per strip: the tracks, the return tracks, the master.
  Q_PROPERTY(lina::ui::TrackListModel *strips READ strips CONSTANT FINAL)
  /// The return tracks, one send of every track each.
  Q_PROPERTY(lina::ui::TrackListModel *returns READ returns CONSTANT FINAL)
  /// Some meter shows a level: it has to be read every frame.
  Q_PROPERTY(bool metersMoving READ metersMoving NOTIFY movingChanged FINAL)
  /// Set by the mixer on screen while it calls poll() every frame, so that
  /// the slower poll of a mixer that is not shown leaves the levels to it.
  Q_PROPERTY(bool everyFrame READ everyFrame WRITE setEveryFrame NOTIFY
                 everyFrameChanged FINAL)
  Q_PROPERTY(bool anyOver READ anyOver NOTIFY oversChanged FINAL)
  Q_PROPERTY(QString delayText READ delayText NOTIFY delayChanged FINAL)
  Q_PROPERTY(bool delayed READ delayed NOTIFY delayChanged FINAL)

public:
  /// How fast a meter falls, in shares of its height a second: 66 dB in
  /// about two seconds.
  static constexpr double fallPerSecond = 0.5;

  /// What a strip's meter shows, each side from 0 to 1.
  struct Meter {
    double left{0.0};
    double right{0.0};
    bool over{false};

    friend bool operator==(const Meter &, const Meter &) = default;
  };

  MixerController(DocumentController &document, bridge::Playback &playback,
                  QObject *parent = nullptr);

  [[nodiscard]] TrackListModel *strips() { return &strips_; }
  [[nodiscard]] TrackListModel *returns() { return &returns_; }

  // --- Mute and solo ---

  Q_INVOKABLE void toggleMute(const QString &track);
  /// Solos the track alone, or, when it was the only one, no track (doc 09,
  /// "The mixer strip", rule 4). With `add` it joins the soloed ones, or
  /// leaves them.
  Q_INVOKABLE void toggleSolo(const QString &track, bool add);
  void toggleMute(model::TrackId track);
  void toggleSolo(model::TrackId track, bool add);

  /// A new return track behind the others, with a send of every track to
  /// it, all at silence. Gives its identity, or none during a gesture, when
  /// nothing is added.
  model::TrackId addReturn();

  // --- What the engine tells ---

  /// Reads the levels and the delay. `seconds` have passed since the last
  /// call. Once per frame while something moves, a few times a second
  /// otherwise.
  Q_INVOKABLE void poll(double seconds);
  [[nodiscard]] Meter meter(model::TrackId track) const;
  [[nodiscard]] bool metersMoving() const { return moving_; }
  [[nodiscard]] bool everyFrame() const { return everyFrame_; }
  void setEveryFrame(bool everyFrame);
  [[nodiscard]] bool anyOver() const;
  Q_INVOKABLE void clearOver(const QString &track);
  Q_INVOKABLE void clearOvers();

  [[nodiscard]] QString delayText() const;
  [[nodiscard]] bool delayed() const { return delay_.frames != 0; }

Q_SIGNALS:
  /// Some meter shows something else now.
  void metersChanged();
  void movingChanged();
  void everyFrameChanged();
  void oversChanged();
  void delayChanged();

private:
  void readDelay();
  /// Drops what is shown for tracks the project no longer has.
  void forgetDeleted();

  DocumentController *document_;
  bridge::Playback *playback_;
  TrackListModel strips_;
  TrackListModel returns_;
  /// The meters that show anything.
  std::map<model::TrackId, Meter> meters_;
  bool moving_{false};
  bool everyFrame_{false};
  bridge::CompensatedDelay delay_;
};

} // namespace lina::ui

#endif // LINA_UI_MIXER_CONTROLLER_HPP
