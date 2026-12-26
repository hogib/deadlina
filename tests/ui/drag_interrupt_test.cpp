// SPDX-License-Identifier: GPL-3.0-or-later
//
// Drags of clips, notes and automation points with something else coming
// between: a save, a question that is cancelled, undo, Delete or another
// selection, before the first move and after it. The pointer goes on, is
// released, and an arrow key follows, as they do when a hand is on each.
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "support/builders.hpp"

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace model = lina::model;
namespace ui = lina::ui;
using model::testing::beat;
using model::testing::beats;

namespace {

constexpr auto none = Qt::NoModifier;
constexpr auto ctrl = Qt::ControlModifier;

enum class Between : std::uint8_t { Save, Question, Undo, Delete, Deselect };

struct Interruption {
  std::string name;
  Between what;
};

const std::vector<Interruption> &interruptions() {
  static const std::vector<Interruption> all{
      {.name = "save", .what = Between::Save},
      {.name = "cancelled question", .what = Between::Question},
      {.name = "undo", .what = Between::Undo},
      {.name = "delete", .what = Between::Delete},
      {.name = "deselect", .what = Between::Deselect},
  };
  return all;
}

/// A drag of one kind: where it is pressed, two places it is moved to, and
/// what it is over when it leaves its own view.
struct DragCase {
  std::string name;
  QPointF from;
  QPointF first;
  QPointF second;
  Qt::KeyboardModifiers modifiers{none};
  /// Draws a rubber band: it changes the selection, not the project.
  bool band{false};
  /// Goes to the other view instead of `first` and `second`.
  bool across{false};
};

/// Two MIDI tracks with two scenes. The clips and notes that are dragged are
/// what the last step before the drag added, so that undo takes them away.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::Shell shell{playback, files, "LINA test"};
  ui::DocumentController &document{*shell.document()};

  Rig() {
    REQUIRE(shell.run("track.addMidi"));
    REQUIRE(shell.run("track.addMidi"));
    shell.session()->addScene();
    shell.session()->addScene();
    shell.session()->clearSelection();
    shell.arrangement()->setViewport({800.0, 300.0});
    shell.session()->setViewport({800.0, 300.0});
    shell.editor()->setViewport({800.0, 400.0});
  }

  [[nodiscard]] const model::Project &project() const {
    return document.project();
  }
  [[nodiscard]] const model::Track &track(std::size_t index) const {
    return project().tracks.at(index);
  }

  /// Everything a selection may name.
  [[nodiscard]] bool selectionsAreThere() {
    const auto clipThere = [&](model::ClipId id) {
      return model::findClip(project(), id).clip != nullptr;
    };
    const auto slotThere = [&](model::SlotId id) {
      return model::findSlot(project(), id).slot != nullptr;
    };
    const auto noteThere = [&](model::NoteId id) {
      return std::ranges::contains(shell.editor()->notes(), id,
                                   &model::Note::id);
    };
    const auto pointsThere = [&](const auto &chosen) {
      const auto *envelope =
          model::findEnvelope(project(), chosen.first).envelope;
      return envelope != nullptr &&
             std::ranges::all_of(chosen.second, [&](const auto &point) {
               return std::ranges::contains(envelope->points, point);
             });
    };
    return std::ranges::all_of(shell.arrangement()->lanes()->selection(),
                               pointsThere) &&
           std::ranges::all_of(shell.arrangement()->selection(), clipThere) &&
           std::ranges::all_of(shell.session()->selection(), slotThere) &&
           std::ranges::all_of(shell.editor()->selection(), noteThere);
  }
};

/// What a view's controller does with a drag and the keys.
template <typename Controller> struct Hands {
  Controller *controller;
  /// Takes the drag to the other view, to the first or the second place.
  std::function<void(bool second)> across;
  std::function<void()> arrow;
};

template <typename Controller>
void moveOn(const Hands<Controller> &hands, const DragCase &drag, bool second) {
  if (drag.across) {
    hands.across(second);
  } else {
    hands.controller->move(second ? drag.second : drag.first, drag.modifiers);
  }
}

