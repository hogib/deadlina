// SPDX-License-Identifier: GPL-3.0-or-later
//
// What edits cost while doc 11's large project plays, how many playback
// graphs they make the engine build, and what one block of audio costs. Not
// a test and not part of the gating suite
// (docs/design/14-build-test-and-ci.md, "Benches"): it reads the clock and
// prints milliseconds. Build the target `lina_projection_large_bench` in the
// release preset and run it by hand, with nothing else busy:
//
//     cmake --build --preset release --target lina_projection_large_bench
//     build/release/tests/engine/lina_projection_large_bench
//
// Two cases: "[large]" is large_project.hpp's project, "[reference]" one
// near doc 11's reference project. Every edit is timed `runs` times, made
// and taken back by a second command so that the project keeps its size,
// each time through Engine::applyChanges as the application calls it while
// playing; the median and the maximum of all of them are printed, with the
// number of graphs the engine built for each. Graphs are counted by the
// sequencer of the first MIDI track, which every graph holds.
//
// Then automation: an envelope of `envelopePoints` points on the volume of a
// track and on the pan of every other track, one point of it moved.
//
// Then the session: a scene with a looping MIDI clip in the slot of every
// MIDI track, launched as a scene, a clip launched alone, a note of a
// playing slot clip edited, every clip stopped and the arrangement taken up
// again: what each request costs the message thread, the graphs it builds,
// and the blocks around the boundary all the tracks switch on.

#include <catch2/catch_test_macros.hpp>

#include "graph_phases.hpp"
#include "large_project.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/testing/engine_fixture.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <print>
#include <string>
#include <tuple>
#include <vector>

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeMidiClip;
using lina::model::testing::makeNote;

