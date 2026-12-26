// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a frame of the heavy views costs on doc 11's large and reference
// projects (docs/design/11-non-functional-requirements.md, "Interface
// responsiveness"). Not a test and not part of the gating suite
// (docs/design/14-build-test-and-ci.md, "Benches"): it reads the clock and
// prints milliseconds. Build the target `lina_ui_frame_bench` in the release
// preset and run it by hand, with nothing else busy:
//
//     cmake --build --preset release --target lina_ui_frame_bench
//     build/release/tests/ui/lina_ui_frame_bench
//
// The real main window's content (MainView, with the arrangement, the
// session grid and the note editor) is shown in an offscreen window of
// 1920 by 1080 logical pixels, on Qt's offscreen platform with the scene
// graph's RHI renderer on its null backend: polishing (where the views
// build their geometry), synchronising (where it is copied into the scene
// graph) and rendering (the scene graph's own renderer, batching and
// uploading, with no GPU behind it) all run as in the application; only the
// GPU's own work is missing. Each frame is one input step (a scroll, a zoom,
// a pointer move of a drag, a playhead move) delivered as the application
// receives it, then one frame drawn; the time of both together is a frame's
// CPU time on the main thread. Median, 95th percentile and worst of each
// scenario are printed, against the 16.7 ms of 60 frames per second and the
// 33.3 ms of 30.
//
// The engine is not involved: a playback that does nothing stands in, so
// that only the interface is measured.

#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/arrangement_view.hpp"
#include "lina/ui/placement.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/headless.hpp"
#include "support/builders.hpp"

#include <QMouseEvent>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QWheelEvent>
#include <QtQml/qqmlextensionplugin.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <print>
#include <string>
#include <vector>

Q_IMPORT_QML_PLUGIN(Lina_UiPlugin)
Q_IMPORT_QML_PLUGIN(Lina_ShellPlugin)

namespace model = lina::model;
namespace ui = lina::ui;
using model::testing::beat;
using model::testing::beats;

namespace {

/// Plays nothing and keeps nothing; reports a playhead the bench sets.
class NullPlayback final : public lina::bridge::Playback {
public:
  void setProject(const model::Project & /*project*/,
                  const std::filesystem::path & /*folder*/) override {}
  void applyChanges(const model::Project & /*project*/,
                    const model::ChangeSet & /*changes*/) override {}
  [[nodiscard]] bool hasOutput() const override { return true; }
  void play(const model::Project & /*project*/,
            model::TickPosition from) override {
    playing = true;
    position = from;
  }
  void stop() override { playing = false; }
  void setStartMarker(model::TickPosition /*position*/) override {}
  [[nodiscard]] lina::bridge::PlaybackState
  state(const model::Project & /*project*/) const override {
    return {.playing = playing, .position = position};
  }
  [[nodiscard]] std::optional<std::string> takeOutputLoss() override {
    return {};
  }
  void launchClip(const model::Project & /*project*/,
                  model::ClipId /*clip*/) override {}
  void launchScene(const model::Project & /*project*/,
                   model::SceneId /*scene*/) override {}
  void stopTrack(const model::Project & /*project*/,
                 model::TrackId /*track*/) override {}
  void stopAllClips(const model::Project & /*project*/) override {}
  void backToArrangement(const model::Project & /*project*/,
                         std::optional<model::TrackId> /*track*/) override {}
  [[nodiscard]] lina::bridge::SessionView
  session(const model::Project & /*project*/) const override {
    return sessionShown;
  }
  [[nodiscard]] std::vector<lina::engine::BuiltInDevice>
  builtInDevices() const override {
    return {};
  }
  void
  setPluginCatalog(const lina::engine::PluginCatalog & /*catalog*/) override {}
  void setStateLoader(lina::engine::StateLoader /*loader*/) override {}
  [[nodiscard]] std::vector<lina::engine::DeviceProblem>
  deviceProblems() const override {
    return {};
  }
  [[nodiscard]] std::optional<std::string>
  pullDeviceState(model::DeviceId /*device*/) override {
    return {};
  }
  [[nodiscard]] std::vector<lina::engine::DeviceStateChange>
  devicesWithChangedState() const override {
    return {};
  }
  [[nodiscard]] std::vector<model::DeviceId>
  devicesMovedByAutomation() const override {
    return {};
  }
  [[nodiscard]] std::vector<lina::engine::TouchedParameter>
  takeTouchedParameters() override {
    return {};
  }
  [[nodiscard]] std::vector<lina::engine::DeviceParameter>
  deviceParameters(model::DeviceId /*device*/) const override {
    return {};
  }
  [[nodiscard]] bool
  deviceHasEditor(model::DeviceId /*device*/) const override {
    return false;
  }
  [[nodiscard]] std::expected<void, std::string>
  openEditor(model::DeviceId /*device*/,
             const std::string & /*title*/) override {
    return std::unexpected("no editor");
  }
  void closeEditor(model::DeviceId /*device*/) override {}
  void closeAllEditors() override {}
  [[nodiscard]] bool isEditorOpen(model::DeviceId /*device*/) const override {
    return false;
  }
  [[nodiscard]] std::optional<double>
  parameterFromText(model::DeviceId /*device*/,
                    const std::string & /*parameter*/,
                    const std::string & /*text*/) const override {
    return std::nullopt;
  }
  [[nodiscard]] std::vector<lina::engine::TrackLevel> takeLevels() override {
    return {};
  }
  [[nodiscard]] lina::bridge::CompensatedDelay
  compensatedDelay() const override {
    return {};
  }
  void setMetronome(bool /*on*/) override {}
  void setCountIn(int /*bars*/) override {}
  [[nodiscard]] std::unique_ptr<lina::bridge::ExportSource>
  startExport(const model::Project & /*project*/, model::TickPosition /*from*/,
              std::int64_t /*sampleRate*/) override {
    return nullptr;
  }
  void setAutomationSuspended(
      const std::vector<model::EnvelopeId> & /*envelopes*/) override {}
  void setAutomationHeld(
      const std::vector<lina::engine::HeldEnvelope> & /*envelopes*/) override {}
  void setMediaBase(const std::filesystem::path & /*mediaBase*/) override {}

