// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/note_editor_view.hpp"

#include "lina/ui/arrangement_tiles.hpp"
#include "lina/ui/clip_editor_controller.hpp"
#include "lina/ui/sg_nodes.hpp"
#include "lina/ui/timeline.hpp"

#include <QCursor>
#include <QQuickWindow>
#include <QSGClipNode>
#include <QSGGeometryNode>
#include <QSGTextNode>
#include <QSGTransformNode>

#include <algorithm>
#include <array>
#include <cmath>

namespace lina::ui {

namespace {

constexpr int highest = ClipEditorController::pitches - 1;
constexpr double maxVelocity = 127.0;
constexpr double barPixels = 6.0;
constexpr double labelSpacing = 48.0;
/// The softest note is drawn this opaque.
constexpr double softest = 0.35;
constexpr double beatLineAlpha = 0.45;

/// Whether a pitch is a black key.
bool black(int pitch) {
  constexpr std::array<bool, 12> pattern{
      false, true,  false, true,  false, false,
      true,  false, true,  false, true,  false,
  };
  return pattern.at(static_cast<std::size_t>(pitch % 12));
}

} // namespace

void buildNoteTile(const NoteTileInput &input, std::int64_t column,
                   NoteTile &out) {
  out.notes.clear();
  out.velocities.clear();
  out.count = 0;
  const double tileLeft = static_cast<double>(column) * tileWidth;
  const double from = tileLeft / input.pixelsPerTick;
  const double to = (tileLeft + tileWidth) / input.pixelsPerTick;
  const Rgba selection = Rgba::from(input.selected);
  const Rgba base = Rgba::from(input.colour);
  const double room = std::max(input.laneHeight - 4.0, 1.0);
  for (const model::Note &note : *input.notes) {
    if (static_cast<double>(note.start.ticks) >= to) {
      break;
    }
    if (static_cast<double>((note.start + note.length).ticks) <= from) {
      continue;
    }
    ++out.count;
    const double x =
        (static_cast<double>(note.start.ticks) * input.pixelsPerTick) -
        tileLeft;
    const double right =
        (static_cast<double>((note.start + note.length).ticks) *
         input.pixelsPerTick) -
        tileLeft;
    const double left = std::max(x, 0.0);
    const double end = std::min(right, tileWidth);
    const double top = (highest - note.pitch) * input.keyHeight;
    const bool selected = input.isSelected(note.id);
    const double strength =
        softest + ((1.0 - softest) * note.velocity / maxVelocity);
    const Rgba fill = selected ? selection : base.faded(strength);
    out.notes.rect(
        {left, top + 1.0, std::max(end - left, 1.0), input.keyHeight - 2.0},
        fill);
    if (selected) {
      const double line = 2.0;
      const Rgba frame = base;
      out.notes.rect({left, top + 1.0, end - left, line}, frame);
      out.notes.rect(
          {left, top + input.keyHeight - 1.0 - line, end - left, line}, frame);
      if (x >= 0.0) {
        out.notes.rect({x, top + 1.0, line, input.keyHeight - 2.0}, frame);
      }
      if (right <= tileWidth) {
        out.notes.rect({right - line, top + 1.0, line, input.keyHeight - 2.0},
                       frame);
      }
    }
    if (x >= 0.0) {
      const double height = note.velocity / maxVelocity * room;
      out.velocities.rect({x, input.laneHeight - 2.0 - height,
                           std::max(std::min(right - x, barPixels), 1.0),
                           height},
                          selected ? selection : base);
    }
  }
}

NoteEditorView::NoteEditorView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(ItemHasContents);
  setAcceptedMouseButtons(Qt::LeftButton);
  setAcceptHoverEvents(true);
  setClip(true);
}

NoteEditorView::~NoteEditorView() = default;