namespace {

namespace te = tracktion;

constexpr int runs = 7;
constexpr double sampleRate = 48'000.0;
constexpr int blockSize = 512;
/// Beat 96 at 120 beats per minute.
constexpr std::int64_t playFrom = std::int64_t{96} * 24'000;
/// Blocks timed one by one for the cost of a block.
constexpr int timedBlocks = 600;

/// One whole rebuild of the graph, forced, and the block after each.
void measureRebuild(Engine &engine) {
  std::println("\none rebuild of the playback graph (Engine::syncGraph):");
  std::vector<double> rebuilds;
  std::vector<double> blocks;
  for (int run = 0; run < runs; ++run) {
    rebuilds.push_back(milliseconds([&] { engine.syncGraph(); }));
    blocks.push_back(
        milliseconds([&] { std::ignore = engine.process(blockSize); }));
  }
  reportTiming("whole rebuild, on the message thread", summarise(rebuilds));
  reportTiming("the block right after it (one thread)", summarise(blocks));
}

/// Blocks of a stream that nobody edits.
void measureBlocks(Engine &engine) {
  std::vector<double> blocks;
  blocks.reserve(timedBlocks);
  for (int block = 0; block < timedBlocks; ++block) {
    blocks.push_back(
        milliseconds([&] { std::ignore = engine.process(blockSize); }));
  }
  const Timing timing = summarise(blocks);
  std::println("\n{} blocks of 512 frames in a row, one thread:", timedBlocks);
  reportTiming("one block", timing);
}

/// Times an edit made and taken back `runs` times.
void timeEdit(Engine &engine, const internal::SequencerPlugin &witness,
              Document &document, const BenchEdit &edit) {
  std::vector<double> documentTimes;
  std::vector<double> engineTimes;
  std::string builds;
  for (int run = 0; run < 2 * runs; ++run) {
    INFO(edit.name << ", run " << run);
    ChangeSet changes;
    documentTimes.push_back(milliseconds(
        [&] { changes = performOrFail(document, edit.command(run)); }));
    const std::uint64_t before = witness.graphsPrepared();
    engineTimes.push_back(milliseconds(
        [&] { engine.applyChanges(document.project(), changes); }));
    builds += std::to_string(witness.graphsPrepared() - before);
    std::ignore = engine.process(blockSize);
  }
  std::println(" {} (graphs built per edit: {})", edit.name, builds);
  reportTiming("document", summarise(documentTimes));
  reportTiming("Engine::applyChanges, main thread", summarise(engineTimes));
}

/// Times a session request on the message thread and the blocks it takes
/// effect in.
void timeRequest(Engine &engine, const internal::SequencerPlugin &witness,
                 const char *name, const std::function<void()> &request) {
  const std::uint64_t before = witness.graphsPrepared();
  const double posting = milliseconds(request);
  // Two bars at 120 beats per minute: past the next bar line.
  constexpr int count = (2 * 4 * 24'000 / blockSize) + 1;
  std::vector<double> blocks;
  blocks.reserve(count);
  for (int block = 0; block < count; ++block) {
    blocks.push_back(
        milliseconds([&] { std::ignore = engine.process(blockSize); }));
  }
  std::println(" {}: {:.4f} ms on the message thread, graphs built: {}", name,
               posting, witness.graphsPrepared() - before);
  reportTiming("blocks of the two bars after it (one thread)",
               summarise(blocks));
}

void measureSession(Engine &engine, const internal::SequencerPlugin &witness,
                    Document &document, const LargeProject &large) {
  std::println("\nthe session:");
  ChangeSet changes;
  double documentTime = milliseconds([&] {
    changes = performOrFail(
        document,
        AddScene{.name = "bench", .index = document.project().scenes.size()});
  });
  std::uint64_t before = witness.graphsPrepared();
  double engineTime =
      milliseconds([&] { engine.applyChanges(document.project(), changes); });
  std::println(" a scene added: document {:.2f} ms, Engine::applyChanges "
               "{:.2f} ms, graphs built: {}",
               documentTime, engineTime, witness.graphsPrepared() - before);
  const SceneId scene = document.project().scenes.back().id;

  std::vector<Command> commands;
  for (const TrackId track : large.midiTracks) {
    Clip clip = makeMidiClip(beat(0), beats(4), {});
    for (std::uint8_t note = 0; note < 8; ++note) {
      std::get<MidiContent>(clip.content)
          .notes.push_back(makeNote(static_cast<std::uint8_t>(60 + note),
                                    beat(note / 2), beats(1), 90));
    }
    clip.loop = {.enabled = true, .start = TickPosition(), .length = beats(4)};
    const auto &slots = findTrack(document.project(), track)->slots;
    commands.emplace_back(AddClip{.container = slots.back().id, .clip = clip});
  }
  documentTime = milliseconds([&] {
    const auto done = document.perform("bench", commands);
    REQUIRE(done.has_value());
    changes = done.value_or(ChangeSet{});
  });
  before = witness.graphsPrepared();
  engineTime =
      milliseconds([&] { engine.applyChanges(document.project(), changes); });
  std::println(" a slot clip in every MIDI track ({}), one transaction: "
               "document {:.2f} ms, Engine::applyChanges {:.2f} ms, graphs "
               "built: {}",
               large.midiTracks.size(), documentTime, engineTime,
               witness.graphsPrepared() - before);

  timeRequest(engine, witness, "scene launched (every MIDI track switches)",
              [&] { engine.launchScene(document.project(), scene); });
  const auto &firstSlot =
      findTrack(document.project(), large.midiTracks.front())->slots.back();
  REQUIRE(firstSlot.clip.has_value());
  const ClipId first = firstSlot.clip.value_or(Clip{}).id;
  timeRequest(engine, witness, "one clip launched again",
              [&] { engine.launchClip(document.project(), first); });
  timeEdit(
      engine, witness, document,
      noteAddedAndRemoved("a note of a playing slot clip, added and removed",
                          document, first, 100, beat(1)));
  timeRequest(engine, witness, "every clip stopped",
              [&] { engine.stopAllClips(document.project()); });
  timeRequest(engine, witness, "back to arrangement, every track", [&] {
    engine.backToArrangement(document.project(), std::nullopt);
  });
  std::println(" session state of every track read: {:.4f} ms",
               milliseconds([&] { std::ignore = engine.sessionState(); }));
}

void measureAutomation(Engine &engine, const internal::SequencerPlugin &witness,
                       Document &document, const LargeProject &large) {
  constexpr int envelopePoints = 1'000;
  std::vector<AutomationPoint> points;
  points.reserve(envelopePoints);
  for (int index = 0; index < envelopePoints; ++index) {
    points.push_back({.time = beat(index), .value = index % 2 == 0 ? -1.0 : 0});
  }
  std::vector<Command> commands;
  commands.reserve(large.midiTracks.size());
  for (const TrackId track : large.midiTracks) {
    commands.emplace_back(AddEnvelope{
        .track = track,
        .envelope =
            {
                .id = {},
                .target =
                    MixerTarget{
                        commands.empty() ? MixerParameter::Volume
                                         : MixerParameter::Pan,
                    },
                .points = points,
            },
    });
  }
  const auto added = document.perform("envelopes", commands);
  REQUIRE(added.has_value());
  const std::uint64_t before = witness.graphsPrepared();
  const double adding =
      milliseconds([&] { engine.applyChanges(document.project(), *added); });
  std::println("\nautomation: an envelope of {} points on each of {} tracks:"
               "\n added: Engine::applyChanges {:.2f} ms, graphs built: {}",
               envelopePoints, commands.size(), adding,
               witness.graphsPrepared() - before);
  const EnvelopeId envelope =
      findTrack(document.project(), large.midiTracks.front())
          ->automation.front()
          .id;
  timeEdit(engine, witness, document,
           {
               .name = "a point moved",
               .command = [envelope, points](int run) -> Command {
                 auto moved = points;
                 moved.at(100).value = run % 2 == 0 ? -3.0 : -1.0;
                 return SetEnvelopePoints{
                     .envelope = envelope,
                     .points = std::move(moved),
                 };
               },
           });
  measureBlocks(engine);
}

void benchmark(const char *name, const LargeProjectShape &shape) {
  EngineFixture fixture(name);
  Document document;
  LargeProject large;
  const double building = milliseconds(
      [&] { large = buildLargeProject(document, fixture.scratch, shape); });
  std::println("project: {} tracks, {} MIDI clips + {} big, {} audio "
               "clips, {} notes; built command by command in {:.0f} ms",
               document.project().tracks.size(),
               large.midiClips.size() * large.midiClips.front().size(),
               large.bigClips.size(), large.audioClips.size(), large.noteCount,
               building);

  std::println("setProject: {:.0f} ms", milliseconds([&] {
                 fixture.engine.setProject(document.project(), fixture.scratch);
               }));
  std::println("openManualDevice: {:.0f} ms", milliseconds([&] {
                 fixture.engine.openManualDevice(
                     {.sampleRate = sampleRate, .blockSize = blockSize});
               }));
  std::println("first play (first graph, context made): {:.0f} ms",
               milliseconds([&] { fixture.engine.play(playFrom); }));
  std::println("play again: {:.0f} ms",
               milliseconds([&] { fixture.engine.play(playFrom); }));
  std::ignore = fixture.engine.process(std::int64_t{16} * blockSize);

  auto &edit = internal::TracktionAccess::edit(fixture.engine);
  const auto &projection =
      internal::TracktionAccess::projection(fixture.engine);
  const auto &witness =
      *projection.tracks().at(large.midiTracks.front()).sequencer;

  measureBlocks(fixture.engine);
  measureRebuild(fixture.engine);
  reportGraphPhases(measureGraphPhases(edit, sampleRate, blockSize, runs));

  std::println("\nedits while playing:");
  for (const BenchEdit &benchEdit : benchEdits(document, large, shape)) {
    timeEdit(fixture.engine, witness, document, benchEdit);
  }
  measureAutomation(fixture.engine, witness, document, large);
  measureSession(fixture.engine, witness, document, large);
  // Every audio clip stretched: a tempo the clips were not made at. The
  // change makes the stretchers; a run uses them; play() makes the used
  // ones anew (audio_player.hpp, "Stretching").
  std::println("\nevery audio clip stretched (121 beats per minute):");
  const Tempo faster = Tempo::fromHundredths(12'100).value_or(Tempo{});
  const auto stretching =
      document.perform("tempo", SetProjectProperty{TempoValue{faster}});
  REQUIRE(stretching.has_value());
  std::println("  tempo change, stretchers made: {:.1f} ms", milliseconds([&] {
                 fixture.engine.applyChanges(document.project(), *stretching);
               }));
  std::size_t pools = 0;
  for (const auto &[id, entry] : projection.tracks()) {
    pools += entry.stretchers != nullptr ? 1 : 0;
  }
  std::ignore = fixture.engine.process(std::int64_t{400} * blockSize);
  std::println("  play() after a run, {} tracks with stretchers: {:.1f} ms",
               pools, milliseconds([&] { fixture.engine.play(playFrom); }));
  std::ignore = fixture.engine.process(std::int64_t{400} * blockSize);
  std::println("  and again: {:.1f} ms",
               milliseconds([&] { fixture.engine.play(playFrom); }));

  std::uint64_t dropped = 0;
  for (const auto &[id, entry] : projection.tracks()) {
    if (entry.sequencer != nullptr) {
      dropped += entry.sequencer->blocksDropped();
    }
  }
  std::println("\nblocks a sequencer did not send for want of room: {}",
               dropped);
  CHECK(dropped == 0);
  CHECK(static_cast<std::size_t>(te::getAudioTracks(edit).size()) ==
        large.midiTracks.size() + large.audioTracks.size() + 2);
}

} // namespace

TEST_CASE("edits while the large project plays", "[bench][large]") {
  benchmark("projection-large-bench", LargeProjectShape{});
}

TEST_CASE("edits while the reference project plays", "[bench][reference]") {
  benchmark("projection-large-bench-reference", referenceProjectShape());
}
