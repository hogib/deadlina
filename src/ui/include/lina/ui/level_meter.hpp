// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_LEVEL_METER_HPP
#define LINA_UI_LEVEL_METER_HPP

#include "lina/ui/mesh.hpp"
#include "lina/ui/mixer_controller.hpp"
#include "lina/ui/shell.hpp"

#include <QPointer>
#include <QQuickItem>
#include <QtQmlIntegration/qqmlintegration.h>

#include <vector>

namespace lina::ui {

/// A strip's level meter: two bars, left and right, with a line at full
/// scale. What goes over it is drawn in the error colour and is also wider,
/// so that it does not rest on colour alone. A scene-graph item, drawn again
/// only when what it shows changes.
class LevelMeter : public QQuickItem {
  Q_OBJECT
  QML_ELEMENT
  Q_PROPERTY(lina::ui::Shell *shell READ shell WRITE setShell NOTIFY
                 targetChanged FINAL)
  /// The track's identity as text.
  Q_PROPERTY(QString track READ track WRITE setTrack NOTIFY targetChanged FINAL)
  /// The level has been over full scale since the user last cleared it.
  Q_PROPERTY(bool over READ over NOTIFY overChanged FINAL)

public:
  explicit LevelMeter(QQuickItem *parent = nullptr);

  [[nodiscard]] Shell *shell() const { return shell_; }
  void setShell(Shell *shell);
  [[nodiscard]] QString track() const;
  void setTrack(const QString &track);
  [[nodiscard]] bool over() const { return shown_.over; }

  /// What is drawn, for tests.
  [[nodiscard]] const Mesh &mesh() const { return mesh_; }

Q_SIGNALS:
  void targetChanged();
  void overChanged();

protected:
  void updatePolish() override;
  QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *data) override;
  void geometryChange(const QRectF &newGeometry,
                      const QRectF &oldGeometry) override;

private:
  void follow();

  QPointer<Shell> shell_;
  std::vector<QMetaObject::Connection> connections_;
  model::TrackId track_;
  MixerController::Meter shown_;
  Mesh mesh_;
};

} // namespace lina::ui

#endif // LINA_UI_LEVEL_METER_HPP
