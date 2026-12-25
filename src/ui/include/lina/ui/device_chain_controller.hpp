// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_DEVICE_CHAIN_CONTROLLER_HPP
#define LINA_UI_DEVICE_CHAIN_CONTROLLER_HPP

#include "lina/bridge/playback.hpp"
#include "lina/model/change_set.hpp"
#include "lina/model/command.hpp"
#include "lina/model/ids.hpp"
#include "lina/model/project.hpp"

#include <QAbstractListModel>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QtQmlIntegration/qqmlintegration.h>

#include <optional>
#include <vector>

namespace lina::ui {

class DeviceParameters;
class DocumentController;
class TrackSelection;

/// The device chain of the selected track, one row per device from the
/// first the signal goes through to the last, and everything that is done to
/// it (docs/design/09-mixer-routing-and-devices.md, "Devices"). Every edit is
/// one undo step and works while playing.
///
/// One device of the chain is the current one: the keyboard's commands act
/// on it, and a new effect goes in behind it.
///
/// What the document would refuse (an instrument on an audio track, or
/// behind an effect) is not tried; the notice says why instead. An instrument
/// put on a MIDI track that has one takes its place.
class DeviceChainController final : public QAbstractListModel {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
  /// The selected track's name, or empty when none is selected.
  Q_PROPERTY(QString trackName READ trackName NOTIFY trackChanged FINAL)
  Q_PROPERTY(bool hasTrack READ hasTrack NOTIFY trackChanged FINAL)
  /// Why the track cannot be heard, or empty (trackProblem()).
  Q_PROPERTY(QString trackProblem READ trackProblem NOTIFY trackChanged FINAL)
  Q_PROPERTY(int currentRow READ currentRow NOTIFY currentChanged FINAL)
  /// The row a device being dragged would go to; -1 without a drag.
  Q_PROPERTY(int dropRow READ dropRow NOTIFY draggingChanged FINAL)

public:
  static constexpr int DeviceIdRole = Qt::UserRole + 1;
  static constexpr int NameRole = Qt::UserRole + 2;
  static constexpr int VendorRole = Qt::UserRole + 3;
  /// "Instrument" or "Audio effect", translated.
  static constexpr int KindTextRole = Qt::UserRole + 4;
  static constexpr int BypassedRole = Qt::UserRole + 5;
  /// What keeps the device from playing as the project says, translated, or
  /// empty.
  static constexpr int ProblemRole = Qt::UserRole + 6;
  /// The identifiers of its parameters, in the order to show them.
  static constexpr int ParametersRole = Qt::UserRole + 7;
  static constexpr int HasEditorRole = Qt::UserRole + 8;
  static constexpr int EditorOpenRole = Qt::UserRole + 9;

  DeviceChainController(DocumentController &document, TrackSelection &selection,
                        DeviceParameters &parameters,
                        bridge::Playback &playback, QObject *parent = nullptr);

  [[nodiscard]] QString trackName() const;
  [[nodiscard]] bool hasTrack() const { return track() != nullptr; }
  [[nodiscard]] QString trackProblem() const;

  [[nodiscard]] model::DeviceId current() const { return current_; }
  [[nodiscard]] int currentRow() const;
  Q_INVOKABLE void setCurrentRow(int row);
  void stepCurrent(int steps);

  // --- Editing ---

  /// Puts a new device into the selected track's chain: an instrument
  /// first, an effect behind the current device or at the end. False, with
  /// the notice saying why, when it cannot go there.
  bool add(const model::Device &device);
  Q_INVOKABLE void remove(int row);
  /// A copy right behind the device, in the state it is in now.
  Q_INVOKABLE void duplicate(int row);
  Q_INVOKABLE void toggleBypass(int row);
  /// Moves a device to another place of the chain, held to the places it
  /// can go to: nothing goes before an instrument.
  Q_INVOKABLE void moveTo(int row, int to);

  /// The other tracks that take the device, as maps with "trackId" and
  /// "name": an effect goes anywhere, an instrument to a MIDI track without
  /// one.
  Q_INVOKABLE [[nodiscard]] QVariantList targetsFor(int row) const;
  /// To the end of another track's chain (an instrument to its start). The
  /// device keeps its automation, and that track becomes the selected one.
  Q_INVOKABLE void moveToTrack(int row, const QString &track);
  /// The copy has the device's state and settings, without automation.
  Q_INVOKABLE void copyToTrack(int row, const QString &track);
  /// The nearest track in that direction (-1 or 1) that takes the device, as
  /// text, or empty.
  [[nodiscard]] QString targetBeside(int row, int direction) const;

  // --- Dragging a device to another place of its chain ---

  Q_INVOKABLE void beginMove(int row);
  Q_INVOKABLE void dragMove(int row);
  Q_INVOKABLE void endMove();
  Q_INVOKABLE void cancelMove();
  [[nodiscard]] bool dragging() const { return dragged_.assigned(); }
  [[nodiscard]] int dropRow() const { return dropRow_; }

  // --- The plugin's own window ---

  /// Opens the device's editor window, or closes it. When it cannot be
  /// opened the notice says so and the panel does instead
  /// (docs/design/15-plugin-hosting.md, "Editor windows", 4).
  Q_INVOKABLE void toggleEditor(int row);

  /// Looks at what the engine alone knows: which devices have a problem and
  /// which editor windows the user has closed. Called a few times a second,
  /// and when other plugins become known.
  void poll();

  [[nodiscard]] int count() const { return static_cast<int>(rows_.size()); }
  [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
  [[nodiscard]] QVariant data(const QModelIndex &index,
                              int role = Qt::DisplayRole) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

Q_SIGNALS:
  void countChanged();
  void trackChanged();
  void currentChanged();
  void draggingChanged();

private:
  /// What a row shows beyond what the document holds.
  struct Row {
    model::DeviceId device;
    QString problem;
    QStringList parameters;
    bool hasEditor{false};
    bool editorOpen{false};
  };

  [[nodiscard]] const model::Track *track() const;
  [[nodiscard]] const model::Device *deviceAt(int row) const;
  [[nodiscard]] std::optional<int> rowOf(model::DeviceId device) const;
  [[nodiscard]] Row read(model::DeviceId device) const;
  void rebuild();
  void follow(const model::ChangeSet &changes);
  void followStructure();
  void refreshRow(int row);
  void makeCurrent(model::DeviceId device);
  /// Tells the user why something is not done.
  void refuse(const QString &reason);
  /// The device as it is now, its plugin's own pending changes taken, ready
  /// to be added again as another one.
  [[nodiscard]] model::Device copyOfDevice(model::DeviceId device);

  DocumentController *document_;
  TrackSelection *selection_;
  DeviceParameters *parameters_;
  bridge::Playback *playback_;
  std::vector<Row> rows_;
  std::vector<engine::DeviceProblem> problems_;
  model::DeviceId current_;
  model::DeviceId dragged_;
  int dropRow_{-1};
};

/// The place in `track`'s chain where `device` goes when it is put behind
/// everything else.
[[nodiscard]] std::size_t endFor(const model::Device &device,
                                 const model::Track &track);
/// Whether `track` can take `device` besides what it has.
[[nodiscard]] bool accepts(const model::Track &track,
                           const model::Device &device);

} // namespace lina::ui

#endif // LINA_UI_DEVICE_CHAIN_CONTROLLER_HPP
