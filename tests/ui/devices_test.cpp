// SPDX-License-Identifier: GPL-3.0-or-later
//
// The device chain of the selected track, the parameters it shows and the
// browser it is filled from, without a window over a fake engine.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/object_ids.hpp"
#include "lina/ui/parameter_control.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_playback.hpp"

#include <QSignalSpy>

#include <functional>
#include <string>
#include <vector>

namespace model = lina::model;
namespace ui = lina::ui;
namespace engine = lina::engine;
using Catch::Approx;
using Chain = ui::DeviceChainController;
using ui::DeviceBrowser;

namespace {

model::Device
deviceNamed(const std::string &name,
            model::DeviceRole role = model::DeviceRole::AudioEffect) {
  model::Device device;
  device.role = role;
  device.plugin = {
      .format = "LV2",
      .identifier = "urn:" + name,
      .name = name,
      .vendor = "Somebody",
      .version = "",
  };
  return device;
}

model::Device instrument(const std::string &name) {
  return deviceNamed(name, model::DeviceRole::Instrument);
}

engine::PluginInfo pluginNamed(const std::string &name,
                               model::DeviceRole role) {
  return {
      .descriptor = deviceNamed(name).plugin,
      .role = role,
      .location = "urn:" + name,
      .inputChannels = 2,
      .outputChannels = 2,
      .hostData = "",
  };
}

engine::DeviceParameter parameterNamed(const std::string &id, int steps = 0) {
  return {
      .id = id,
      .name = "Parameter " + id,
      .label = "%",
      .value = 0.5,
      .defaultValue = 0.25,
      .text = "",
      .steps = steps,
      .automatable = true,
      .choices = {},
  };
}

/// A MIDI track, an audio track, another MIDI track and a return track; the
/// first MIDI track is selected.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::Shell shell{playback, files, "LINA test"};
  Chain &chain{*shell.devices()};

  Rig() {
    REQUIRE(shell.run("track.addMidi"));
    REQUIRE(shell.run("track.addAudio"));
    REQUIRE(shell.run("track.addMidi"));
    REQUIRE(shell.run("track.addReturn"));
    select(0);
  }

  [[nodiscard]] const model::Track &track(std::size_t index) {
    return *ui::columnsOf(shell.document()->project()).at(index);
  }
  void select(std::size_t index) { shell.selection()->select(track(index).id); }
  /// The names of a track's devices.
  [[nodiscard]] std::string names(std::size_t index) {
    std::string result;
    for (const model::Device &device : track(index).devices) {
      result += (result.empty() ? "" : " ") + device.plugin.name;
    }
    return result;
  }
  /// What the list shows, which must be what the document holds.
  [[nodiscard]] std::string shown() {
    std::string result;
    for (int row = 0; row < chain.count(); ++row) {
      result += (result.empty() ? "" : " ") +
                chain.data(chain.index(row), Chain::NameRole)
                    .toString()
                    .toStdString();
    }
    return result;
  }
  [[nodiscard]] QString notice() { return shell.document()->notice(); }
  [[nodiscard]] QVariant role(int row, int which) {
    return chain.data(chain.index(row), which);
  }
};

} // namespace

TEST_CASE("devices are added where they belong", "[ui][devices]") {
  Rig rig;
  CHECK(rig.chain.trackName() == "MIDI 1");
  CHECK(rig.chain.trackProblem() == "No instrument");
  CHECK(rig.chain.add(deviceNamed("Echo")));
  CHECK(rig.chain.add(deviceNamed("Room")));
  CHECK(rig.chain.currentRow() == 1);
  // An instrument goes first, whatever is current.
  CHECK(rig.chain.add(instrument("Organ")));
  CHECK(rig.names(0) == "Organ Echo Room");
  CHECK(rig.shown() == rig.names(0));
  CHECK(rig.chain.trackProblem().isEmpty());
  CHECK(rig.chain.currentRow() == 0);
  // An effect goes behind the current device.
  CHECK(rig.chain.add(deviceNamed("Drive")));
  CHECK(rig.names(0) == "Organ Drive Echo Room");
  CHECK(rig.shell.document()->undoText() == "Undo Add Drive");
  CHECK(rig.role(0, Chain::KindTextRole) == "Instrument");
  CHECK(rig.role(1, Chain::KindTextRole) == "Audio effect");
  CHECK(rig.role(1, Chain::VendorRole) == "Somebody");

  // Another instrument takes the place of the first, as one step.
  CHECK(rig.chain.add(instrument("Piano")));
  CHECK(rig.names(0) == "Piano Drive Echo Room");
  CHECK(rig.shell.document()->undoText() == "Undo Replace Instrument");
  REQUIRE(rig.shell.run("edit.undo"));
  CHECK(rig.names(0) == "Organ Drive Echo Room");
  CHECK(rig.shown() == rig.names(0));

  rig.select(1);
  CHECK(rig.shown().empty());
  CHECK(!rig.chain.add(instrument("Organ")));
  CHECK(rig.notice().contains("only a MIDI track"));
  // The master takes effects.
  rig.select(4);
  CHECK(rig.chain.add(deviceNamed("Limiter")));
  CHECK(rig.names(4) == "Limiter");

  rig.shell.selection()->select({});
  CHECK(!rig.chain.hasTrack());
  CHECK(rig.chain.trackName().isEmpty());
  CHECK(!rig.chain.add(deviceNamed("Echo")));
  CHECK(rig.notice().contains("Select a track"));
}

