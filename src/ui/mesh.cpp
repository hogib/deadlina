// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/mesh.hpp"

#include <QSGGeometryNode>
#include <QSGVertexColorMaterial>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace lina::ui {

namespace {

std::uint8_t channel(double value) {
  return static_cast<std::uint8_t>(
      std::lround(std::clamp(value, 0.0, 1.0) * 255.0));
}

} // namespace

Rgba Rgba::from(const QColor &colour) {
  const double alpha = colour.alphaF();
  return {
      .r = channel(colour.redF() * alpha),
      .g = channel(colour.greenF() * alpha),
      .b = channel(colour.blueF() * alpha),
      .a = channel(alpha),
  };
}

Rgba Rgba::faded(double alpha) const {
  const auto scale = [alpha](std::uint8_t value) {
    return channel(static_cast<double>(value) / 255.0 * alpha);
  };
  return {.r = scale(r), .g = scale(g), .b = scale(b), .a = scale(a)};
}

void Mesh::clear() {
  vertices_.clear();
  indices_.clear();
}

QRectF Mesh::quad(std::size_t index) const {
  const auto &first = vertices_.at(index * 4);
  const auto &last = vertices_.at((index * 4) + 3);
  return {QPointF(first.x, first.y), QPointF(last.x, last.y)};
}

Rgba Mesh::colourOf(std::size_t quadIndex) const {
  const auto &vertex = vertices_.at(quadIndex * 4);
  return {.r = vertex.r, .g = vertex.g, .b = vertex.b, .a = vertex.a};
}

void Mesh::push(float x, float y, Rgba colour) {
  QSGGeometry::ColoredPoint2D point{};
  point.set(x, y, colour.r, colour.g, colour.b, colour.a);
  vertices_.push_back(point);
}

void Mesh::rect(const QRectF &area, Rgba colour) {
  if (area.width() <= 0.0 || area.height() <= 0.0) {
    return;
  }
  const auto base = static_cast<std::uint32_t>(vertices_.size());
  const auto left = static_cast<float>(area.left());
  const auto top = static_cast<float>(area.top());
  const auto right = static_cast<float>(area.right());
  const auto bottom = static_cast<float>(area.bottom());
  push(left, top, colour);
  push(right, top, colour);
  push(left, bottom, colour);
  push(right, bottom, colour);
  indices_.insert(indices_.end(),
                  {base, base + 1, base + 2, base + 1, base + 2, base + 3});
}

void Mesh::frame(const QRectF &area, double width, Rgba colour) {
  const double w = std::min({width, area.width() / 2, area.height() / 2});
  rect({area.left(), area.top(), area.width(), w}, colour);
  rect({area.left(), area.bottom() - w, area.width(), w}, colour);
  rect({area.left(), area.top() + w, w, area.height() - (2 * w)}, colour);
  rect({area.right() - w, area.top() + w, w, area.height() - (2 * w)}, colour);
}

void Mesh::triangle(const QRectF &area, Rgba colour) {
  if (area.width() <= 0.0 || area.height() <= 0.0) {
    return;
  }
  const auto base = static_cast<std::uint32_t>(vertices_.size());
  const auto left = static_cast<float>(area.left());
  const auto top = static_cast<float>(area.top());
  const auto right = static_cast<float>(area.right());
  const auto bottom = static_cast<float>(area.bottom());
  const auto middle = static_cast<float>(area.center().y());
  push(left, top, colour);
  push(right, middle, colour);
  push(left, bottom, colour);
  push(right, middle, colour);
  indices_.insert(indices_.end(),
                  {base, base + 1, base + 2, base + 1, base + 2, base + 3});
}

void Mesh::triangleDown(const QRectF &area, Rgba colour) {
  if (area.width() <= 0.0 || area.height() <= 0.0) {
    return;
  }
  const auto base = static_cast<std::uint32_t>(vertices_.size());
  const auto centre = static_cast<float>(area.center().x());
  const auto bottom = static_cast<float>(area.bottom());
  push(static_cast<float>(area.left()), static_cast<float>(area.top()), colour);
  push(static_cast<float>(area.right()), static_cast<float>(area.top()),
       colour);
  push(centre, bottom, colour);
  push(centre, bottom, colour);
  indices_.insert(indices_.end(),
                  {base, base + 1, base + 2, base + 1, base + 2, base + 3});
}

void Mesh::cross(const QRectF &area, double width, Rgba colour) {
  const auto stroke = [this, width, colour](QPointF from, QPointF to) {
    const QPointF along = to - from;
    const double length = std::hypot(along.x(), along.y());
    if (length <= 0.0) {
      return;
    }
    const QPointF side(-along.y() / length * width / 2,
                       along.x() / length * width / 2);
    const auto base = static_cast<std::uint32_t>(vertices_.size());
    for (const QPointF point :
         {from + side, to + side, from - side, to - side}) {
      push(static_cast<float>(point.x()), static_cast<float>(point.y()),
           colour);
    }
    indices_.insert(indices_.end(),
                    {base, base + 1, base + 2, base + 1, base + 2, base + 3});
  };
  stroke(area.topLeft(), area.bottomRight());
  stroke(area.topRight(), area.bottomLeft());
}

void Mesh::diamond(const QRectF &area, Rgba colour) {
  if (area.width() <= 0.0 || area.height() <= 0.0) {
    return;
  }
  const auto base = static_cast<std::uint32_t>(vertices_.size());
  const auto centreX = static_cast<float>(area.center().x());
  const auto centreY = static_cast<float>(area.center().y());
  push(centreX, static_cast<float>(area.top()), colour);
  push(static_cast<float>(area.right()), centreY, colour);
  push(static_cast<float>(area.left()), centreY, colour);
  push(centreX, static_cast<float>(area.bottom()), colour);
  indices_.insert(indices_.end(),
                  {base, base + 1, base + 2, base + 1, base + 2, base + 3});
}

void Mesh::commit(QSGGeometryNode &node) const {
  QSGGeometry *geometry = node.geometry();
  geometry->allocate(static_cast<int>(vertices_.size()),
                     static_cast<int>(indices_.size()));
  if (!vertices_.empty()) {
    std::memcpy(geometry->vertexData(), vertices_.data(),
                vertices_.size() * sizeof(QSGGeometry::ColoredPoint2D));
    std::memcpy(geometry->indexData(), indices_.data(),
                indices_.size() * sizeof(std::uint32_t));
  }
  node.markDirty(QSGNode::DirtyGeometry);
}

std::unique_ptr<QSGGeometryNode> makeMeshNode() {
  auto node = std::make_unique<QSGGeometryNode>();
  auto geometry = std::make_unique<QSGGeometry>(
      QSGGeometry::defaultAttributes_ColoredPoint2D(), 0, 0,
      QSGGeometry::UnsignedIntType);
  geometry->setDrawingMode(QSGGeometry::DrawTriangles);
  geometry->setVertexDataPattern(QSGGeometry::StaticPattern);
  geometry->setIndexDataPattern(QSGGeometry::StaticPattern);
  node->setGeometry(geometry.release());
  node->setFlag(QSGNode::OwnsGeometry);
  auto material = std::make_unique<QSGVertexColorMaterial>();
  material->setFlag(QSGMaterial::Blending, true);
  node->setMaterial(material.release());
  node->setFlag(QSGNode::OwnsMaterial);
  return node;
}

void destroyChild(QSGNode &parent, QSGNode *node) {
  parent.removeChildNode(node);
  // The scene graph hands out plain pointers; this one is ours again now.
  const std::unique_ptr<QSGNode> owned(node);
}

} // namespace lina::ui