  bool playing{false};
  model::TickPosition position;
  lina::bridge::SessionView sessionShown;
};

struct Shape {
  int midiTracks{192};
  int audioTracks{64};
  int clipsPerTrack{39};
  int clipBeats{16};
  int notesPerClip{64};
  int bigClips{4};
  int bigClipNotes{10'000};
  int clipCount{10'000};
  int scenes{8};
};

/// The large project of tests/engine/large_project.hpp, by the same
/// layout, plus a looping MIDI clip in every slot of the MIDI tracks.
Shape largeShape() { return {}; }

/// Near doc 11's reference project.
Shape referenceShape() {
  Shape shape;
  shape.midiTracks = 16;
  shape.audioTracks = 16;
  shape.clipsPerTrack = 15;
  shape.bigClips = 0;
  shape.clipCount = 500;
  return shape;
}

std::vector<model::Note> notes(int count, std::int64_t step,
                               std::uint8_t velocity) {
  std::vector<model::Note> result;
  result.reserve(static_cast<std::size_t>(count));
  for (int n = 0; n < count; ++n) {
    result.push_back(model::testing::makeNote(
        static_cast<std::uint8_t>(36 + (n % 48)),
        model::TickPosition{std::int64_t{n} * step}, {step},
        static_cast<std::uint8_t>(velocity - (n % 40))));
  }
  return result;
}

struct Built {
  model::ClipId bigClip;
  model::ClipId dragged;
  model::TrackId draggedTrack;
};

Built build(ui::DocumentController &document, const Shape &shape) {
  const auto must = [&document](const model::Command &command) {
    REQUIRE(document.perform("bench", command));
  };
  Built built;
  must(model::AddMedia{model::testing::makeMedia("media/large.wav")});
  const model::MediaId media = document.project().media.front().id;
  for (int s = 0; s < shape.scenes; ++s) {
    must(model::AddScene{
        .name = "Scene " + std::to_string(s + 1),
        .index = static_cast<std::size_t>(s),
    });
  }
  const std::vector<model::Note> clipNotes =
      notes(shape.notesPerClip, model::ticksPerQuarter / 4, 100);
  int made = 0;
  for (int t = 0; t < shape.midiTracks; ++t) {
    must(model::AddTrack{
        .kind = model::TrackKind::Midi,
        .name = "MIDI " + std::to_string(t + 1),
        .index = document.project().tracks.size(),
    });
    const model::Track &track = document.project().tracks.back();
    const model::TrackId id = track.id;
    for (int c = 0; c < shape.clipsPerTrack; ++c) {
      model::Clip clip =
          model::testing::makeMidiClip(beat(std::int64_t{shape.clipBeats} * c),
                                       beats(shape.clipBeats), clipNotes);
      clip.name = "Clip " + std::to_string(c + 1);
      clip.colour.rgb =
          (0x406080U + (static_cast<std::uint32_t>(t) * 0x10305U)) & 0xFFFFFFU;
      must(model::AddClip{.container = id, .clip = std::move(clip)});
      ++made;
    }
    if (t < shape.bigClips) {
      must(model::AddClip{
          .container = id,
          .clip = model::testing::makeMidiClip(
              beat(std::int64_t{shape.clipBeats} * shape.clipsPerTrack),
              beats(160),
              notes(shape.bigClipNotes, model::ticksPerQuarter / 16, 90)),
      });
      if (!built.bigClip.assigned()) {
        built.bigClip =
            model::findTrack(document.project(), id)->arrangement.back().id;
      }
      ++made;
    }
    for (int s = 0; s < shape.scenes; ++s) {
      model::Clip clip = model::testing::makeMidiClip({}, beats(4), clipNotes);
      clip.loop = {.enabled = true, .start = {}, .length = beats(4)};
      clip.name = "Loop " + std::to_string(s + 1);
      const model::SlotId slot = model::findTrack(document.project(), id)
                                     ->slots.at(static_cast<std::size_t>(s))
                                     .id;
      must(model::AddClip{.container = slot, .clip = std::move(clip)});
    }
  }
  std::vector<model::TrackId> audio;
  for (int t = 0; t < shape.audioTracks; ++t) {
    must(model::AddTrack{
        .kind = model::TrackKind::Audio,
        .name = "Audio " + std::to_string(t + 1),
        .index = document.project().tracks.size(),
    });
    audio.push_back(document.project().tracks.back().id);
  }
  for (int c = 0; made < shape.clipCount && shape.audioTracks > 0; ++c) {
    const model::TrackId track =
        audio.at(static_cast<std::size_t>(c % shape.audioTracks));
    const std::int64_t at = c / shape.audioTracks;
    must(model::AddClip{
        .container = track,
        .clip = model::testing::makeAudioClip(media, beat(16 * at), beats(2)),
    });
    ++made;
  }
  const model::Track &first = document.project().tracks.front();
  built.dragged = first.arrangement.at(2).id;
  built.draggedTrack = first.id;
  return built;
}

using Clock = std::chrono::steady_clock;

struct Summary {
  double median{0.0};
  double p95{0.0};
  double worst{0.0};
};

Summary summarise(std::vector<double> values) {
  std::ranges::sort(values);
  const auto at = [&values](double share) {
    const auto index = static_cast<std::size_t>(
        std::ceil(share * static_cast<double>(values.size())) - 1);
    return values.at(std::min(index, values.size() - 1));
  };
  return {.median = at(0.5), .p95 = at(0.95), .worst = values.back()};
}

/// The main window's content over a shell, offscreen.
class Bench {
public:
  explicit Bench(const Shape &shape) {
    built_ = build(shell_.document_controller(), shape);
    overviews_.deliver(std::nullopt);
    window_.resize(1920, 1080);
    QQmlComponent component(&engine_, "Lina.Shell", "MainView");
    root_.reset(
        qobject_cast<QQuickItem *>(component.createWithInitialProperties(
            {{"shell", QVariant::fromValue(&shell_.shell)}})));
    REQUIRE(root_ != nullptr);
    root_->setParentItem(window_.contentItem());
    root_->setSize(window_.size());
    window_.show();
    REQUIRE(QTest::qWaitForWindowExposed(&window_));
    frame();
    // Waveforms arrive for the audio clips.
    overviews_.deliver(lina::ui::testing::FakeOverviews::square(96'000, 0.4F));
    frame();
  }

  Bench(const Bench &) = delete;
  Bench &operator=(const Bench &) = delete;
  Bench(Bench &&) = delete;
  Bench &operator=(Bench &&) = delete;
  ~Bench() {
    root_.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  }

  ui::Shell &shell() { return shell_.shell; }
  NullPlayback &playback() { return shell_.playback; }
  QQuickWindow &window() { return window_; }
  [[nodiscard]] const Built &built() const { return built_; }
  template <class Item> Item *find(const char *name) {
    return root_->findChild<Item *>(QString::fromLatin1(name));
  }

  void frame() { window_.grabWindow(); }

  /// Runs `step` and draws a frame, `count` times after a few untimed
  /// ones, and prints what a frame cost.
  void measure(const std::string &name, int count,
               const std::function<void(int)> &step) {
    for (int warm = 0; warm < 5; ++warm) {
      step(warm);
      frame();
    }
    std::vector<double> times;
    for (int index = 0; index < count; ++index) {
      const auto start = Clock::now();
      step(index + 5);
      QCoreApplication::processEvents();
      frame();
      times.push_back(
          std::chrono::duration<double, std::milli>(Clock::now() - start)
              .count());
    }
    const Summary summary = summarise(times);
    const auto *timeline = find<ui::ArrangementView>("timeline");
    std::println("{:<58} median {:6.2f} ms  p95 {:6.2f} ms  worst {:6.2f} ms"
                 "  ({} frames; arrangement {} tiles, {} clips)",
                 name, summary.median, summary.p95, summary.worst, count,
                 timeline->tileCount(), timeline->clipsShown());
  }

  void wheel(QQuickItem &item, QPointF at, QPoint angle,
             Qt::KeyboardModifiers modifiers) {
    const QPointF scene = item.mapToScene(at);
    QWheelEvent event(scene, scene, {}, angle, Qt::NoButton, modifiers,
                      Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&window_, &event);
  }

  void mouse(QEvent::Type type, QQuickItem &item, QPointF at,
             Qt::MouseButtons buttons) {
    const QPointF scene = item.mapToScene(at);
    QMouseEvent event(type, scene, scene, Qt::LeftButton, buttons,
                      Qt::NoModifier);
    QCoreApplication::sendEvent(&window_, &event);
  }

private:
  struct Rig {
    NullPlayback playback;
    lina::format::PosixFileSystem files;
    ui::Shell shell;
    explicit Rig(lina::ui::testing::FakeOverviews &overviews)
        : shell(playback, files, "LINA bench", QString(), &overviews) {}
    ui::DocumentController &document_controller() { return *shell.document(); }
  };

  lina::ui::testing::FakeOverviews overviews_;
  Rig shell_{overviews_};
  QQmlEngine engine_;
  QQuickWindow window_;
  std::unique_ptr<QQuickItem> root_;
  Built built_;
};

void arrangementScenarios(Bench &bench, const std::string &project) {
  ui::Shell &shell = bench.shell();
  auto &arrangement = *shell.arrangement();
  auto *timeline = bench.find<ui::ArrangementView>("timeline");
  REQUIRE(timeline != nullptr);
  shell.workspace()->setViews(ui::Workspace::Views::ArrangementOnly);
  bench.frame();

  bench.measure(
      project + ": scroll sideways, ordinary zoom", 200, [&](int step) {
        bench.wheel(*timeline, {500.0, 300.0},
                    {0, step % 100 < 50 ? -120 : 120}, Qt::ShiftModifier);
      });
  bench.measure(
      project + ": scroll down and up, ordinary zoom", 200, [&](int step) {
        bench.wheel(*timeline, {500.0, 300.0},
                    {0, step % 100 < 50 ? -120 : 120}, Qt::NoModifier);
      });
  bench.measure(
      project + ": zoom in and out around the pointer", 100, [&](int step) {
        bench.wheel(*timeline, {700.0, 300.0}, {0, step % 20 < 10 ? 120 : -120},
                    Qt::ControlModifier);
      });
  bench.playback().playing = true;
  shell.transport()->play();
  bench.measure(project + ": playing, the playhead moves", 300, [&](int step) {
    bench.playback().position = {std::int64_t{step} * 400};
    shell.transport()->poll();
  });
  shell.transport()->stop();
  // A clip dragged back and forth: each pointer move is an edit.
  const double y = arrangement.rulerHeight() + 10.0;
  const double x = arrangement.scale().x(beat(40));
  bench.mouse(QEvent::MouseButtonPress, *timeline, {x, y}, Qt::LeftButton);
  bench.measure(
      project + ": dragging a clip (an edit every frame)", 100, [&](int step) {
        const double dx = (30.0 * std::sin(step * 0.3)) + 40.0;
        bench.mouse(QEvent::MouseMove, *timeline, {x + dx, y}, Qt::LeftButton);
      });
  bench.mouse(QEvent::MouseButtonRelease, *timeline, {x, y}, Qt::NoButton);

  // Everything in sight: every track and the whole length.
  for (int step = 0; step < 30; ++step) {
    arrangement.shorterTracks();
  }
  while (arrangement.scale().width(beat(800) - beat(0)) > 1700.0 &&
         arrangement.scale().pixelsPerQuarter() >
             ui::TimeScale::minPixelsPerQuarter) {
    arrangement.zoomOut();
  }
  arrangement.scrollBy(-1e9, -1e9);
  bench.frame();
  bench.measure(project + ": everything in sight, scroll down and up", 100,
                [&](int step) {
                  bench.wheel(*timeline, {500.0, 300.0},
                              {0, step % 20 < 10 ? -120 : 120}, Qt::NoModifier);
                });
  bench.measure(
      project + ": everything in sight, zoom in and out", 100, [&](int step) {
        bench.wheel(*timeline, {700.0, 300.0}, {0, step % 10 < 5 ? 60 : -60},
                    Qt::ControlModifier);
      });
  shell.transport()->play();
  bench.measure(project + ": everything in sight, playhead moves", 200,
                [&](int step) {
                  bench.playback().position = {std::int64_t{step} * 4'000};
                  shell.transport()->poll();
                });
  shell.transport()->stop();
  for (int step = 0; step < 30; ++step) {
    arrangement.tallerTracks();
  }
}

/// The arrangement with a volume lane of 1,000 points under every MIDI
/// track (docs/design/06, "Automation").
void laneScenarios(Bench &bench, const std::string &project) {
  ui::Shell &shell = bench.shell();
  auto &arrangement = *shell.arrangement();
  auto *timeline = bench.find<ui::ArrangementView>("timeline");
  shell.workspace()->setViews(ui::Workspace::Views::ArrangementOnly);
  std::vector<model::Command> commands;
  for (const model::Track &track : shell.document()->project().tracks) {
    if (track.kind != model::TrackKind::Midi) {
      continue;
    }
    model::Envelope envelope;
    envelope.target = model::MixerTarget{model::MixerParameter::Volume};
    for (std::int64_t index = 0; index < 1'000; ++index) {
      envelope.points.push_back({
          .time = {index * model::ticksPerQuarter * 5 / 8},
          .value = -12.0 + (10.0 * std::sin(static_cast<double>(index))),
      });
    }
    commands.emplace_back(
        model::AddEnvelope{.track = track.id, .envelope = envelope});
  }
  REQUIRE(shell.document()->perform("bench", commands));
  arrangement.restoreView(1.0, {});
  arrangement.scrollBy(0.0, -1e9);
  shell.run("automation.lanes");
  bench.frame();
  bench.measure(project + ": lanes, scroll down and up", 200, [&](int step) {
    bench.wheel(*timeline, {500.0, 300.0}, {0, step % 100 < 50 ? -120 : 120},
                Qt::NoModifier);
  });
  bench.measure(project + ": lanes, scroll sideways", 200, [&](int step) {
    bench.wheel(*timeline, {500.0, 300.0}, {0, step % 100 < 50 ? -120 : 120},
                Qt::ShiftModifier);
  });
  bench.measure(project + ": lanes, zoom in and out", 100, [&](int step) {
    bench.wheel(*timeline, {700.0, 300.0}, {0, step % 20 < 10 ? 120 : -120},
                Qt::ControlModifier);
  });
  shell.transport()->play();
  bench.measure(project + ": lanes, playing", 200, [&](int step) {
    bench.playback().position = {std::int64_t{step} * 400};
    shell.transport()->poll();
  });
  shell.transport()->stop();
  // A point dragged: each pointer move is an edit of the whole envelope.
  arrangement.restoreView(1.0, {});
  arrangement.scrollBy(0.0, -1e9);
  bench.frame();
  const auto &envelope =
      shell.document()->project().tracks.front().automation.front();
  const auto &parameter = arrangement.lanes()
                              ->lanes(arrangement.hitAt({0.0, 0.0}).track)
                              .front()
                              .parameter;
  const model::AutomationPoint grabbed = envelope.points.at(40);
  const QPointF at(
      arrangement.scale().x(grabbed.time),
      arrangement.rulerHeight() + arrangement.rows().laneTop(0, 0) +
          ui::LaneScale(parameter, arrangement.laneHeight()).y(grabbed.value));
  bench.mouse(QEvent::MouseButtonPress, *timeline, at, Qt::LeftButton);
  bench.measure(project + ": lanes, dragging a point", 100, [&](int step) {
    bench.mouse(QEvent::MouseMove, *timeline,
                at + QPointF(40.0 + (30.0 * std::sin(step * 0.3)), 5.0),
                Qt::LeftButton);
  });
  REQUIRE(arrangement.lanes()->dragging());
  bench.mouse(QEvent::MouseButtonRelease, *timeline, at, Qt::NoButton);
  while (arrangement.scale().width(beat(620) - beat(0)) > 1'700.0) {
    arrangement.zoomOut();
  }
  bench.measure(project + ": lanes, whole length, scroll down and up", 100,
                [&](int step) {
                  bench.wheel(*timeline, {500.0, 300.0},
                              {0, step % 20 < 10 ? -120 : 120}, Qt::NoModifier);
                });
  shell.run("automation.lanes");
}

void sessionScenarios(Bench &bench, const std::string &project) {
  ui::Shell &shell = bench.shell();
  shell.workspace()->setViews(ui::Workspace::Views::SessionOnly);
  auto *grid = bench.find<QQuickItem>("sessionGrid");
  REQUIRE(grid != nullptr);
  bench.frame();
  bench.measure(project + ": session, scroll sideways", 200, [&](int step) {
    bench.wheel(*grid, {500.0, 100.0}, {0, step % 100 < 50 ? -120 : 120},
                Qt::ShiftModifier);
  });
  // Every MIDI track plays its first slot, with its progress moving.
  lina::bridge::SessionView view;
  for (const model::Track &track : shell.document()->project().tracks) {
    lina::bridge::TrackSessionView each{
        .track = track.id,
        .suspended = true,
        .slots = {},
    };
    for (const model::Slot &slot : track.slots) {
      each.slots.push_back({
          .slot = slot.id,
          .state = slot.clip ? lina::bridge::SlotState::Stopped
                             : lina::bridge::SlotState::Empty,
          .position = {},
      });
    }
    if (!each.slots.empty() && track.slots.front().clip) {
      each.slots.front().state = lina::bridge::SlotState::Playing;
    }
    view.tracks.push_back(std::move(each));
  }
  view.anySuspended = true;
  bench.playback().sessionShown = std::move(view);
  bench.playback().playing = true;
  shell.transport()->play();
  bench.measure(project + ": session, every track playing", 300, [&](int step) {
    for (auto &track : bench.playback().sessionShown.tracks) {
      if (!track.slots.empty() &&
          track.slots.front().state == lina::bridge::SlotState::Playing) {
        track.slots.front().position = model::TickPosition{
            (std::int64_t{step} * 300) % (model::ticksPerQuarter * 4),
        };
      }
    }
    bench.playback().position = {std::int64_t{step} * 300};
    shell.transport()->poll();
  });
  shell.transport()->stop();
}

} // namespace

TEST_CASE("frames of the heavy views, large project", "[large]") {
  lina::ui::testing::enterHeadless("frame-bench-large");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  Bench bench(largeShape());
  arrangementScenarios(bench, "large");
  laneScenarios(bench, "large");
  sessionScenarios(bench, "large");

  // The note editor with the clip of 10,000 notes.
  ui::Shell &shell = bench.shell();
  shell.workspace()->setViews(ui::Workspace::Views::ArrangementOnly);
  shell.editor()->open(bench.built().bigClip);
  shell.workspace()->setFocusedPane(ui::Workspace::Pane::Clip);
  auto *notes = bench.find<QQuickItem>("noteEditor");
  REQUIRE(notes != nullptr);
  bench.frame();
  bench.measure(
      "large: note editor, 10,000 notes, scroll sideways", 200, [&](int step) {
        bench.wheel(*notes, {500.0, 100.0}, {0, step % 100 < 50 ? -120 : 120},
                    Qt::ShiftModifier);
      });
  while (shell.editor()->scale().width(beats(160)) > 1600.0) {
    shell.editor()->zoomOut();
  }
  shell.editor()->scrollBy(-1e9, 0.0);
  bench.frame();
  bench.measure("large: note editor, all 10,000 notes in sight, zoom", 100,
                [&](int step) {
                  bench.wheel(*notes, {700.0, 100.0},
                              {0, step % 10 < 5 ? 60 : -60},
                              Qt::ControlModifier);
                });
  shell.editor()->selectAll();
  shell.editor()->scrollBy(-1e9, 0.0);
  bench.measure("large: note editor, velocity of 10,000 notes dragged", 60,
                [&](int step) {
                  if (step == 0) {
                    return;
                  }
                  shell.editor()->cancelDrag();
                  const model::Note &first = shell.editor()->notes().front();
                  const QPointF at(shell.editor()->xOf(first.start) + 1.0,
                                   shell.editor()->notesBottom() + 20.0);
                  shell.editor()->press(at, Qt::NoModifier, 1);
                  shell.editor()->move(
                      at + QPointF(0.0, step % 2 == 0 ? 8.0 : -8.0),
                      Qt::NoModifier);
                  REQUIRE(shell.editor()->dragging());
                });
  shell.editor()->cancelDrag();

  // Where the time of that drag goes: working out the edit, applying it to
  // the document (with everything that follows its change set), drawing.
  const model::Clip &big = *shell.editor()->clip();
  std::vector<model::Note> louder =
      std::get<model::MidiContent>(big.content).notes;
  for (model::Note &note : louder) {
    note.velocity = 120;
  }
  std::vector<double> composing;
  std::vector<double> applying;
  std::vector<double> drawing;
  for (int run = 0; run < 10; ++run) {
    auto start = Clock::now();
    const auto commands = ui::placeNotes(*shell.editor()->clip(), louder, {});
    composing.push_back(
        std::chrono::duration<double, std::milli>(Clock::now() - start)
            .count());
    start = Clock::now();
    REQUIRE(shell.document()->perform("louder", commands));
    applying.push_back(
        std::chrono::duration<double, std::milli>(Clock::now() - start)
            .count());
    start = Clock::now();
    bench.frame();
    drawing.push_back(
        std::chrono::duration<double, std::milli>(Clock::now() - start)
            .count());
    shell.document()->undo();
    bench.frame();
  }
  std::println("large: 10,000 velocities: composing {:.2f} ms, applying "
               "{:.2f} ms, drawing {:.2f} ms (medians)",
               summarise(composing).median, summarise(applying).median,
               summarise(drawing).median);
}

TEST_CASE("frames of the heavy views, reference project", "[reference]") {
  lina::ui::testing::enterHeadless("frame-bench-reference");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  Bench bench(referenceShape());
  arrangementScenarios(bench, "reference");
  laneScenarios(bench, "reference");
  sessionScenarios(bench, "reference");
  ui::Shell &shell = bench.shell();
  // Both views together while playing: the case of doc 11, rule 1.
  shell.workspace()->setViews(ui::Workspace::Views::Both);
  bench.playback().playing = true;
  shell.transport()->play();
  bench.measure("reference: both views, playing", 300, [&](int step) {
    bench.playback().position = {std::int64_t{step} * 400};
    shell.transport()->poll();
  });
  shell.transport()->stop();
}
