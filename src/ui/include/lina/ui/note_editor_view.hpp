// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_NOTE_EDITOR_VIEW_HPP
#define LINA_UI_NOTE_EDITOR_VIEW_HPP

#include "lina/model/clip.hpp"
#include "lina/ui/mesh.hpp"
#include "lina/ui/scene_text.hpp"
#include "lina/ui/shell.hpp"

#include <QPointer>
#include <QQuickItem>
#include <QtQmlIntegration/qqmlintegration.h>

#include <functional>
#include <map>
#include <vector>

class QSGGeometryNode;
class QSGTransformNode;

namespace lina::ui {

/// One time column of the note editor: the notes in it, every pitch, and
/// their velocity bars.
struct NoteTile {
  /// x from the column's left edge, y from the top of pitch 127.
  Mesh notes;
  /// x as above, y from the top of the velocity lane.
  Mesh velocities;
  int count{0};
};

/// What building a note tile needs.
struct NoteTileInput {
  const std::vector<model::Note> *notes{nullptr};
  double pixelsPerTick{0.0};
  double keyHeight{0.0};
  double laneHeight{0.0};
  QColor colour;
  QColor selected;
  std::function<bool(model::NoteId)> isSelected;
};

/// Builds the tile `column` (of tileWidth pixels counted from position
/// zero): each note in it as a bar in its pitch's row, fainter for softer
/// notes, framed thicker in the selection colour when selected; and under
/// each note's start, a velocity bar as tall as its velocity. A note is
/// drawn, cut to the tile, in every tile it crosses, its frame only at its
/// own ends; its velocity bar only in the tile that holds its start.
void buildNoteTile(const NoteTileInput &input, std::int64_t column,
                   NoteTile &out);

/// The note editor (docs/design/08-midi-clips-and-note-editing.md) as one
/// scene-graph item: a piano keyboard, a ruler with the clip's start, loop
/// range and end, the notes in tiles of time kept between frames, and the
/// velocity lane under them. Everything comes from the shell's
/// ClipEditorController; every pointer event goes to it.
class NoteEditorView : public QQuickItem {
  Q_OBJECT
  QML_ELEMENT
  Q_PROPERTY(lina::ui::Shell *shell READ shell WRITE setShell NOTIFY
                 shellChanged FINAL)
  Q_PROPERTY(int tilesBuilt READ tilesBuilt NOTIFY statsChanged FINAL)
  Q_PROPERTY(int tileCount READ tileCount NOTIFY statsChanged FINAL)

public:
  explicit NoteEditorView(QQuickItem *parent = nullptr);
  ~NoteEditorView() override;

  NoteEditorView(const NoteEditorView &) = delete;
  NoteEditorView &operator=(const NoteEditorView &) = delete;
  NoteEditorView(NoteEditorView &&) = delete;
  NoteEditorView &operator=(NoteEditorView &&) = delete;

  [[nodiscard]] Shell *shell() const { return shell_; }
  void setShell(Shell *shell);
  [[nodiscard]] int tilesBuilt() const { return tilesBuilt_; }
  [[nodiscard]] int tileCount() const {
    return static_cast<int>(tiles_.size());
  }
  [[nodiscard]] const NoteTile *tile(std::int64_t column) const;
  [[nodiscard]] const Mesh &rulerMesh() const { return ruler_; }
  [[nodiscard]] const Mesh &keyboardMesh() const { return keyboard_; }
  [[nodiscard]] const std::vector<Label> &keyLabels() const {
    return keyLabels_;
  }

Q_SIGNALS:
  void shellChanged();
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
    NoteTile content;
    double x{0.0};
    bool commit{true};
    QSGTransformNode *noteNode{nullptr};
    QSGGeometryNode *noteGeometry{nullptr};
    QSGTransformNode *laneNode{nullptr};
    QSGGeometryNode *laneGeometry{nullptr};
  };

  void invalidateAll();
  void refresh();
  void buildTiles();
  void buildFrame();
  /// A press, or with `clicks` 2 a double-click.
  void pointerPress(QMouseEvent *event, int clicks);

  QPointer<Shell> shell_;
  std::vector<QMetaObject::Connection> connections_;
  std::map<std::int64_t, Tile> tiles_;
  std::vector<QSGNode *> doomed_;
  bool allDirty_{true};
  double builtPixelsPerTick_{0.0};
  double builtKey_{0.0};
  int tilesBuilt_{0};
  TextLayouts text_;
  Mesh background_;
  Mesh ruler_;
  std::vector<Label> rulerLabels_;
  Mesh keyboard_;
  std::vector<Label> keyLabels_;
  Mesh overlay_;
};

} // namespace lina::ui

#endif // LINA_UI_NOTE_EDITOR_VIEW_HPP