void NoteEditorView::setShell(Shell *shell) {
  if (shell == shell_) {
    return;
  }
  for (const auto &connection : connections_) {
    disconnect(connection);
  }
  connections_.clear();
  shell_ = shell;
  if (shell_ != nullptr) {
    ClipEditorController *editor = shell_->editor();
    connections_ = {
        connect(editor, &ClipEditorController::notesChanged, this,
                &NoteEditorView::invalidateAll),
        connect(editor, &ClipEditorController::selectionChanged, this,
                &NoteEditorView::invalidateAll),
        connect(editor, &ClipEditorController::viewChanged, this,
                &NoteEditorView::refresh),
        connect(editor, &ClipEditorController::draggingChanged, this,
                &NoteEditorView::refresh),
        connect(shell_->appearance(), &Appearance::coloursChanged, this,
                &NoteEditorView::invalidateAll),
        connect(shell_->appearance(), &Appearance::scaleChanged, this,
                &NoteEditorView::invalidateAll),
    };
    editor->setViewport(size());
  }
  invalidateAll();
  Q_EMIT shellChanged();
}

const NoteTile *NoteEditorView::tile(std::int64_t column) const {
  const auto found = tiles_.find(column);
  return found == tiles_.end() ? nullptr : &found->second.content;
}

void NoteEditorView::invalidateAll() {
  allDirty_ = true;
  polish();
}

void NoteEditorView::refresh() { polish(); }

void NoteEditorView::updatePolish() {
  if (shell_ == nullptr) {
    return;
  }
  QFont font = QGuiApplication::font();
  font.setPointSizeF(shell_->appearance()->fontPointSize());
  text_.setFont(font);
  buildTiles();
  buildFrame();
  // Every label a scene graph made anew would fill again.
  std::vector<const std::vector<Label> *> shown;
  shown.push_back(&rulerLabels_);
  shown.push_back(&keyLabels_);
  text_.trim(shown);
  update();
  Q_EMIT statsChanged();
}

void NoteEditorView::buildTiles() {
  const ClipEditorController &editor = *shell_->editor();
  const double ppt = editor.scale().pixelsPerTick();
  if (ppt != builtPixelsPerTick_ || editor.keyHeight() != builtKey_) {
    allDirty_ = true;
    builtPixelsPerTick_ = ppt;
    builtKey_ = editor.keyHeight();
  }
  const double scrolled = editor.scale().left() * ppt;
  const auto first = std::max<std::int64_t>(
      static_cast<std::int64_t>(std::floor(scrolled / tileWidth)) - 1, 0);
  const auto last = static_cast<std::int64_t>(
      std::floor((scrolled + width() - editor.keyboardWidth()) / tileWidth) +
      1);
  const NoteTileInput input{
      .notes = &editor.notes(),
      .pixelsPerTick = ppt,
      .keyHeight = editor.keyHeight(),
      .laneHeight = editor.laneHeight(),
      .colour = shell_->appearance()->accent(),
      .selected = shell_->appearance()->focus(),
      .isSelected =
          [&editor](model::NoteId note) { return editor.isSelected(note); },
  };
  for (std::int64_t column = first; column <= last; ++column) {
    auto [found, made] = tiles_.try_emplace(column);
    Tile &tile = found->second;
    if (made || allDirty_) {
      buildNoteTile(input, column, tile.content);
      tile.commit = true;
      ++tilesBuilt_;
    }
    tile.x = editor.keyboardWidth() +
             (static_cast<double>(column) * tileWidth) - scrolled;
  }
  allDirty_ = false;
  for (auto tile = tiles_.begin(); tile != tiles_.end();) {
    if (tile->first >= first && tile->first <= last) {
      ++tile;
      continue;
    }
    if (tile->second.noteNode != nullptr) {
      doomed_.push_back(tile->second.noteNode);
      doomed_.push_back(tile->second.laneNode);
    }
    tile = tiles_.erase(tile);
  }
}

