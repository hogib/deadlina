// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/sg_nodes.hpp"

#include "lina/ui/mesh.hpp"

#include <QQuickWindow>
#include <QSGClipNode>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGTextNode>
#include <QSGTransformNode>

namespace lina::ui {

namespace {

/// Appends `child` to `parent` and returns it, now owned by the parent.
template <class Node>
Node *adopt(QSGNode &parent, std::unique_ptr<Node> child) {
  Node *node = child.get();
  parent.appendChildNode(child.release());
  return node;
}

template <class Node> Node *adopt(QSGNode &parent, Node *made) {
  parent.appendChildNode(made);
  return made;
}

std::unique_ptr<QSGClipNode> makeClipNode() {
  auto clip = std::make_unique<QSGClipNode>();
  auto shape = std::make_unique<QSGGeometry>(
      QSGGeometry::defaultAttributes_Point2D(), 4);
  shape->setDrawingMode(QSGGeometry::DrawTriangleStrip);
  clip->setGeometry(shape.release());
  clip->setFlag(QSGNode::OwnsGeometry);
  clip->setIsRectangular(true);
  return clip;
}

} // namespace

std::unique_ptr<ViewNodes> makeViewNodes(QQuickWindow const &window) {
  auto root = std::make_unique<ViewNodes>();
  root->background = adopt(*root, makeMeshNode());
  root->clip = adopt(*root, makeClipNode());
  root->content = adopt(*root->clip, std::make_unique<QSGNode>());
  root->labels = adopt(*root->clip, std::make_unique<QSGNode>());
  root->pinned = adopt(*root->clip, makeMeshNode());
  root->pinnedText = adopt(*root->clip, window.createTextNode());
  root->laneClip = adopt(*root, makeClipNode());
  root->laneContent = adopt(*root->laneClip, std::make_unique<QSGNode>());
  root->overlay = adopt(*root, makeMeshNode());
  root->ruler = adopt(*root, makeMeshNode());
  root->rulerText = adopt(*root, window.createTextNode());
  root->side = adopt(*root, makeMeshNode());
  root->sideText = adopt(*root, window.createTextNode());
  root->playheadMove = adopt(*root, std::make_unique<QSGTransformNode>());
  root->playhead = adopt(*root->playheadMove, makeMeshNode());
  return root;
}

void setClipRect(QSGClipNode &clip, const QRectF &area) {
  if (clip.clipRect() == area) {
    return;
  }
  QSGGeometry::updateRectGeometry(clip.geometry(), area);
  clip.setClipRect(area);
  clip.markDirty(QSGNode::DirtyGeometry);
}

} // namespace lina::ui