template <typename Controller>
void interrupt(Rig &rig, Controller &controller, Between what) {
  switch (what) {
  case Between::Save:
    rig.document.save();
    break;
  case Between::Question:
    rig.document.requestNew();
    REQUIRE(rig.document.prompt()->active());
    rig.document.prompt()->answer(2);
    break;
  case Between::Undo:
    rig.document.undo();
    break;
  case Between::Delete:
    controller.deleteSelection();
    break;
  case Between::Deselect:
    controller.clearSelection();
    break;
  }
}

/// One drag with one thing coming between, before its first move or after.
template <typename Controller>
void play(Rig &rig, const Hands<Controller> &hands, const DragCase &drag,
          Between what, bool started) {
  Controller &controller = *hands.controller;
  controller.press(drag.from, drag.modifiers, 1);
  REQUIRE(controller.dragging());
  if (started) {
    moveOn(hands, drag, false);
    REQUIRE(rig.document.inGesture() == !drag.band);
  }
  interrupt(rig, controller, what);
  const bool ends = what == Between::Save || what == Between::Question;
  // A gesture that ended ends its drag, and so does losing what was pressed.
  // Nothing else gets into a gesture.
  const bool over = !drag.band && started == ends;
  CHECK(controller.dragging() == !over);
  CHECK(rig.selectionsAreThere());
  const model::Project kept = rig.project();
  moveOn(hands, drag, true);
  CHECK(rig.document.inGesture() == (!over && !drag.band));
  controller.release(drag.second, drag.modifiers);
  CHECK(!controller.dragging());
  CHECK(!rig.document.inGesture());
  if (over || drag.band) {
    CHECK(rig.project() == kept);
  } else {
    CHECK(rig.project() != kept);
  }
  CHECK(rig.selectionsAreThere());
  hands.arrow();
  CHECK(!rig.document.inGesture());
  CHECK(rig.selectionsAreThere());
}

/// One drag that comes to its first move while somebody else's gesture is
/// under way, begun before the press or after it. The drag has no step of its
/// own then, and leaves the other one alone.
template <typename Controller>
void playDuring(Rig &rig, const Hands<Controller> &hands, const DragCase &drag,
                bool pressedBefore) {
  Controller &controller = *hands.controller;
  const auto press = [&] { controller.press(drag.from, drag.modifiers, 1); };
  if (pressedBefore) {
    press();
  }
  REQUIRE(rig.document.beginGesture("Other"));
  REQUIRE(rig.document.applyInGesture(model::SetTrackProperty{
      .track = rig.track(1).id,
      .property = model::VolumeValue{-3.0},
  }));
  const model::Project kept = rig.project();
  if (!pressedBefore) {
    press();
  }
  moveOn(hands, drag, false);
  CHECK(controller.dragging() == drag.band);
  moveOn(hands, drag, true);
  CHECK(rig.project() == kept);
  controller.release(drag.second, drag.modifiers);
  CHECK(!controller.dragging());
  CHECK(rig.project() == kept);
  CHECK(rig.selectionsAreThere());
  REQUIRE(rig.document.inGesture());
  rig.document.endGesture();
  CHECK(rig.project() == kept);
  CHECK(rig.document.undoText() == "Undo Other");
  // The next drag is one like any other.
  press();
  REQUIRE(controller.dragging());
  moveOn(hands, drag, false);
  CHECK(rig.document.inGesture() == !drag.band);
  moveOn(hands, drag, true);
  controller.release(drag.second, drag.modifiers);
  CHECK(!controller.dragging());
  CHECK(!rig.document.inGesture());
  CHECK((rig.project() == kept) == drag.band);
}