TEST_CASE("devices are moved, removed, duplicated and bypassed",
          "[ui][devices]") {
  Rig rig;
  rig.chain.add(instrument("Organ"));
  rig.chain.add(deviceNamed("A"));
  rig.chain.add(deviceNamed("B"));
  rig.chain.add(deviceNamed("C"));

  rig.chain.moveTo(3, 1);
  CHECK(rig.names(0) == "Organ C A B");
  CHECK(rig.shown() == rig.names(0));
  // The current device stays the one it was.
  CHECK(rig.chain.currentRow() == 1);
  // Nothing goes before the instrument, and it goes nowhere itself.
  rig.chain.moveTo(2, 0);
  CHECK(rig.names(0) == "Organ A C B");
  rig.chain.moveTo(0, 2);
  CHECK(rig.names(0) == "Organ A C B");
  rig.chain.moveTo(1, 99);
  CHECK(rig.names(0) == "Organ C B A");
  CHECK(rig.shown() == rig.names(0));

  rig.chain.duplicate(1);
  CHECK(rig.names(0) == "Organ C C B A");
  CHECK(rig.chain.currentRow() == 2);
  CHECK(rig.track(0).devices.at(1).id != rig.track(0).devices.at(2).id);
  rig.chain.duplicate(0);
  CHECK(rig.notice().contains("one instrument"));
  CHECK(rig.names(0) == "Organ C C B A");

  rig.chain.toggleBypass(2);
  CHECK(rig.track(0).devices.at(2).bypassed);
  CHECK(rig.role(2, Chain::BypassedRole).toBool());
  CHECK(rig.shell.document()->undoText() == "Undo Bypass C");
  rig.chain.toggleBypass(2);
  CHECK(rig.shell.document()->undoText() == "Undo Turn On C");

  // The one that takes a removed device's place is current then.
  rig.chain.remove(2);
  CHECK(rig.names(0) == "Organ C B A");
  CHECK(rig.chain.currentRow() == 2);
  rig.chain.remove(3);
  CHECK(rig.chain.currentRow() == 2);
  // The last one gone and brought back by undo: it is current again.
  rig.select(3);
  rig.chain.add(deviceNamed("Only"));
  rig.chain.remove(0);
  CHECK(rig.chain.currentRow() == -1);
  REQUIRE(rig.shell.run("edit.undo"));
  CHECK(rig.chain.currentRow() == 0);
  rig.select(0);
}

TEST_CASE("the rows of a chain follow it one by one", "[ui][devices]") {
  Rig rig;
  rig.chain.add(instrument("Organ"));
  rig.chain.add(deviceNamed("C"));
  rig.chain.add(deviceNamed("B"));
  const QSignalSpy resets(&rig.chain, &Chain::modelReset);
  rig.chain.moveTo(2, 1);
  rig.chain.duplicate(1);
  rig.chain.remove(1);
  CHECK(rig.shown() == rig.names(0));
  // So that panels keep their place.
  CHECK(resets.count() == 0);

  // Rows that are not there.
  const QString before = rig.shell.document()->undoText();
  for (const int row : {-1, 3}) {
    rig.chain.remove(row);
    rig.chain.duplicate(row);
    rig.chain.toggleBypass(row);
    rig.chain.moveTo(row, 1);
    rig.chain.toggleEditor(row);
    rig.chain.moveToTrack(row, ui::idText(rig.track(1).id));
    rig.chain.copyToTrack(row, ui::idText(rig.track(1).id));
    CHECK(rig.chain.targetsFor(row).isEmpty());
    CHECK(rig.chain.targetBeside(row, 1).isEmpty());
  }
  CHECK(rig.shell.document()->undoText() == before);
}

TEST_CASE("devices go to other tracks that take them", "[ui][devices]") {
  Rig rig;
  rig.chain.add(instrument("Organ"));
  rig.chain.add(deviceNamed("Echo"));
  // An effect goes anywhere; an instrument to a MIDI track without one.
  CHECK(rig.chain.targetsFor(1).size() == 4);
  const QVariantList targets = rig.chain.targetsFor(0);
  REQUIRE(targets.size() == 1);
  CHECK(targets.front().toMap().value("name") == "MIDI 2");
  CHECK(rig.chain.targetBeside(0, 1) == ui::idText(rig.track(2).id));
  CHECK(rig.chain.targetBeside(0, -1).isEmpty());

  const model::DeviceId echo = rig.track(0).devices.at(1).id;
  rig.chain.copyToTrack(1, ui::idText(rig.track(3).id));
  CHECK(rig.names(0) == "Organ Echo");
  CHECK(rig.names(3) == "Echo");
  CHECK(rig.shell.document()->undoText() == "Undo Copy Echo");
  // A moved device stays itself, and the chain it is in is shown.
  rig.chain.moveToTrack(1, ui::idText(rig.track(3).id));
  CHECK(rig.names(0) == "Organ");
  REQUIRE(rig.names(3) == "Echo Echo");
  CHECK(rig.track(3).devices.at(1).id == echo);
  CHECK(rig.shell.selection()->track() == rig.track(3).id);
  CHECK(rig.chain.currentRow() == 1);

  rig.select(0);
  rig.chain.moveToTrack(0, ui::idText(rig.track(1).id));
  rig.chain.copyToTrack(0, ui::idText(rig.track(1).id));
  rig.chain.moveToTrack(0, ui::idText(rig.track(0).id));
  CHECK(rig.names(0) == "Organ");
  CHECK(rig.names(1).empty());
  // To no track at all.
  rig.chain.moveToTrack(0, QString());
  rig.chain.copyToTrack(0, QString());
  CHECK(rig.names(0) == "Organ");

  // An instrument goes before what the other track has, and no second one
  // goes there.
  rig.select(2);
  rig.chain.add(deviceNamed("Room"));
  rig.select(0);
  rig.chain.copyToTrack(0, ui::idText(rig.track(2).id));
  CHECK(rig.names(2) == "Organ Room");
  CHECK(rig.chain.targetsFor(0).isEmpty());
  CHECK(rig.chain.targetBeside(0, 1).isEmpty());
}

