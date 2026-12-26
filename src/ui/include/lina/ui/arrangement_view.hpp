// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_ARRANGEMENT_VIEW_HPP
#define LINA_UI_ARRANGEMENT_VIEW_HPP

#include "lina/model/change_set.hpp"
#include "lina/model/ids.hpp"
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

class QSGClipNode;
class QSGGeometryNode;
class QSGTextNode;
class QSGTransformNode;

namespace lina::ui {

class ViewNodes;

/// The arrangement's timeline (docs/design/06-arrangement-workflow.md): the
/// ruler with bar numbers, the start marker and the loop range; a lane per
/// track with the grid; the clips with their names and waveforms; the
/// playhead. One scene-graph item for all of it
/// (docs/design/13-architecture.md, "The interface"): clips are built into
/// tiles of one track by tileWidth pixels (arrangement_tiles.hpp), kept
/// between frames and moved with transforms; only tiles that come into
/// sight or whose track an edit touched are built again, on the main thread
/// while polishing, and the synchronisation only copies them. The playhead
/// is a transform of its own and moves without any rebuilding.
///
/// Everything it draws comes from the shell's ArrangementController and
/// the document; every pointer event goes to the controller.
class ArrangementView : public QQuickItem {
  Q_OBJECT
  QML_ELEMENT
  Q_PROPERTY(lina::ui::Shell *shell READ shell WRITE setShell NOTIFY
                 shellChanged FINAL)
  /// The session's grid, onto which clips can be dragged.
  Q_PROPERTY(QQuickItem *sessionView READ sessionView WRITE setSessionView
                 NOTIFY sessionViewChanged FINAL)
  /// For tests and benches: tiles built since the item was made, tiles kept
  /// now, and the clips in them.
  Q_PROPERTY(int tilesBuilt READ tilesBuilt NOTIFY statsChanged FINAL)
  Q_PROPERTY(int tileCount READ tileCount NOTIFY statsChanged FINAL)
  Q_PROPERTY(int clipsShown READ clipsShown NOTIFY statsChanged FINAL)
  Q_PROPERTY(int labelCount READ labelCount NOTIFY statsChanged FINAL)

public:
  explicit ArrangementView(QQuickItem *parent = nullptr);
  ~ArrangementView() override;

  ArrangementView(const ArrangementView &) = delete;
  ArrangementView &operator=(const ArrangementView &) = delete;
  ArrangementView(ArrangementView &&) = delete;
  ArrangementView &operator=(ArrangementView &&) = delete;

  [[nodiscard]] Shell *shell() const { return shell_; }
  void setShell(Shell *shell);

  [[nodiscard]] QQuickItem *sessionView() const { return sessionView_; }
  void setSessionView(QQuickItem *view);
  [[nodiscard]] int tilesBuilt() const { return tilesBuilt_; }
  [[nodiscard]] int tileCount() const {
    return static_cast<int>(tiles_.size());
  }
  [[nodiscard]] int clipsShown() const;
  [[nodiscard]] int labelCount() const;
  /// The content of a tile kept now, or null; for tests.
  [[nodiscard]] const TileContent *tile(TileKey key) const;
  [[nodiscard]] const TileContent *laneTile(const LaneTileKey &key) const;
  /// The ruler and lane backgrounds as last built; for tests.
  [[nodiscard]] const Mesh &backgroundMesh() const { return background_; }
  [[nodiscard]] const Mesh &rulerMesh() const { return ruler_; }
  [[nodiscard]] const Mesh &overlayMesh() const { return overlay_; }
  [[nodiscard]] const std::vector<Label> &rulerLabels() const {
    return rulerLabels_;
  }
  /// Names of clips whose start has scrolled off to the left, shown at the
  /// left edge.
  [[nodiscard]] const std::vector<Label> &pinnedLabels() const {
    return pinnedLabels_;
  }
  /// The playhead's place, from the left edge of the item.
  [[nodiscard]] double playheadX() const;

Q_SIGNALS:
  void shellChanged();
  void sessionViewChanged();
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
  void hoverMoveEvent(QHoverEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;

private:
  struct Tile {
    TileContent content;
    QPointF origin;
    bool commit{true};
    /// Owned by the scene graph; null until the first synchronisation.
    QSGTransformNode *node{nullptr};
    QSGGeometryNode *geometry{nullptr};
    /// The labels, moved with the tile but above every tile's body.
    QSGTransformNode *labelNode{nullptr};
    QSGTextNode *text{nullptr};
  };

  void connectShell();
  void changed(const model::ChangeSet &changes);
  void invalidateTrack(std::uint64_t track);
  void invalidateAll();
  void viewChanged();
  void selectionChanged();
  void pointSelectionChanged();
  [[nodiscard]] QPointF lanePoint(QPointF point) const;
  /// A press, or with `clicks` 2 a double-click.
  void pointerPress(QMouseEvent *event, int clicks);
  [[nodiscard]] TileInput tileInput() const;
  void buildTiles();
  void buildLaneTiles();
  /// The columns of tiles in sight, and one more on each side.
  [[nodiscard]] std::pair<std::int64_t, std::int64_t> wantedColumns() const;
  /// Drops the tiles that are not wanted any more.
  template <class Key>
  void keepOnly(std::map<Key, Tile> &tiles, const std::set<Key> &wanted);
  void synchronise(Tile &tile, ViewNodes &nodes);
  void buildDragText();
  void buildBackground();
  void buildRuler();
  void buildOverlay();
  void buildPinned();

  /// The slot of the session a drag over it would put a clip in.
  [[nodiscard]] std::optional<model::SlotId> sessionTarget(QPointF scene) const;

  QPointer<Shell> shell_;
  QPointer<QQuickItem> sessionView_;
  std::vector<QMetaObject::Connection> connections_;
  std::map<TileKey, Tile> tiles_;
  std::map<LaneTileKey, Tile> laneTiles_;
  /// Nodes of tiles that went, freed at the next synchronisation.
  std::vector<QSGNode *> doomed_;
  std::set<std::uint64_t> dirtyTracks_;
  /// Tracks whose automation lanes are to be built again.
  std::set<std::uint64_t> dirtyLanes_;
  bool allLanesDirty_{true};
  std::vector<model::ClipId> shownSelection_;
  AutomationLanes::Selection shownPoints_;
  double builtPixelsPerTick_{0.0};
  double builtRowHeight_{0.0};
  bool allDirty_{true};
  bool viewDirty_{true};
  bool resetNodes_{false};
  int tilesBuilt_{0};
  TextLayouts text_;
  Mesh background_;
  Mesh ruler_;
  std::vector<Label> rulerLabels_;
  Mesh overlay_;
  Mesh pinned_;
  std::vector<Label> pinnedLabels_;
  bool backgroundCommit_{true};
  bool overlayCommit_{true};
};

} // namespace lina::ui

#endif // LINA_UI_ARRANGEMENT_VIEW_HPP
