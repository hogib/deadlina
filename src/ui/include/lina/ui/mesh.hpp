// SPDX-License-Identifier: GPL-3.0-or-later
//
// Retained geometry for the heavy views (docs/design/13-architecture.md,
// "The interface", items 1 and 2): coloured quads built on the main thread
// into plain vectors, and copied into a scene-graph node when the view is
// synchronised. A view keeps its meshes between frames and rebuilds only
// those whose content changed.
#ifndef LINA_UI_MESH_HPP
#define LINA_UI_MESH_HPP

#include <QColor>
#include <QRectF>
#include <QSGGeometry>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class QSGGeometryNode;
class QSGNode;

namespace lina::ui {

/// A colour as the vertices carry it: 8 bits a channel, premultiplied by
/// its alpha, as the scene graph's vertex-colour material wants.
struct Rgba {
  std::uint8_t r{0};
  std::uint8_t g{0};
  std::uint8_t b{0};
  std::uint8_t a{255};

  [[nodiscard]] static Rgba from(const QColor &colour);
  /// The same colour with `alpha` (0 to 1) applied on top.
  [[nodiscard]] Rgba faded(double alpha) const;

  friend bool operator==(const Rgba &, const Rgba &) = default;
};

/// An indexed list of triangles with a colour at every vertex. Quads are
/// drawn in the order they were added.
class Mesh {
public:
  void clear();
  [[nodiscard]] bool empty() const { return vertices_.empty(); }
  [[nodiscard]] std::size_t quadCount() const { return vertices_.size() / 4; }
  [[nodiscard]] const std::vector<QSGGeometry::ColoredPoint2D> &
  vertices() const {
    return vertices_;
  }
  [[nodiscard]] const std::vector<std::uint32_t> &indices() const {
    return indices_;
  }
  /// The rectangle of the quad at `index`, for tests.
  [[nodiscard]] QRectF quad(std::size_t index) const;
  [[nodiscard]] Rgba colourOf(std::size_t quadIndex) const;

  /// A filled rectangle; nothing for one without area.
  void rect(const QRectF &area, Rgba colour);
  /// A rectangle's outline, `width` wide, inside it.
  void frame(const QRectF &area, double width, Rgba colour);
  /// A triangle pointing right, filling `area` from its left edge, drawn as
  /// a quad whose right two corners meet.
  void triangle(const QRectF &area, Rgba colour);
  /// A triangle pointing down, its base the top of `area`.
  void triangleDown(const QRectF &area, Rgba colour);
  /// A straight stroke `width` wide; nothing for one without length.
  void line(QPointF from, QPointF to, double width, Rgba colour);
  /// Two strokes `width` wide from corner to corner of `area`: a refusal.
  void cross(const QRectF &area, double width, Rgba colour);
  /// A diamond touching the middle of each side of `area`.
  void diamond(const QRectF &area, Rgba colour);

  /// Copies the mesh into a node's geometry and marks it dirty.
  void commit(QSGGeometryNode &node) const;

private:
  void push(float x, float y, Rgba colour);

  std::vector<QSGGeometry::ColoredPoint2D> vertices_;
  std::vector<std::uint32_t> indices_;
};

/// A node for a mesh, with the vertex-colour material, blending on.
[[nodiscard]] std::unique_ptr<QSGGeometryNode> makeMeshNode();

/// Takes `node` out of `parent` and frees it with everything below it.
void destroyChild(QSGNode &parent, QSGNode *node);

} // namespace lina::ui

#endif // LINA_UI_MESH_HPP