TEST_CASE("a chain stays as it is while something is dragged",
          "[ui][devices]") {
  Rig rig;
  rig.chain.stepCurrent(1);
  CHECK(rig.chain.currentRow() == -1);
  rig.chain.add(deviceNamed("A"));
  rig.chain.add(deviceNamed("B"));
  ui::DocumentController &document = *rig.shell.document();
  const QString before = document.undoText();
  REQUIRE(document.beginGesture("Other"));
  CHECK(!rig.chain.add(deviceNamed("C")));
  rig.chain.duplicate(0);
  rig.chain.moveToTrack(0, ui::idText(rig.track(1).id));
  CHECK(rig.names(0) == "A B");
  CHECK(rig.names(1).empty());
  CHECK(rig.chain.currentRow() == 1);
  CHECK(rig.shell.selection()->track() == rig.track(0).id);
  document.cancelGesture();

  // To where it is, and rows that are not there.
  rig.chain.moveTo(1, 1);
  CHECK(document.undoText() == before);
  rig.chain.setCurrentRow(-1);
  rig.chain.setCurrentRow(2);
  CHECK(rig.chain.currentRow() == 1);
  rig.chain.beginMove(-1);
  CHECK(!rig.chain.dragging());
}

TEST_CASE("a device that is leaving is read as nothing", "[ui][devices]") {
  Rig rig;
  rig.chain.add(deviceNamed("A"));
  CHECK(rig.role(0, Qt::DisplayRole) == "A");
  CHECK(!rig.role(0, Qt::ToolTipRole).isValid());
  CHECK(rig.chain.rowCount(rig.chain.index(0)) == 0);
  // The document has let go of it already; views still ask.
  int asked = 0;
  QObject::connect(&rig.chain, &Chain::rowsAboutToBeRemoved, &rig.chain, [&] {
    ++asked;
    CHECK(!rig.role(0, Chain::NameRole).isValid());
  });
  rig.chain.remove(0);
  CHECK(asked == 1);
}

TEST_CASE("a copied device takes what its plugin holds now", "[ui][devices]") {
  Rig rig;
  rig.chain.add(deviceNamed("Echo"));
  const model::DeviceId echo = rig.track(0).devices.front().id;
  REQUIRE(rig.shell.document()->perform(
      "set", model::SetDeviceProperty{.device = echo,
                                      .property = model::ParameterSettingValue{
                                          {.id = "mix", .value = 0.75}}}));
  rig.chain.duplicate(0);
  REQUIRE(rig.track(0).devices.size() == 2);
  CHECK(rig.track(0).devices.at(1).parameters ==
        std::vector<model::ParameterValue>{{.id = "mix", .value = 0.75}});
}

TEST_CASE("a device is dragged along its chain, and Escape leaves it",
          "[ui][devices]") {
  Rig rig;
  rig.chain.add(instrument("Organ"));
  rig.chain.add(deviceNamed("A"));
  rig.chain.add(deviceNamed("B"));
  rig.chain.beginMove(0);
  CHECK(!rig.chain.dragging());
  rig.chain.beginMove(2);
  CHECK(rig.chain.dropRow() == 2);
  rig.chain.dragMove(-4);
  CHECK(rig.chain.dropRow() == 1);
  // Nothing has moved yet.
  CHECK(rig.names(0) == "Organ A B");
  REQUIRE(rig.shell.run("edit.cancelDrag"));
  CHECK(rig.chain.dropRow() == -1);
  rig.chain.dragMove(1);
  rig.chain.endMove();
  CHECK(rig.names(0) == "Organ A B");

  rig.chain.beginMove(2);
  rig.chain.dragMove(1);
  rig.chain.endMove();
  CHECK(rig.names(0) == "Organ B A");
  // Another that goes meanwhile does not end it.
  rig.chain.beginMove(2);
  rig.chain.remove(1);
  CHECK(rig.chain.dragging());
  rig.chain.endMove();
  CHECK(rig.names(0) == "Organ A");
  REQUIRE(rig.shell.run("edit.undo"));
  // A device that goes meanwhile ends its drag.
  rig.chain.beginMove(2);
  rig.chain.remove(2);
  CHECK(!rig.chain.dragging());
  rig.chain.beginMove(1);
  rig.select(1);
  CHECK(!rig.chain.dragging());
}

