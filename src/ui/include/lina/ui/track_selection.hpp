// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_TRACK_SELECTION_HPP
#define LINA_UI_TRACK_SELECTION_HPP

#include "lina/model/ids.hpp"
#include "lina/model/project.hpp"

#include <QObject>
#include <QString>
#include <QtQmlIntegration/qqmlintegration.h>

#include <vector>

namespace lina::ui {

class DocumentController;

/// The selected track: an audio, MIDI or return track or the master, or none.
/// There is one for the whole window, so a track selected in the session is
/// selected in the arrangement and the other way round
/// (docs/design/12-interaction-principles.md, "Layout", rule 3), and the
/// device chain shows that track's.
///
/// It is not part of the project, and undo does not touch it. A selected
/// track that goes takes the selection with it.
class TrackSelection final : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  /// The selected track's identity as text, or empty.
  Q_PROPERTY(QString track READ trackText NOTIFY changed FINAL)

public:
  explicit TrackSelection(DocumentController &document,
                          QObject *parent = nullptr);

  [[nodiscard]] model::TrackId track() const { return track_; }
  [[nodiscard]] QString trackText() const;
  /// The selected track, or null.
  [[nodiscard]] const model::Track *selected() const;
  /// A track that is not in the project selects none.
  void select(model::TrackId track);

  /// The track `steps` further on among the tracks, the return tracks and
  /// the master, held at the ends; the first one when none is selected.
  void step(int steps);

Q_SIGNALS:
  void changed();

private:
  DocumentController *document_;
  model::TrackId track_;
};

/// The project's columns in display order: its tracks, its return tracks,
/// the master.
[[nodiscard]] std::vector<const model::Track *>
columnsOf(const model::Project &project);

} // namespace lina::ui

#endif // LINA_UI_TRACK_SELECTION_HPP