/// Every drag with every interruption at both moments, and during another
/// gesture, each on a project of its own.
template <typename Controller>
void playAll(const std::vector<DragCase> &drags,
             const std::function<void(Rig &, bool band)> &fill,
             const std::function<Hands<Controller>(Rig &)> &handsFor) {
  for (const DragCase &drag : drags) {
    for (const bool pressedBefore : {false, true}) {
      DYNAMIC_SECTION(
          drag.name << (pressedBefore ? ", pressed before" : ", pressed during")
                    << " another gesture") {
        Rig rig;
        fill(rig, drag.band);
        playDuring(rig, handsFor(rig), drag, pressedBefore);
      }
    }
    for (const Interruption &each : interruptions()) {
      for (const bool started : {false, true}) {
        DYNAMIC_SECTION(drag.name << ", " << each.name
                                  << (started ? " after" : " before")
                                  << " the first move") {
          Rig rig;
          fill(rig, drag.band);
          play(rig, handsFor(rig), drag, each.what, started);
        }
      }
    }
  }
}

model::Clip midiClip(std::int64_t at, std::int64_t length) {
  return model::testing::makeMidiClip(beat(at), beats(length));
}

} // namespace

TEST_CASE("a drag of clips in the arrangement ends with its gesture or its "
          "clip",
          "[ui][interrupt]") {
  // 24 pixels a beat, tracks 56 tall; a clip from beat 0 to 4 on the first
  // track is grabbed.
  using Controller = ui::ArrangementController;
  playAll<Controller>(
      {
          {
              .name = "move",
              .from = {48, 10},
              .first = {96, 10},
              .second = {144, 66},
          },
          {
              .name = "copy",
              .from = {48, 10},
              .first = {192, 10},
              .second = {240, 10},
              .modifiers = ctrl,
          },
          {
              .name = "trim start",
              .from = {2, 10},
              .first = {26, 10},
              .second = {50, 10},
          },
          {
              .name = "trim end",
              .from = {94, 10},
              .first = {118, 10},
              .second = {142, 10},
          },
          {
              .name = "band",
              .from = {400, 100},
              .first = {200, 40},
              .second = {20, 5},
              .modifiers = ctrl,
              .band = true,
          },
          {
              .name = "to the session",
              .from = {48, 10},
              .first = {48, 10},
              .second = {48, 10},
              .across = true,
          },
      },
      [](Rig &rig, bool band) {
        REQUIRE(rig.document.perform(
            "clip", model::AddClip{.container = rig.track(0).id,
                                   .clip = midiClip(0, 4)}));
        if (band) {
          // A band drawn with Ctrl adds to these.
          rig.shell.arrangement()->selectAll();
        }
      },
      [](Rig &rig) {
        auto &arrangement = *rig.shell.arrangement();
        return Hands<Controller>{
            .controller = &arrangement,
            .across =
                [&rig, &arrangement](bool second) {
                  arrangement.dragToSession(
                      rig.track(0).slots.at(second ? 1 : 0).id);
                  // The views ask while they draw.
                  static_cast<void>(arrangement.sessionHint());
                },
            .arrow = [&arrangement] { arrangement.nudge(1); },
        };
      });
}

TEST_CASE("a drag of automation points ends with its gesture or its point",
          "[ui][interrupt][automation]") {
  // The volume lane under the first track, from 56 to 112: the point at beat
  // 2 is grabbed.
  using Controller = ui::ArrangementController;
  const double top = 56.0;
  const ui::LaneScale scale(
      {
          .target = model::MixerTarget{model::MixerParameter::Volume},
          .name = {},
          .low = model::silenceDb,
          .high = model::maxVolumeDb,
          .choices = {},
      },
      56.0);
  const double y = top + scale.y(-10.0);
  playAll<Controller>(
      {
          {
              .name = "move",
              .from = {48, y},
              .first = {96, y},
              .second = {120, y - 12},
          },
          {
              .name = "copy",
              .from = {48, y},
              .first = {96, y},
              .second = {120, y - 12},
              .modifiers = ctrl,
          },
          {
              .name = "band",
              .from = {400, top + 50},
              .first = {200, top + 30},
              .second = {20, top + 2},
              .modifiers = ctrl,
              .band = true,
          },
      },
      [](Rig &rig, bool band) {
        rig.shell.arrangement()->lanes()->toggle(0);
        model::Envelope envelope;
        envelope.target = model::MixerTarget{model::MixerParameter::Volume};
        envelope.points = {{.time = beat(2), .value = -10.0}};
        REQUIRE(rig.document.perform(
            "envelope", model::AddEnvelope{.track = rig.track(0).id,
                                           .envelope = envelope}));
        if (band) {
          rig.shell.arrangement()->lanes()->selectAll();
        }
      },
      [](Rig &rig) {
        auto &arrangement = *rig.shell.arrangement();
        return Hands<Controller>{
            .controller = &arrangement,
            .across = {},
            .arrow = [&arrangement] { arrangement.nudge(1); },
        };
      });
}

