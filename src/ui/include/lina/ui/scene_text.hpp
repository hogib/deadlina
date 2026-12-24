// SPDX-License-Identifier: GPL-3.0-or-later
//
// Text inside the heavy views: clip names, bar numbers, track and scene
// names. Each piece of text is shaped once into a layout that is kept and
// added again to a text node whenever the geometry around it is rebuilt.
#ifndef LINA_UI_SCENE_TEXT_HPP
#define LINA_UI_SCENE_TEXT_HPP

#include <QColor>
#include <QFont>
#include <QPointF>
#include <QString>
#include <QTextLayout>

#include <map>
#include <memory>
#include <span>
#include <vector>

class QSGTextNode;

namespace lina::ui {

/// One line of text at a place, its top left corner given.
struct Label {
  QPointF position;
  QString text;
  QColor colour;

  friend bool operator==(const Label &, const Label &) = default;
};

/// Shaped lines of text, kept by their text, in one font.
class TextLayouts {
public:
  /// Changing the font forgets every layout.
  void setFont(const QFont &font);
  [[nodiscard]] const QFont &font() const { return font_; }
  /// `text` cut short with an ellipsis to fit `width`; empty when not even
  /// the ellipsis fits.
  [[nodiscard]] QString elided(const QString &text, double width) const;
  /// The height of one line.
  [[nodiscard]] double lineHeight() const;

  /// When more than `limit` layouts are kept, forgets those that no label
  /// in `inUse` shows, so that a long session does not grow without end.
  /// `inUse` must hold every label a view may fill a text node with: a
  /// scene graph made anew fills every one of them again.
  void trim(std::span<const std::vector<Label> *const> inUse);
  /// Shapes every label that has not been shaped yet. On the main thread.
  void prepare(const std::vector<Label> &labels);
  /// Replaces what `node` shows with `labels`, all prepared and kept by every
  /// trim since. While the main thread is blocked (the scene graph's
  /// synchronisation).
  void fill(QSGTextNode &node, const std::vector<Label> &labels) const;

  [[nodiscard]] std::size_t size() const { return layouts_.size(); }

private:
  static constexpr std::size_t limit = 8'192;

  QFont font_;
  std::map<QString, std::unique_ptr<QTextLayout>> layouts_;
};

} // namespace lina::ui

#endif // LINA_UI_SCENE_TEXT_HPP