void NoteEditorView::buildFrame() {
  const ClipEditorController &editor = *shell_->editor();
  const Appearance &look = *shell_->appearance();
  const model::Project &project = shell_->document()->project();
  const double keyboard = editor.keyboardWidth();
  const double ruler = editor.rulerHeight();
  const double bottom = editor.notesBottom();
  const double key = editor.keyHeight();
  background_.clear();
  ruler_.clear();
  rulerLabels_.clear();
  keyboard_.clear();
  keyLabels_.clear();
  overlay_.clear();

  // Rows: black keys' rows darker.
  const auto [low, high] = editor.visiblePitches();
  const Rgba light = Rgba::from(look.surface());
  const Rgba dark = Rgba::from(look.window());
  const Rgba divider = Rgba::from(look.divider());
  for (int pitch = low; pitch < high; ++pitch) {
    const double top = editor.yOf(pitch);
    background_.rect({keyboard, top, width() - keyboard, key},
                     black(pitch) ? dark : light);
    if (pitch % 12 == 0) {
      background_.rect({keyboard, top + key - 1.0, width() - keyboard, 1.0},
                       divider);
    }
    keyboard_.rect({0.0, top, keyboard, key}, black(pitch)
                                                  ? Rgba::from(look.text())
                                                  : Rgba::from(look.raised()));
    keyboard_.rect({0.0, top + key - 1.0, keyboard, 1.0}, divider);
    if (pitch % 12 == 0) {
      // C4 is middle C, MIDI note 60.
      keyLabels_.push_back({
          .position = {2.0, top + ((key - text_.lineHeight()) / 2)},
          .text = QStringLiteral("C%1").arg((pitch / 12) - 1),
          .colour = look.mutedText(),
      });
    }
  }
  // The lane.
  background_.rect({keyboard, bottom, width() - keyboard, height() - bottom},
                   Rgba::from(look.raised()));
  background_.rect({0.0, bottom, width(), 1.0}, divider);

  // The grid, over both.
  TimeScale const scale = editor.scale();
  const auto step =
      gridStepFor(scale, project.timeSignature, Snap::followPixels);
  const double width = this->width() - keyboard;
  const Rgba bar = divider;
  const Rgba beat = divider.faded(beatLineAlpha);
  for (const GridLine &line :
       gridLines(scale, project.timeSignature, step, width)) {
    background_.rect({keyboard + line.x, ruler, 1.0, height() - ruler},
                     line.bar ? bar : beat);
  }

  // The ruler: bar numbers, the loop range, the clip's start and end.
  ruler_.rect({0.0, 0.0, this->width(), ruler}, Rgba::from(look.raised()));
  if (const model::Clip *clip = editor.clip()) {
    const double start = editor.xOf(clip->extent.contentStart);
    const double end =
        editor.xOf(clip->extent.contentStart + clip->extent.length);
    // Past the end of the clip nothing plays.
    QColor beyond = look.window();
    beyond.setAlphaF(0.6F);
    background_.rect({std::max(end, keyboard), ruler,
                      std::max(this->width() - std::max(end, keyboard), 0.0),
                      bottom - ruler},
                     Rgba::from(beyond));
    if (clip->loop.enabled) {
      QColor loop = look.accent();
      loop.setAlphaF(0.35F);
      const double left = editor.xOf(clip->loop.start);
      ruler_.rect({left, ruler / 2, scale.width(clip->loop.length), ruler / 2},
                  Rgba::from(loop));
    }
    const double size = ruler / 2;
    ruler_.triangle({start, ruler - size, size, size},
                    Rgba::from(look.accent()));
    ruler_.rect({end - 1.0, 0.0, 2.0, ruler}, Rgba::from(look.text()));
  }
  for (const BarLabel &label :
       barLabels(scale, project.timeSignature, width, labelSpacing)) {
    ruler_.rect({keyboard + label.x, ruler / 2, 1.0, ruler / 2},
                Rgba::from(look.mutedText()));
    rulerLabels_.push_back({
        .position = {keyboard + label.x + 3.0, 1.0},
        .text = QString::number(label.bar),
        .colour = look.text(),
    });
  }
  ruler_.rect({0.0, ruler - 1.0, this->width(), 1.0}, divider);
  ruler_.rect({0.0, 0.0, keyboard, ruler}, Rgba::from(look.raised()));

  if (const auto band = editor.rubberBand()) {
    QColor fill = look.focus();
    fill.setAlphaF(0.15F);
    overlay_.rect(*band, Rgba::from(fill));
    overlay_.frame(*band, 1.0, Rgba::from(look.focus()));
  }
  text_.prepare(rulerLabels_);
  text_.prepare(keyLabels_);
}

