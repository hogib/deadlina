// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/level_meter.hpp"

#include "lina/ui/mixer_values.hpp"
#include "lina/ui/object_ids.hpp"

#include <QSGGeometryNode>

#include <algorithm>
#include <utility>

namespace lina::ui {

LevelMeter::LevelMeter(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(ItemHasContents);
}

void LevelMeter::setShell(Shell *shell) {
  if (shell == shell_) {
    return;
  }
  for (const auto &connection : connections_) {
    disconnect(connection);
  }
  connections_.clear();
  shell_ = shell;
  if (shell_ != nullptr) {
    connections_ = {
        connect(shell_->mixer(), &MixerController::metersChanged, this,
                &LevelMeter::follow),
        connect(shell_->appearance(), &Appearance::coloursChanged, this,
                &LevelMeter::polish),
    };
  }
  Q_EMIT targetChanged();
  follow();
  polish();
}

QString LevelMeter::track() const { return idText(track_); }

void LevelMeter::setTrack(const QString &track) {
  const auto id = idFrom<model::TrackId>(track);
  if (id != track_) {
    track_ = id;
    Q_EMIT targetChanged();
    follow();
  }
}

void LevelMeter::follow() {
  const MixerController::Meter now = shell_ == nullptr
                                         ? MixerController::Meter{}
                                         : shell_->mixer()->meter(track_);
  if (now == shown_) {
    return;
  }
  const bool overBefore = std::exchange(shown_, now).over;
  polish();
  if (shown_.over != overBefore) {
    Q_EMIT overChanged();
  }
}

void LevelMeter::updatePolish() {
  mesh_.clear();
  if (shell_ == nullptr) {
    return;
  }
  const Appearance &look = *shell_->appearance();
  const Rgba back = Rgba::from(look.window());
  const Rgba level = Rgba::from(look.accent());
  const Rgba tooMuch = Rgba::from(look.error());
  const double full = meterFullScale();
  // Between the bars and at both sides, room for the part over full scale to
  // be wider.
  const double gap = std::max(1.0, width() / 10.0);
  const double bar = (width() - (3 * gap)) / 2;
  const auto draw = [&](double left, double position) {
    mesh_.rect({left, 0.0, bar, height()}, back);
    const double under = std::min(position, full) * height();
    mesh_.rect({left, height() - under, bar, under}, level);
    const double above = std::max(position - full, 0.0) * height();
    mesh_.rect({left - (gap / 2), height() - (full * height()) - above,
                bar + gap, above},
               tooMuch);
  };
  draw(gap, shown_.left);
  draw((2 * gap) + bar, shown_.right);
  mesh_.rect({0.0, height() * (1.0 - full), width(), 1.0},
             Rgba::from(look.text()));
  update();
}

QSGNode *LevelMeter::updatePaintNode(QSGNode *old,
                                     UpdatePaintNodeData * /*data*/) {
  auto *node = dynamic_cast<QSGGeometryNode *>(old);
  if (node == nullptr) {
    node = makeMeshNode().release();
  }
  mesh_.commit(*node);
  return node;
}

void LevelMeter::geometryChange(const QRectF &newGeometry,
                                const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  polish();
}

} // namespace lina::ui