TEST_CASE("what is wrong with a device is shown on it", "[ui][devices]") {
  Rig rig;
  rig.chain.add(deviceNamed("Echo"));
  const model::DeviceId echo = rig.track(0).devices.front().id;
  CHECK(rig.role(0, Chain::ProblemRole).toString().isEmpty());
  const auto problem = [&](engine::DeviceProblemKind kind) {
    rig.playback.problems = {
        {
            .device = echo,
            .kind = kind,
            .plugin = deviceNamed("Echo").plugin,
            .message = "why",
        },
    };
    rig.shell.pollEngine(0.1);
    return rig.role(0, Chain::ProblemRole).toString();
  };
  CHECK(problem(engine::DeviceProblemKind::Missing)
            .startsWith("Missing: Echo by Somebody"));
  rig.playback.problems.front().plugin.vendor.clear();
  rig.shell.pollEngine(0.1);
  CHECK(rig.role(0, Chain::ProblemRole)
            .toString()
            .startsWith("Missing: Echo is"));
  CHECK(problem(engine::DeviceProblemKind::NotLoaded).contains("(why)"));
  CHECK(problem(engine::DeviceProblemKind::StateNotRestored)
            .contains("saved state of Echo"));
  // LINA's own: nothing to install, and what became of the sound is told.
  const QString faulted = problem(engine::DeviceProblemKind::Faulted);
  CHECK(faulted.contains("why"));
  CHECK(faulted.contains("Change a setting"));
  CHECK(!faulted.contains("installed"));
  CHECK(problem(engine::DeviceProblemKind::Missing).contains("installed"));
  rig.playback.problems.front().plugin.format = model::builtInFormat;
  rig.shell.pollEngine(0.1);
  const QString later = rig.role(0, Chain::ProblemRole).toString();
  CHECK(later.contains("(why)"));
  CHECK(later.contains("newer version of LINA"));
  CHECK(!later.contains("installed"));
  rig.playback.problems.front().message.clear();
  rig.shell.pollEngine(0.1);
  CHECK(rig.role(0, Chain::ProblemRole)
            .toString()
            .contains("does not know this device"));
  // Installed after all.
  rig.playback.problems.clear();
  const QSignalSpy changed(&rig.chain, &Chain::dataChanged);
  rig.shell.usePlugins({});
  CHECK(changed.count() == 1);
  CHECK(rig.role(0, Chain::ProblemRole).toString().isEmpty());
}

TEST_CASE("a device's own window opens, closes, and may fail",
          "[ui][devices]") {
  Rig rig;
  rig.chain.add(deviceNamed("Echo"));
  const model::DeviceId echo = rig.track(0).devices.front().id;
  CHECK(!rig.shell.commands()->isEnabled("device.editor"));
  rig.playback.withEditor = {echo};
  rig.shell.pollEngine(0.1);
  CHECK(rig.role(0, Chain::HasEditorRole).toBool());
  rig.chain.toggleEditor(0);
  CHECK(rig.playback.openEditors.at(echo) == "MIDI 1 – Echo");
  CHECK(rig.role(0, Chain::EditorOpenRole).toBool());
  // The user closes it by its own frame.
  rig.playback.openEditors.clear();
  rig.shell.pollEngine(0.1);
  CHECK(!rig.role(0, Chain::EditorOpenRole).toBool());
  rig.chain.toggleEditor(0);
  rig.chain.toggleEditor(0);
  CHECK(rig.playback.openEditors.empty());

  rig.playback.editorFailure = "no display";
  rig.chain.toggleEditor(0);
  CHECK(rig.notice().contains("no display"));
  CHECK(!rig.role(0, Chain::EditorOpenRole).toBool());
}

