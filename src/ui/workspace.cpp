// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/workspace.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace lina::ui {

Workspace::Workspace(QObject *parent) : QObject(parent) {}

bool Workspace::isShowing(Pane pane) const {
  if (pane == Pane::Clip) {
    return clipVisible_;
  }
  return pane == Pane::Session ? sessionVisible() : arrangementVisible();
}

std::vector<Workspace::Pane> Workspace::showing() const {
  std::vector<Pane> panes;
  for (const Pane pane : {Pane::Session, Pane::Arrangement, Pane::Clip}) {
    if (isShowing(pane)) {
      panes.push_back(pane);
    }
  }
  return panes;
}

void Workspace::setClipVisible(bool visible) {
  if (visible == clipVisible_) {
    return;
  }
  clipVisible_ = visible;
  Q_EMIT clipVisibleChanged();
  if (!visible && focusedPane_ == Pane::Clip) {
    focusedPane_ = showing().front();
    Q_EMIT focusedPaneChanged();
    Q_EMIT focusReturned();
  }
}

void Workspace::setDetail(Detail detail) {
  if (detail != detail_) {
    detail_ = detail;
    Q_EMIT detailChanged();
    if (focusedPane_ == Pane::Clip) {
      // The keys go to what the strip shows now.
      Q_EMIT focusReturned();
    }
  }
}

void Workspace::setMixerVisible(bool visible) {
  if (visible && !sessionVisible()) {
    setViews(Views::Both);
  }
  if (visible != mixerVisible_) {
    mixerVisible_ = visible;
    Q_EMIT mixerVisibleChanged();
  }
}

void Workspace::setBrowserVisible(bool visible) {
  if (visible) {
    setDetail(Detail::DeviceChain);
    setFocusedPane(Pane::Clip);
  }
  if (visible != browserVisible_) {
    browserVisible_ = visible;
    Q_EMIT browserVisibleChanged();
  }
  if (visible) {
    Q_EMIT browserShown();
  } else if (focusedPane_ == Pane::Clip) {
    // Its search may have had them.
    Q_EMIT focusReturned();
  }
}

void Workspace::setFocusedPane(Pane pane) {
  if (pane == Pane::Clip) {
    setClipVisible(true);
  } else if (!isShowing(pane)) {
    setViews(Views::Both);
  }
  if (pane != focusedPane_) {
    focusedPane_ = pane;
    Q_EMIT focusedPaneChanged();
  }
  Q_EMIT focusReturned();
}

void Workspace::focusNextPane() { stepPane(1); }

void Workspace::focusPreviousPane() { stepPane(-1); }

void Workspace::stepPane(int direction) {
  const std::vector<Pane> panes = showing();
  if (panes.size() == 1) {
    // One pane showing, which takes the keys back.
    Q_EMIT focusReturned();
    return;
  }
  const auto at = std::ranges::find(panes, focusedPane_) - panes.begin();
  const auto count = static_cast<std::ptrdiff_t>(panes.size());
  setFocusedPane(
      panes.at(static_cast<std::size_t>((at + direction + count) % count)));
}

void Workspace::setViews(Views views) {
  if (views == views_) {
    return;
  }
  views_ = views;
  Q_EMIT viewsChanged();
  if (!isShowing(focusedPane_)) {
    focusedPane_ = sessionVisible() ? Pane::Session : Pane::Arrangement;
    Q_EMIT focusedPaneChanged();
    Q_EMIT focusReturned();
  }
}

bool Workspace::sessionVisible() const {
  return views_ != Views::ArrangementOnly;
}

bool Workspace::arrangementVisible() const {
  return views_ != Views::SessionOnly;
}

void Workspace::setSplit(double split) {
  if (!std::isfinite(split)) {
    return;
  }
  split = std::clamp(split, minimumSplit, maximumSplit);
  if (split != split_) {
    split_ = split;
    Q_EMIT splitChanged();
  }
}

double Workspace::splitAfterDrag(double fromSplit, double pixelsDown,
                                 double height) const {
  if (!(height > 0.0) || !std::isfinite(pixelsDown)) {
    return split_;
  }
  return std::clamp(fromSplit + (pixelsDown / height), minimumSplit,
                    maximumSplit);
}

void Workspace::beginDividerDrag() {
  if (!dragStart_) {
    dragStart_ = split_;
    Q_EMIT dividerDraggingChanged();
  }
}

void Workspace::dragDivider(double pixelsDown, double height) {
  if (dragStart_) {
    setSplit(splitAfterDrag(*dragStart_, pixelsDown, height));
  }
}

void Workspace::endDividerDrag() {
  if (dragStart_) {
    dragStart_.reset();
    Q_EMIT dividerDraggingChanged();
  }
}

void Workspace::cancelDividerDrag() {
  if (const std::optional<double> start =
          std::exchange(dragStart_, std::nullopt)) {
    setSplit(*start);
    Q_EMIT dividerDraggingChanged();
  }
}

void Workspace::moveDivider(int steps) {
  setSplit(split_ + (steps * splitStep));
}

void Workspace::resetDivider() { setSplit(defaultSplit); }

void Workspace::showHelp(const QString &title, const QString &text) {
  setHelp(title, text);
}

void Workspace::clearHelp(const QString &title) {
  if (title == helpTitle_) {
    setHelp({}, {});
  }
}

void Workspace::setHelp(const QString &title, const QString &text) {
  if (title != helpTitle_ || text != helpText_) {
    helpTitle_ = title;
    helpText_ = text;
    Q_EMIT helpChanged();
  }
}

void Workspace::returnFocus() { Q_EMIT focusReturned(); }

} // namespace lina::ui