QSGNode *NoteEditorView::updatePaintNode(QSGNode *old,
                                         UpdatePaintNodeData * /*data*/) {
  if (shell_ == nullptr) {
    return old;
  }
  auto *root = dynamic_cast<ViewNodes *>(old);
  if (root == nullptr) {
    root = makeViewNodes(*window()).release();
    for (auto &[column, tile] : tiles_) {
      tile.noteNode = nullptr;
      tile.commit = true;
    }
    doomed_.clear();
  }
  const ClipEditorController &editor = *shell_->editor();
  for (QSGNode *node : doomed_) {
    QSGNode *parent = node->parent();
    destroyChild(*parent, node);
  }
  doomed_.clear();
  const double keyboard = editor.keyboardWidth();
  const double ruler = editor.rulerHeight();
  const double bottom = editor.notesBottom();
  setClipRect(*root->clip,
              QRectF(keyboard, ruler, std::max(width() - keyboard, 0.0),
                     std::max(bottom - ruler, 0.0)));
  setClipRect(*root->laneClip,
              QRectF(keyboard, bottom, std::max(width() - keyboard, 0.0),
                     std::max(height() - bottom, 0.0)));
  for (auto &[column, tile] : tiles_) {
    if (tile.noteNode == nullptr) {
      auto notes = std::make_unique<QSGTransformNode>();
      auto noteGeometry = makeMeshNode();
      tile.noteGeometry = noteGeometry.get();
      notes->appendChildNode(noteGeometry.release());
      tile.noteNode = notes.get();
      root->content->appendChildNode(notes.release());
      auto lane = std::make_unique<QSGTransformNode>();
      auto laneGeometry = makeMeshNode();
      tile.laneGeometry = laneGeometry.get();
      lane->appendChildNode(laneGeometry.release());
      tile.laneNode = lane.get();
      root->laneContent->appendChildNode(lane.release());
    }
    if (tile.commit) {
      tile.content.notes.commit(*tile.noteGeometry);
      tile.content.velocities.commit(*tile.laneGeometry);
      tile.commit = false;
    }
    QMatrix4x4 notes;
    notes.translate(static_cast<float>(tile.x),
                    static_cast<float>(ruler - editor.scrollY()));
    tile.noteNode->setMatrix(notes);
    QMatrix4x4 lane;
    lane.translate(static_cast<float>(tile.x), static_cast<float>(bottom));
    tile.laneNode->setMatrix(lane);
  }
  // The frame is built anew at every polish, which every update follows.
  background_.commit(*root->background);
  ruler_.commit(*root->ruler);
  text_.fill(*root->rulerText, rulerLabels_);
  keyboard_.commit(*root->side);
  text_.fill(*root->sideText, keyLabels_);
  overlay_.commit(*root->overlay);
  return root;
}

void NoteEditorView::geometryChange(const QRectF &newGeometry,
                                    const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (shell_ != nullptr) {
    shell_->editor()->setViewport(newGeometry.size());
  }
  refresh();
}

void NoteEditorView::mousePressEvent(QMouseEvent *event) {
  pointerPress(event, 1);
}

void NoteEditorView::mouseDoubleClickEvent(QMouseEvent *event) {
  pointerPress(event, 2);
}

void NoteEditorView::pointerPress(QMouseEvent *event, int clicks) {
  if (shell_ == nullptr) {
    event->ignore();
    return;
  }
  forceActiveFocus(Qt::MouseFocusReason);
  shell_->editor()->press(event->position(), event->modifiers(), clicks);
  event->accept();
}

void NoteEditorView::mouseMoveEvent(QMouseEvent *event) {
  shell_->editor()->move(event->position(), event->modifiers());
}

void NoteEditorView::mouseReleaseEvent(QMouseEvent *event) {
  shell_->editor()->release(event->position(), event->modifiers());
}

void NoteEditorView::mouseUngrabEvent() {
  if (shell_ != nullptr) {
    shell_->editor()->cancelDrag();
  }
}

void NoteEditorView::hoverMoveEvent(QHoverEvent *event) {
  if (shell_ != nullptr) {
    setCursor(shell_->editor()->cursorAt(event->position()));
  }
}

void NoteEditorView::wheelEvent(QWheelEvent *event) {
  if (shell_ == nullptr) {
    event->ignore();
    return;
  }
  shell_->editor()->wheel(event->angleDelta(), event->position(),
                          event->modifiers());
  event->accept();
}

} // namespace lina::ui