TEST_CASE("a device's parameters are shown and changed", "[ui][devices]") {
  Rig rig;
  rig.chain.add(deviceNamed("Echo"));
  const model::DeviceId echo = rig.track(0).devices.front().id;
  CHECK(rig.role(0, Chain::ParametersRole).toStringList().isEmpty());
  // The plugin is there now.
  rig.playback.parameters[echo] = {
      parameterNamed("mix"),
      parameterNamed("mode", 3),
  };
  rig.shell.usePlugins({});
  CHECK(rig.role(0, Chain::ParametersRole).toStringList() ==
        QStringList{"mix", "mode"});

  ui::ParameterControl mix;
  mix.setShell(&rig.shell);
  mix.setKind(ui::ParameterControl::Kind::DeviceParameter);
  mix.setDevice(ui::idText(echo));
  mix.setParameter("mix");
  REQUIRE(mix.valid());
  CHECK(mix.name() == "Parameter mix");
  CHECK(mix.text() == "50 %");
  const auto stored = [&](const std::string &id) {
    const auto &all = rig.track(0).devices.front().parameters;
    const auto found = std::ranges::find(all, id, &model::ParameterValue::id);
    return found == all.end() ? -1.0 : found->value;
  };

  const QSignalSpy panels(&rig.chain, &Chain::dataChanged);
  const QString before = rig.shell.document()->undoText();
  mix.beginDrag();
  mix.drag(10.0, 100.0, false);
  mix.drag(20.0, 100.0, false);
  mix.endDrag();
  CHECK(stored("mix") == Approx(0.7));
  CHECK(mix.text() == "70 %");
  // Values change without the list of parameters being shown anew.
  for (const QList<QVariant> &signal : panels) {
    CHECK(!signal.at(2).value<QList<int>>().contains(Chain::ParametersRole));
  }
  REQUIRE(rig.shell.run("edit.undo"));
  CHECK(rig.shell.document()->undoText() == before);
  CHECK(mix.text() == "50 %");

  CHECK(mix.setText("30"));
  CHECK(stored("mix") == Approx(0.3));
  CHECK(!mix.setText("much"));
  CHECK(rig.notice().contains("such as 30 %"));
  CHECK(mix.press(Qt::Key_Delete, 0));
  CHECK(stored("mix") == Approx(0.25));
  CHECK(mix.press(Qt::Key_Up, 0));
  CHECK(stored("mix") == Approx(0.26));

  // One with three values goes from one to the next.
  mix.setParameter("mode");
  CHECK(mix.press(Qt::Key_Up, 0));
  CHECK(stored("mode") == 1.0);
  mix.beginDrag();
  mix.drag(-40.0, 100.0, false);
  CHECK(stored("mode") == 0.5);
  mix.endDrag();
  mix.setParameter("none");
  CHECK(!mix.valid());

  // The plugin goes while its parameter is dragged.
  mix.setParameter("mix");
  mix.beginDrag();
  rig.playback.parameters.clear();
  rig.shell.usePlugins({});
  const double kept = stored("mix");
  mix.drag(50.0, 100.0, false);
  CHECK(stored("mix") == kept);
  mix.endDrag();
  // A device that is not in the project.
  CHECK(!rig.shell.parameters()->valueFrom(model::DeviceId{987'654}, "mix",
                                           "30"));
}

TEST_CASE("a choice between names is stepped and dragged from one to another",
          "[ui][devices]") {
  Rig rig;
  rig.chain.add(deviceNamed("Echo"));
  const model::DeviceId echo = rig.track(0).devices.front().id;
  engine::DeviceParameter shape = parameterNamed("shape", 3);
  shape.value = 0.0;
  shape.choices = {0.0, 0.1, 1.0};
  rig.playback.parameters[echo] = {shape};
  rig.shell.usePlugins({});
  ui::ParameterControl control;
  control.setShell(&rig.shell);
  control.setKind(ui::ParameterControl::Kind::DeviceParameter);
  control.setDevice(ui::idText(echo));
  control.setParameter("shape");
  const auto stored = [&] {
    return rig.track(0).devices.front().parameters.front().value;
  };
  CHECK(control.press(Qt::Key_Up, 0));
  CHECK(stored() == 0.1);
  CHECK(control.press(Qt::Key_Up, 0));
  CHECK(stored() == 1.0);
  CHECK(control.press(Qt::Key_Up, 0));
  CHECK(stored() == 1.0);
  CHECK(control.press(Qt::Key_Down, 0));
  CHECK(stored() == 0.1);
  CHECK(control.press(Qt::Key_PageDown, 0));
  CHECK(stored() == 0.0);
  // Dragged, it is the one nearest to the pointer.
  control.beginDrag();
  control.drag(30.0, 100.0, false);
  CHECK(stored() == 0.1);
  control.drag(70.0, 100.0, false);
  CHECK(stored() == 1.0);
  control.endDrag();
  // From a value between two, as automation may leave it, on from the
  // nearest.
  REQUIRE(rig.shell.document()->perform(
      "between",
      model::SetDeviceProperty{.device = echo,
                               .property = model::ParameterSettingValue{
                                   {.id = "shape", .value = 0.3}}}));
  CHECK(control.press(Qt::Key_Down, 0));
  CHECK(stored() == 0.0);
}

TEST_CASE("a list of choices with room for more uses the whole control and "
          "nothing above its last choice",
          "[ui][devices]") {
  Rig rig;
  rig.chain.add(deviceNamed("Synth"));
  const model::DeviceId synth = rig.track(0).devices.front().id;
  // Three choices of a list that may grow to 32.
  engine::DeviceParameter shape = parameterNamed("shape", 3);
  shape.value = 0.0;
  shape.defaultValue = 1.0 / 31.0;
  shape.choices = {0.0, 1.0 / 31.0, 2.0 / 31.0};
  const std::vector<double> choices = shape.choices;
  rig.playback.parameters[synth] = {shape};
  rig.shell.usePlugins({});
  ui::ParameterControl control;
  control.setShell(&rig.shell);
  control.setKind(ui::ParameterControl::Kind::DeviceParameter);
  control.setDevice(ui::idText(synth));
  control.setParameter("shape");
  const auto stored = [&] {
    return rig.track(0).devices.front().parameters.front().value;
  };
  for (const std::size_t next : {1U, 2U, 2U}) {
    CHECK(control.press(Qt::Key_Up, 0));
    CHECK(stored() == choices.at(next));
  }
  CHECK(control.position() == 1.0);
  CHECK(control.press(Qt::Key_Delete, 0));
  CHECK(stored() == choices.at(1));
  CHECK(control.position() == 0.5);

  // From the middle to either end and past it.
  control.beginDrag();
  control.drag(40.0, 100.0, false);
  CHECK(stored() == choices.at(2));
  control.drag(500.0, 100.0, false);
  CHECK(stored() == choices.at(2));
  control.drag(400.0, 100.0, false);
  CHECK(stored() == choices.at(0));
  control.drag(450.0, 100.0, false);
  CHECK(stored() == choices.at(1));
  control.endDrag();

  // Automation may leave the value above the last choice, which it holds.
  REQUIRE(rig.shell.document()->perform(
      "above",
      model::SetDeviceProperty{.device = synth,
                               .property = model::ParameterSettingValue{
                                   {.id = "shape", .value = 0.8}}}));
  CHECK(control.position() == 1.0);
  CHECK(control.press(Qt::Key_Down, 0));
  CHECK(stored() == choices.at(1));
}

TEST_CASE("the browser lists LINA's own devices among the plugins",
          "[ui][devices]") {
  Rig rig;
  DeviceBrowser &browser = *rig.shell.browser();
  rig.playback.builtIns = engine::builtInDevices();
  REQUIRE(!rig.playback.builtIns.empty());
  browser.refresh();
  const auto own = static_cast<int>(rig.playback.builtIns.size());
  REQUIRE(browser.count() == own);
  engine::PluginCatalog catalog;
  catalog.plugins = {pluginNamed("Organ", model::DeviceRole::Instrument)};
  rig.shell.usePlugins(catalog);
  CHECK(browser.count() == own + 1);
  // They are no plugins that a scan found.
  CHECK(browser.scanText() == "Plugins found: 1");
  browser.setQuery("lina");
  REQUIRE(browser.count() == own);
  const auto &first = rig.playback.builtIns.front();
  CHECK(browser.data(browser.index(0), DeviceBrowser::NameRole).toString() ==
        QString::fromStdString(first.descriptor.name));
  CHECK(browser.data(browser.index(0), DeviceBrowser::FormatRole) ==
        "Built-in");
  rig.shell.addDevice(0);
  REQUIRE(rig.track(0).devices.size() == 1);
  CHECK(rig.track(0).devices.front().plugin == first.descriptor);
  CHECK(rig.track(0).devices.front().role == first.role);
}

TEST_CASE("device commands work only while the chain is on screen",
          "[ui][devices]") {
  Rig rig;
  ui::Shell &shell = rig.shell;
  ui::Workspace &workspace = *shell.workspace();
  rig.chain.add(deviceNamed("A"));
  rig.chain.add(deviceNamed("B"));
  rig.chain.add(deviceNamed("C"));
  rig.chain.setCurrentRow(1);
  rig.playback.withEditor = {rig.track(0).devices.at(1).id};
  rig.shell.pollEngine(0.1);
  // One with a track on either side that takes it.
  rig.chain.moveToTrack(1, ui::idText(rig.track(1).id));
  rig.chain.add(deviceNamed("X"));
  rig.chain.add(deviceNamed("Y"));
  rig.chain.setCurrentRow(1);
  rig.playback.withEditor = {rig.track(1).devices.at(1).id};
  rig.shell.pollEngine(0.1);
  const std::vector<const char *> all{
      "device.bypass",
      "device.moveLeft",
      "device.moveRight",
      "device.editor",
      "device.moveToPreviousTrack",
      "device.moveToNextTrack",
      "device.copyToPreviousTrack",
      "device.copyToNextTrack",
  };
  const auto enabled = [&] {
    return std::ranges::count_if(
        all, [&](const char *id) { return shell.commands()->isEnabled(id); });
  };
  const std::string before = rig.names(1);

  shell.run("view.devices");
  CHECK(enabled() == 8);
  // Seen from another pane, it is still the one meant.
  workspace.setFocusedPane(ui::Workspace::Pane::Arrangement);
  CHECK(enabled() == 8);
  CHECK(!shell.commands()->isEnabled("edit.delete"));
  // Behind the clip editor, and with the strip hidden.
  workspace.setDetail(ui::Workspace::Detail::ClipEditor);
  CHECK(enabled() == 0);
  CHECK(!shell.run("device.moveRight"));
  workspace.setDetail(ui::Workspace::Detail::DeviceChain);
  CHECK(enabled() == 8);
  workspace.setClipVisible(false);
  CHECK(enabled() == 0);
  CHECK(!shell.run("device.moveLeft"));
  CHECK(!shell.commands()->isEnabled("edit.delete"));
  CHECK(!shell.commands()->isEnabled("edit.duplicate"));
  CHECK(rig.names(1) == before);
}

TEST_CASE("a change made in the plugin's own window is shown",
          "[ui][devices]") {
  Rig rig;
  rig.chain.add(deviceNamed("Echo"));
  const model::DeviceId echo = rig.track(0).devices.front().id;
  rig.playback.parameters[echo] = {parameterNamed("mix")};
  rig.shell.usePlugins({});
  ui::ParameterControl mix;
  mix.setShell(&rig.shell);
  mix.setKind(ui::ParameterControl::Kind::DeviceParameter);
  mix.setDevice(ui::idText(echo));
  mix.setParameter("mix");
  const QSignalSpy read(rig.shell.parameters(), &ui::DeviceParameters::changed);

  rig.playback.parameters[echo].front().value = 0.9;
  rig.playback.changedStates = {{.device = echo, .reports = 1}};
  rig.shell.pollEngine(0.1);
  CHECK(mix.text() == "90 %");
  // The same report again is nothing new.
  const auto count = read.count();
  rig.shell.pollEngine(0.1);
  CHECK(read.count() == count);
  rig.playback.changedStates.front().reports = 2;
  rig.shell.pollEngine(0.1);
  CHECK(read.count() == count + 1);
}

TEST_CASE("another source answers for its own devices", "[ui][devices]") {
  class Fixed final : public ui::ParameterSource, public ui::DeviceOfferSource {
  public:
    [[nodiscard]] bool handles(const model::Device &device) const override {
      return device.plugin.format == "own";
    }
    [[nodiscard]] std::vector<engine::DeviceParameter>
    parameters(const model::Device & /*device*/) const override {
      return {parameterNamed("own")};
    }
    [[nodiscard]] std::optional<double>
    valueFrom(const model::Device & /*device*/,
              const std::string & /*parameter*/,
              const std::string & /*text*/) const override {
      return 0.125;
    }
    [[nodiscard]] std::vector<ui::DeviceOffer> offers() const override {
      model::Device device = deviceNamed("Built In");
      device.plugin.format = "own";
      return {
          {
              .device = device,
              .name = "Built In",
              .vendor = "LINA",
              .format = "own",
          },
      };
    }
  };
  const Fixed source;
  Rig rig;
  rig.shell.parameters()->addSource(source);
  rig.shell.browser()->addSource(source);
  REQUIRE(rig.shell.browser()->count() == 1);
  rig.shell.addDevice(0);
  rig.chain.add(deviceNamed("Echo"));
  CHECK(rig.names(0) == "Built In Echo");
  CHECK(rig.role(0, Chain::ParametersRole).toStringList() ==
        QStringList{"own"});
  CHECK(rig.role(1, Chain::ParametersRole).toStringList().isEmpty());
  CHECK(rig.shell.controls()->setText(
      {.kind = ui::ControlTarget::Kind::DeviceParameter,
       .track = {},
       .target = {},
       .device = rig.track(0).devices.front().id,
       .parameter = "own"},
      "x"));
  CHECK(rig.track(0).devices.front().parameters.front().value == 0.125);
}

TEST_CASE("the keyboard's commands act on the current device",
          "[ui][devices]") {
  Rig rig;
  ui::Shell &shell = rig.shell;
  const auto &commands = *shell.commands();
  CHECK(!commands.isEnabled("device.bypass"));
  rig.chain.add(instrument("Organ"));
  rig.chain.add(deviceNamed("A"));
  rig.chain.add(deviceNamed("B"));

  // Without the keys, Delete is not about devices.
  CHECK(!commands.isEnabled("edit.delete"));
  REQUIRE(shell.run("view.devices"));
  CHECK(shell.workspace()->clipVisible());
  CHECK(commands.name("view.hideClip") == "Hide Device Chain");
  CHECK(commands.name("edit.moveEarlier") == "Select Previous Device");
  CHECK(commands.isEnabled("edit.delete"));
  CHECK(!commands.isEnabled("notes.up"));
  REQUIRE(shell.run("edit.moveEarlier"));
  CHECK(rig.chain.currentRow() == 1);
  CHECK(!commands.isEnabled("device.moveLeft"));
  REQUIRE(shell.run("device.moveRight"));
  CHECK(rig.names(0) == "Organ B A");
  CHECK(!commands.isEnabled("device.moveRight"));
  REQUIRE(shell.run("device.moveLeft"));
  REQUIRE(shell.run("edit.duplicate"));
  CHECK(rig.names(0) == "Organ A A B");
  REQUIRE(shell.run("edit.delete"));
  CHECK(rig.names(0) == "Organ A B");
  REQUIRE(shell.run("device.bypass"));
  CHECK(rig.track(0).devices.at(2).bypassed);
  CHECK(commands.name("device.bypass") == "Turn On Device");
  REQUIRE(shell.run("device.copyToNextTrack"));
  CHECK(rig.names(1) == "B");
  CHECK(!commands.isEnabled("device.copyToPreviousTrack"));
  REQUIRE(shell.run("device.moveToNextTrack"));
  CHECK(rig.names(0) == "Organ A");
  CHECK(rig.names(1) == "B B");
  REQUIRE(shell.run("device.copyToPreviousTrack"));
  CHECK(rig.names(0) == "Organ A B");
  REQUIRE(shell.run("device.moveToPreviousTrack"));
  CHECK(rig.names(0) == "Organ A B B");
  // The instrument has nowhere to go within its chain.
  shell.run("edit.moveEarlier");
  shell.run("edit.moveEarlier");
  shell.run("edit.moveEarlier");
  CHECK(rig.chain.currentRow() == 0);
  CHECK(!commands.isEnabled("device.moveRight"));

  REQUIRE(shell.run("view.clip"));
  CHECK(commands.name("view.hideClip") == "Hide Clip Editor");
  CHECK(!commands.isEnabled("edit.delete"));
}

TEST_CASE("the browser lists devices and failed plugins", "[ui][devices]") {
  Rig rig;
  DeviceBrowser &browser = *rig.shell.browser();
  CHECK(browser.count() == 0);
  engine::PluginCatalog catalog;
  catalog.plugins = {
      pluginNamed("room", model::DeviceRole::AudioEffect),
      pluginNamed("Echo", model::DeviceRole::AudioEffect),
      pluginNamed("Organ", model::DeviceRole::Instrument),
      // Installed twice: the engine plays the first.
      pluginNamed("Organ", model::DeviceRole::Instrument),
  };
  catalog.failed = {
      {
          .format = "VST3",
          .location = "/usr/lib/vst3/Bad.vst3",
          .reason = "crashed",
      },
  };
  rig.shell.usePlugins(catalog);
  const auto row = [&](int index) {
    const auto text = [&](int role) {
      return browser.data(browser.index(index), role).toString();
    };
    return QStringList{
        text(DeviceBrowser::NameRole),
        text(DeviceBrowser::SectionRole),
        text(DeviceBrowser::ReasonRole),
    }
        .join('|');
  };
  REQUIRE(browser.count() == 4);
  CHECK(row(0) == "Organ|Instruments|");
  CHECK(row(1) == "Echo|Audio Effects|");
  CHECK(row(2) == "room|Audio Effects|");
  CHECK(row(3) == "Bad.vst3|Failed|crashed");
  CHECK(browser.scanText() == "Plugins found: 3, failed: 1");
  for (const int each : {0, 3}) {
    CAPTURE(each);
    const QModelIndex index = browser.index(each);
    CHECK(browser.data(index, Qt::DisplayRole) ==
          browser.data(index, DeviceBrowser::NameRole));
    CHECK(!browser.data(index, Qt::ToolTipRole).isValid());
    CHECK(browser.rowCount(index) == 0);
  }
  CHECK(!browser.data({}, DeviceBrowser::NameRole).isValid());
  CHECK(browser.data(browser.index(0), DeviceBrowser::VendorRole) ==
        "Somebody");
  CHECK(browser.data(browser.index(3), DeviceBrowser::FormatRole) == "VST3");

  browser.setQuery("somebody ech");
  REQUIRE(browser.count() == 1);
  rig.shell.addDevice(0);
  CHECK(rig.names(0) == "Echo");
  CHECK(rig.track(0).devices.front().plugin == deviceNamed("Echo").plugin);
  browser.setQuery("bad");
  REQUIRE(browser.count() == 1);
  CHECK(browser.currentRow() == 0);
  // A failed plugin cannot be added.
  CHECK(browser.offerAt(0) == nullptr);
  rig.shell.addDevice(0);
  rig.shell.addDevice(7);
  CHECK(rig.names(0) == "Echo");
}

TEST_CASE("the browser's current entry follows its plugin through a scan",
          "[ui][devices]") {
  Rig rig;
  DeviceBrowser &browser = *rig.shell.browser();
  CHECK(browser.currentRow() == -1);
  browser.step(1);
  browser.setCurrentRow(0);
  CHECK(browser.currentRow() == -1);
  const auto found = [&](const std::vector<std::string> &names) {
    engine::PluginCatalog catalog;
    for (const std::string &name : names) {
      catalog.plugins.push_back(
          pluginNamed(name, model::DeviceRole::AudioEffect));
    }
    catalog.failed = {{.format = "LV2", .location = "urn:Z", .reason = "bad"}};
    rig.shell.usePlugins(catalog);
  };
  found({"C", "E"});
  CHECK(browser.currentRow() == 0);
  browser.step(1);
  CHECK(browser.currentRow() == 1);
  found({"A", "C", "D", "E"});
  CHECK(browser.currentRow() == 3);
  // The failed one, by where it is.
  browser.step(9);
  CHECK(browser.currentRow() == 4);
  found({"C", "Z"});
  CHECK(browser.currentRow() == 2);
  // One that is gone is not replaced by its neighbour.
  browser.setCurrentRow(1);
  found({"C"});
  CHECK(browser.currentRow() == -1);
  browser.step(-1);
  CHECK(browser.currentRow() == 0);
  browser.setCurrentRow(-1);
  browser.setCurrentRow(9);
  CHECK(browser.currentRow() == 0);
  browser.setQuery("nothing");
  CHECK(browser.currentRow() == -1);
  const QSignalSpy asked(&browser, &DeviceBrowser::queryChanged);
  browser.setQuery("nothing");
  CHECK(asked.count() == 0);
  browser.setQuery("");
  CHECK(browser.currentRow() == 0);
}

TEST_CASE("scans are started, followed and stopped from the browser",
          "[ui][devices]") {
  class Scans final : public ui::PluginScans {
  public:
    void start(const engine::ScanRequest &request) override {
      requests.push_back(request);
    }
    void cancel() override { ++cancelled; }
    std::vector<engine::ScanRequest> requests;
    int cancelled{0};
  };
  Rig rig;
  ui::Shell &shell = rig.shell;
  DeviceBrowser &browser = *shell.browser();
  const auto &commands = *shell.commands();
  CHECK(!commands.isEnabled("plugins.scan"));
  browser.scan({});
  browser.cancelScan();
  Scans scans;
  browser.setScans(&scans);
  browser.cancelScan();
  CHECK(scans.cancelled == 0);
  CHECK(!commands.isEnabled("plugins.retryFailed"));
  REQUIRE(shell.run("plugins.scan"));
  REQUIRE(scans.requests.size() == 1);
  CHECK(!scans.requests.front().everything);

  browser.scanStarted();
  CHECK(browser.scanning());
  CHECK(browser.scanText() == "Looking for plugins…");
  CHECK(!commands.isEnabled("plugins.scan"));
  browser.scan({});
  CHECK(scans.requests.size() == 1);
  browser.scanProgressed(
      {.done = 2, .total = 9, .current = "/usr/lib/vst3/Echo.vst3"});
  CHECK(browser.scanText() == "Scanning 2 of 9: Echo.vst3");
  REQUIRE(shell.run("plugins.cancelScan"));
  browser.cancelScan();
  CHECK(scans.cancelled == 1);
  CHECK(browser.scanText() == "Stopping the scan…");

  engine::PluginCatalog catalog;
  catalog.failed = {{.format = "VST3", .location = "/a", .reason = "hung"}};
  browser.scanEnded(catalog);
  CHECK(!browser.scanning());
  CHECK(browser.count() == 1);
  CHECK(!commands.isEnabled("plugins.cancelScan"));
  REQUIRE(shell.run("plugins.retryFailed"));
  CHECK(scans.requests.back().retryFailed);
  CHECK(!scans.requests.back().everything);
  REQUIRE(shell.run("plugins.rescan"));
  CHECK(scans.requests.back().everything);
  browser.setScans(nullptr);
}

TEST_CASE("the browser's command shows it with the device chain",
          "[ui][devices]") {
  Rig rig;
  ui::Shell &shell = rig.shell;
  ui::Workspace const &workspace = *shell.workspace();
  const QSignalSpy shown(&workspace, &ui::Workspace::browserShown);
  REQUIRE(shell.run("devices.browse"));
  CHECK(workspace.browserInSight());
  CHECK(workspace.focusedPane() == ui::Workspace::Pane::Clip);
  CHECK(shell.commands()->name("devices.browse") == "Hide Device Browser");
  // Behind the clip editor it is out of sight, and asked for again.
  shell.run("view.clip");
  CHECK(shell.commands()->name("devices.browse") == "Show Device Browser");
  REQUIRE(shell.run("devices.browse"));
  CHECK(shown.count() == 2);
  CHECK(workspace.browserInSight());
  REQUIRE(shell.run("devices.browse"));
  CHECK(!workspace.browserVisible());
  CHECK(workspace.clipVisible());
  // Hidden while the keys are elsewhere, it leaves them there.
  REQUIRE(shell.run("devices.browse"));
  shell.workspace()->setFocusedPane(ui::Workspace::Pane::Arrangement);
  const QSignalSpy returned(&workspace, &ui::Workspace::focusReturned);
  shell.workspace()->setBrowserVisible(false);
  CHECK(returned.count() == 0);
  CHECK(workspace.focusedPane() == ui::Workspace::Pane::Arrangement);
}

TEST_CASE("another project starts without a selected track", "[ui][devices]") {
  Rig rig;
  rig.chain.add(deviceNamed("Echo"));
  rig.shell.document()->requestNew();
  rig.shell.document()->prompt()->answer(1);
  REQUIRE(rig.shell.document()->project().tracks.empty());
  CHECK(!rig.chain.hasTrack());
  CHECK(rig.chain.count() == 0);
  CHECK(rig.chain.currentRow() == -1);
}
