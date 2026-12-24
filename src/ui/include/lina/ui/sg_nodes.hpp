// SPDX-License-Identifier: GPL-3.0-or-later
//
// The fixed node tree every heavy view draws into, from back to front: the
// background, the content (tiles, clipped to the content area), a second
// clipped area for content that scrolls on its own (the note editor's
// velocity lane), an overlay (rubber band, states), a ruler strip along the top
// and a side strip along the left with their text, and a playhead that moves by
// its transform.
#ifndef LINA_UI_SG_NODES_HPP
#define LINA_UI_SG_NODES_HPP

#include <QRectF>
#include <QSGNode>

#include <memory>

class QQuickWindow;
class QSGClipNode;
class QSGGeometryNode;
class QSGTextNode;
class QSGTransformNode;

namespace lina::ui {

/// The root of a view's nodes, holding the nodes below it by name. The
/// scene graph owns every one of them.
class ViewNodes final : public QSGNode {
public:
  QSGGeometryNode *background{nullptr};
  QSGClipNode *clip{nullptr};
  /// Inside the clip: tiles go here, and above every tile's body the tiles'
  /// labels, then labels pinned to the visible edge over their background.
  QSGNode *content{nullptr};
  QSGNode *labels{nullptr};
  QSGGeometryNode *pinned{nullptr};
  QSGTextNode *pinnedText{nullptr};
  QSGClipNode *laneClip{nullptr};
  QSGNode *laneContent{nullptr};
  QSGGeometryNode *overlay{nullptr};
  QSGGeometryNode *ruler{nullptr};
  QSGTextNode *rulerText{nullptr};
  QSGGeometryNode *side{nullptr};
  QSGTextNode *sideText{nullptr};
  QSGTransformNode *playheadMove{nullptr};
  QSGGeometryNode *playhead{nullptr};
  /// The height the playhead was built for.
  double playheadHeight{-1.0};
};

[[nodiscard]] std::unique_ptr<ViewNodes>
makeViewNodes(QQuickWindow const &window);

/// Clips to `area`, marking the node dirty only when it changed.
void setClipRect(QSGClipNode &clip, const QRectF &area);

} // namespace lina::ui

#endif // LINA_UI_SG_NODES_HPP