TEST_CASE("a drag of clips in the session ends with its gesture or its clip",
          "[ui][interrupt]") {
  // Scene column 112, columns 112 wide, header 40, rows 28; the clip in the
  // first slot is grabbed.
  using Controller = ui::SessionController;
  playAll<Controller>(
      {
          {
              .name = "move",
              .from = {168, 54},
              .first = {168, 82},
              .second = {280, 54},
          },
          {
              .name = "copy",
              .from = {168, 54},
              .first = {168, 82},
              .second = {280, 54},
              .modifiers = ctrl,
          },
          {
              .name = "band",
              .from = {280, 82},
              .first = {200, 82},
              .second = {168, 54},
              .modifiers = ctrl,
              .band = true,
          },
          {
              .name = "to the arrangement",
              .from = {168, 54},
              .first = {168, 54},
              .second = {168, 54},
              .across = true,
          },
      },
      [](Rig &rig, bool band) {
        // As one step with the slot itself, so that undo takes the slot of a
        // selection away too.
        if (band) {
          rig.shell.session()->addScene();
          rig.shell.session()->clearSelection();
          rig.shell.session()->select({rig.track(0).slots.back().id});
          return;
        }
        REQUIRE(rig.document.perform(
            "clip", model::AddClip{.container = rig.track(0).slots.front().id,
                                   .clip = midiClip(0, 4)}));
      },
      [](Rig &rig) {
        auto &session = *rig.shell.session();
        return Hands<Controller>{
            .controller = &session,
            .across =
                [&rig, &session](bool second) {
                  session.dragToArrangement(
                      std::pair{rig.track(1).id, beat(second ? 8 : 4)});
                  static_cast<void>(session.arrangementHint());
                },
            .arrow =
                [&session] {
                  session.newMidiClip();
                  session.moveSelection(0, 1);
                },
        };
      });
}

TEST_CASE("a drag of notes ends with its gesture or its note",
          "[ui][interrupt]") {
  // Keyboard 48 wide, ruler 24, 48 pixels a beat, keys 12 tall with pitch 84
  // on top, the velocity lane below 336; a note of pitch 72 from beat 2 to 4
  // is grabbed.
  using Controller = ui::ClipEditorController;
  playAll<Controller>(
      {
          {
              .name = "move",
              .from = {192, 174},
              .first = {240, 174},
              .second = {288, 150},
          },
          {
              .name = "copy",
              .from = {192, 174},
              .first = {336, 174},
              .second = {336, 150},
              .modifiers = ctrl,
          },
          {
              .name = "start",
              .from = {146, 174},
              .first = {170, 174},
              .second = {194, 174},
          },
          {
              .name = "end",
              .from = {238, 174},
              .first = {262, 174},
              .second = {286, 174},
          },
          {
              .name = "velocity",
              .from = {146, 380},
              .first = {146, 370},
              .second = {146, 350},
          },
          {
              .name = "band",
              .from = {500, 300},
              .first = {300, 200},
              .second = {100, 100},
              .modifiers = ctrl,
              .band = true,
          },
      },
      [](Rig &rig, bool band) {
        REQUIRE(rig.document.perform(
            "clip", model::AddClip{.container = rig.track(0).id,
                                   .clip = midiClip(0, 16)}));
        const model::ClipId clip = rig.track(0).arrangement.front().id;
        rig.shell.editor()->open(clip);
        REQUIRE(rig.document.perform(
            "note", model::AddNotes{.clip = clip,
                                    .notes = {model::testing::makeNote(
                                        72, beat(2), beats(2))}}));
        if (band) {
          rig.shell.editor()->selectAll();
        }
      },
      [](Rig &rig) {
        auto &editor = *rig.shell.editor();
        return Hands<Controller>{
            .controller = &editor,
            .across = {},
            .arrow = [&editor] { editor.nudge(1); },
        };
      });
}

