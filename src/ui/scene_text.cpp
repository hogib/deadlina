// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/scene_text.hpp"

#include <QFontMetricsF>
#include <QSGTextNode>
#include <QTextLine>

#include <set>

namespace lina::ui {

void TextLayouts::setFont(const QFont &font) {
  if (font == font_) {
    return;
  }
  font_ = font;
  layouts_.clear();
}

QString TextLayouts::elided(const QString &text, double width) const {
  return QFontMetricsF(font_).elidedText(text, Qt::ElideRight, width);
}

double TextLayouts::lineHeight() const { return QFontMetricsF(font_).height(); }

void TextLayouts::trim(std::span<const std::vector<Label> *const> inUse) {
  if (layouts_.size() <= limit) {
    return;
  }
  std::set<QString> shown;
  for (const std::vector<Label> *labels : inUse) {
    for (const Label &label : *labels) {
      shown.insert(label.text);
    }
  }
  std::erase_if(layouts_, [&shown](const auto &entry) {
    return !shown.contains(entry.first);
  });
}

void TextLayouts::prepare(const std::vector<Label> &labels) {
  for (const Label &label : labels) {
    auto &layout = layouts_[label.text];
    if (layout) {
      continue;
    }
    layout = std::make_unique<QTextLayout>(label.text, font_);
    layout->setCacheEnabled(true);
    layout->beginLayout();
    QTextLine line = layout->createLine();
    line.setPosition({0.0, 0.0});
    layout->endLayout();
  }
}

void TextLayouts::fill(QSGTextNode &node,
                       const std::vector<Label> &labels) const {
  node.clear();
  for (const Label &label : labels) {
    node.setColor(label.colour);
    node.addTextLayout(label.position, layouts_.at(label.text).get());
  }
}

} // namespace lina::ui
