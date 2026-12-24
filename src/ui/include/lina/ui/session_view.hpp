// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_SESSION_VIEW_HPP
#define LINA_UI_SESSION_VIEW_HPP

#include "lina/bridge/playback.hpp"
#include "lina/model/change_set.hpp"
#include "lina/model/project.hpp"
#include "lina/ui/arrangement_tiles.hpp"
#include "lina/ui/mesh.hpp"
#include "lina/ui/scene_text.hpp"
#include "lina/ui/shell.hpp"

#include <QPointer>
#include <QQuickItem>
#include <QtQmlIntegration/qqmlintegration.h>

#include <map>
#include <set>
#include <vector>

class QSGGeometryNode;
class QSGTextNode;
class QSGTransformNode;

namespace lina::ui {

/// Builds one track's column of the session grid: a cell per scene and each
/// clip as a body in its colour with its name, leaving room at the left of
/// every cell for the slot's launch control, which the overlay draws. In
/// the column's own coordinates: x from its left edge, y from the top of
/// the first scene.
void buildSessionColumn(const model::Track &track, double columnWidth,
                        double rowHeight, const TilePalette &palette,
                        const QColor &cell, const TextLayouts &text,
                        TileContent &out);

/// The glyph a slot state is drawn with, so that states differ in shape
/// and not by colour alone (docs/design/05-session-workflow.md, "Slot and
/// clip states"): stopped, a triangle; queued, a triangle in a box; playing,
/// a triangle with the clip's progress; stopping, a square with the
/// progress; record queued, a diamond in a box; recording, a diamond, both
/// also in a slot without a clip. Nothing for an empty slot.
void drawSlotState(const bridge::SlotView &state, const model::Clip *clip,
                   const QRectF &cell, Rgba ink, Rgba active, Rgba record,
                   Mesh &mesh);

/// How far through a clip's loop (or, without a loop, its length) a
/// content position is, from 0 to 1.
[[nodiscard]] double clipProgress(const model::Clip &clip,
                                  model::TickPosition position);

/// The session's grid (docs/design/05-session-workflow.md) as one
/// scene-graph item: track columns built as tiles kept between frames and
/// moved by transforms, rebuilt only for the tracks an edit touched; slot
/// states, progress and selection in an overlay redrawn when the engine's
/// state or the selection changes; the track header row, the scene column
/// and the stop row around them. Everything comes from the shell's
/// SessionController; every pointer event goes to it.
class SessionGridView : public QQuickItem {
  Q_OBJECT
  QML_ELEMENT
  Q_PROPERTY(lina::ui::Shell *shell READ shell WRITE setShell NOTIFY
                 shellChanged FINAL)
  /// The arrangement's timeline, onto which clips can be dragged.
  Q_PROPERTY(QQuickItem *arrangementView READ arrangementView WRITE
                 setArrangementView NOTIFY arrangementViewChanged FINAL)
  Q_PROPERTY(int tilesBuilt READ tilesBuilt NOTIFY statsChanged FINAL)
  Q_PROPERTY(int tileCount READ tileCount NOTIFY statsChanged FINAL)

public:
  explicit SessionGridView(QQuickItem *parent = nullptr);
  ~SessionGridView() override;

  SessionGridView(const SessionGridView &) = delete;
  SessionGridView &operator=(const SessionGridView &) = delete;
  SessionGridView(SessionGridView &&) = delete;
  SessionGridView &operator=(SessionGridView &&) = delete;

  [[nodiscard]] Shell *shell() const { return shell_; }
  void setShell(Shell *shell);
  [[nodiscard]] QQuickItem *arrangementView() const { return arrangementView_; }
  void setArrangementView(QQuickItem *view);
  [[nodiscard]] int tilesBuilt() const { return tilesBuilt_; }
  [[nodiscard]] int tileCount() const {
    return static_cast<int>(tiles_.size());
  }
  [[nodiscard]] const TileContent *tile(model::TrackId track) const;
  [[nodiscard]] const Mesh &overlayMesh() const { return overlay_; }
  [[nodiscard]] const Mesh &frameMesh() const { return frame_; }
  [[nodiscard]] const std::vector<Label> &frameLabels() const {
    return frameLabels_;
  }
  [[nodiscard]] const std::vector<Label> &sceneLabels() const {
    return sceneLabels_;
  }

Q_SIGNALS:
  void shellChanged();
  void arrangementViewChanged();
  void statsChanged();

protected:
  void updatePolish() override;
  QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *data) override;
  void geometryChange(const QRectF &newGeometry,
                      const QRectF &oldGeometry) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mouseUngrabEvent() override;
  void wheelEvent(QWheelEvent *event) override;

private:
  /// Where in the arrangement a drag over it would put a clip, if it is
  /// over a track there.
  [[nodiscard]] std::optional<std::pair<model::TrackId, model::TickPosition>>
  arrangementTarget(QPointF scene, Qt::KeyboardModifiers modifiers) const;

  struct Tile {
    TileContent content;
    QPointF origin;
    bool commit{true};
    QSGTransformNode *node{nullptr};
    QSGGeometryNode *geometry{nullptr};
    QSGTextNode *text{nullptr};
  };

  void changed(const model::ChangeSet &changes);
  void invalidateAll();
  void refresh();
  void stateChanged();
  void buildTiles();
  void buildFrame();
  void buildOverlay();
  [[nodiscard]] TilePalette palette() const;
  /// A press, or with `clicks` 2 a double-click.
  void pointerPress(QMouseEvent *event, int clicks);

  QPointer<Shell> shell_;
  QPointer<QQuickItem> arrangementView_;
  std::vector<QMetaObject::Connection> connections_;
  std::map<std::uint64_t, Tile> tiles_;
  std::vector<QSGNode *> doomed_;
  std::set<std::uint64_t> dirtyTracks_;
  bool allDirty_{true};
  int tilesBuilt_{0};
  double builtRow_{0.0};
  TextLayouts text_;
  Mesh frame_;
  std::vector<Label> frameLabels_;
  Mesh side_;
  std::vector<Label> sceneLabels_;
  Mesh overlay_;
  bool frameCommit_{true};
  std::vector<bool> shownSuspension_;
};

} // namespace lina::ui

#endif // LINA_UI_SESSION_VIEW_HPP