TEST_CASE("whatever comes after a drawn note leaves the pointer nothing to "
          "drag",
          "[ui][interrupt]") {
  for (const Interruption &each : interruptions()) {
    DYNAMIC_SECTION(each.name) {
      Rig rig;
      REQUIRE(rig.document.perform("clip",
                                   model::AddClip{.container = rig.track(0).id,
                                                  .clip = midiClip(0, 16)}));
      auto &editor = *rig.shell.editor();
      editor.open(rig.track(0).arrangement.front().id);
      editor.press({192, 174}, none, 2);
      REQUIRE(editor.notes().size() == 1);
      interrupt(rig, editor, each.what);
      const model::Project kept = rig.project();
      editor.move({288, 150}, none);
      editor.release({288, 150}, none);
      CHECK(rig.project() == kept);
      CHECK(!editor.dragging());
      editor.nudge(1);
      CHECK(rig.selectionsAreThere());
    }
  }
}

TEST_CASE("somebody else's gesture leaves a press and a band alone",
          "[ui][interrupt]") {
  // As when a save takes what plugins hold as a step of its own.
  Rig rig;
  REQUIRE(
      rig.document.perform("clip", model::AddClip{.container = rig.track(0).id,
                                                  .clip = midiClip(0, 4)}));
  auto &arrangement = *rig.shell.arrangement();
  auto &session = *rig.shell.session();
  auto &editor = *rig.shell.editor();
  editor.open(rig.track(0).arrangement.front().id);
  arrangement.press({48, 10}, none, 1);
  session.press({280, 82}, none, 1);
  editor.press({500, 300}, none, 1);
  editor.move({300, 200}, none);
  REQUIRE(rig.document.beginGesture("Plugin state"));
  rig.document.endGesture();
  CHECK(arrangement.dragging());
  CHECK(session.dragging());
  CHECK(editor.rubberBand().has_value());
  // A scene selected instead of the slot that was pressed ends the press
  // only where there was a clip to drag.
  session.selectScene(rig.project().scenes.front().id);
  CHECK(session.dragging());
}

TEST_CASE("a drag goes on when what ends or changes is not its own",
          "[ui][interrupt]") {
  Rig rig;
  const auto addClip = [&rig](const auto &container) {
    REQUIRE(
        rig.document.perform("clip", model::AddClip{.container = container,
                                                    .clip = midiClip(0, 4)}));
  };
  addClip(rig.track(0).id);
  addClip(rig.track(0).slots.front().id);
  auto &arrangement = *rig.shell.arrangement();
  auto &session = *rig.shell.session();
  auto &editor = *rig.shell.editor();
  const model::ClipId clip = rig.track(0).arrangement.front().id;
  editor.open(clip);
  REQUIRE(rig.document.perform(
      "note", model::AddNotes{
                  .clip = clip,
                  .notes = {model::testing::makeNote(72, beat(2), beats(2))}}));

  SECTION("a press on an empty place, when the selection changes") {
    arrangement.selectAll();
    arrangement.press({400, 100}, ctrl, 1);
    arrangement.clearSelection();
    CHECK(arrangement.dragging());
    arrangement.move({20, 5}, ctrl);
    arrangement.release({20, 5}, ctrl);
    CHECK(arrangement.selection() == std::vector{clip});

    editor.selectAll();
    editor.press({500, 300}, ctrl, 1);
    editor.clearSelection();
    CHECK(editor.dragging());
    editor.move({100, 100}, ctrl);
    editor.release({100, 100}, ctrl);
    CHECK(editor.selectedCount() == 1);
  }

  SECTION("a press on a clip that stays selected") {
    const model::SlotId pressed = rig.track(0).slots.front().id;
    const model::SlotId target = rig.track(0).slots.at(1).id;
    session.press({168, 54}, none, 1);
    session.select({pressed, rig.track(1).slots.front().id});
    REQUIRE(session.dragging());
    session.move({168, 82}, none);
    session.release({168, 82}, none);
    CHECK(!model::findSlot(rig.project(), pressed).slot->clip);
    CHECK(model::findSlot(rig.project(), target).slot->clip);
  }

  SECTION("a band and a press, when somebody else's gesture ends") {
    arrangement.press({400, 100}, none, 1);
    arrangement.move({20, 5}, none);
    session.press({280, 82}, none, 1);
    session.move({290, 100}, none);
    editor.press({192, 174}, none, 1);
    REQUIRE(rig.document.beginGesture("Plugin state"));
    rig.document.endGesture();
    CHECK(arrangement.rubberBand().has_value());
    CHECK(session.rubberBand().has_value());
    REQUIRE(editor.dragging());
    editor.move({240, 174}, none);
    editor.release({240, 174}, none);
    CHECK(editor.notes().front().start == beat(3));
  }
}

TEST_CASE("Escape during a band brings back only what is still there",
          "[ui][interrupt]") {
  Rig rig;
  auto &arrangement = *rig.shell.arrangement();
  REQUIRE(
      rig.document.perform("clip", model::AddClip{.container = rig.track(0).id,
                                                  .clip = midiClip(0, 4)}));
  arrangement.selectAll();
  REQUIRE(arrangement.selection().size() == 1);
  // With Ctrl, a band adds to what was selected before.
  arrangement.press({400, 100}, ctrl, 1);
  arrangement.move({300, 60}, ctrl);
  rig.document.undo();
  arrangement.cancelDrag();
  CHECK(arrangement.selection().empty());

  auto &session = *rig.shell.session();
  session.addScene();
  const model::SlotId added = rig.track(0).slots.back().id;
  session.select({added});
  session.press({280, 82}, ctrl, 1);
  session.move({290, 100}, ctrl);
  REQUIRE(session.rubberBand().has_value());
  rig.document.undo();
  REQUIRE(model::findSlot(rig.project(), added).slot == nullptr);
  session.cancelDrag();
  CHECK(rig.selectionsAreThere());

  REQUIRE(
      rig.document.perform("clip", model::AddClip{.container = rig.track(0).id,
                                                  .clip = midiClip(0, 16)}));
  const model::ClipId open = rig.track(0).arrangement.front().id;
  auto &editor = *rig.shell.editor();
  editor.open(open);
  REQUIRE(rig.document.perform(
      "note", model::AddNotes{
                  .clip = open,
                  .notes = {model::testing::makeNote(72, beat(2), beats(2))}}));
  editor.selectAll();
  REQUIRE(editor.selectedCount() == 1);
  editor.press({500, 300}, ctrl, 1);
  editor.move({300, 200}, ctrl);
  REQUIRE(editor.rubberBand().has_value());
  rig.document.undo();
  editor.cancelDrag();
  CHECK(editor.selection().empty());
  rig.document.undo();

  // A copy laid over its original takes it from the selection only until it
  // is taken back.
  REQUIRE(
      rig.document.perform("clip", model::AddClip{.container = rig.track(0).id,
                                                  .clip = midiClip(0, 4)}));
  const model::ClipId clip = rig.track(0).arrangement.front().id;
  arrangement.press({48, 10}, ctrl, 1);
  arrangement.move({54, 10}, ctrl);
  arrangement.move({48, 10}, ctrl);
  CHECK(arrangement.dragging());
  arrangement.cancelDrag();
  CHECK(arrangement.selection().empty());
  CHECK(model::findClip(rig.project(), clip).clip != nullptr);
}
