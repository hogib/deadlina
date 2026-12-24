// SPDX-License-Identifier: GPL-3.0-or-later
//
// From a finished recording to a clip in the document
// (lina/media/recording.hpp): the file adopted into media/, the clip added by
// one undoable transaction that clears the stretch it covers.

#include <catch2/catch_test_macros.hpp>

#include "lina/media/recording.hpp"
#include "lina/model/source_tempo.hpp"
#include "media_support.hpp"
#include "support/builders.hpp"
#include "support/folder_fixture.hpp"

#include <filesystem>
#include <variant>

using namespace lina::media;
using namespace lina::media::testing;
using namespace lina::model;
using lina::format::testing::FolderFixture;
using lina::format::testing::writeText;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeAudioClip;
using lina::model::testing::makeFixture;
using lina::model::testing::makeMidiClip;
using lina::model::testing::makeNote;

namespace {

/// A recording as the engine leaves it, in the project's recording folder.
std::filesystem::path recorded(const FolderFixture &fixture,
                               const std::string &name, std::size_t frames,
                               unsigned seed) {
  const auto folder = fixture.root / "recording";
  std::filesystem::create_directories(folder);
  const auto file = folder / name;
  writeWav(file, noise(48'000.0, frames, seed, 1), 32);
  return file;
}

ImportedAudio take(std::int64_t frames) {
  return {
      .media =
          {
              .path = "media/Bass-01234567.wav",
              .sizeBytes = 1'000,
              .contentHash = std::string(64, 'b'),
          },
      .sampleRate = 48'000,
      .frames = frames,
      .channels = 1,
      .sourceSampleRate = 48'000,
      .sourceFormat = "WAV file",
      .converted = false,
      .fileTempo = std::nullopt,
      .name = "Bass",
  };
}

} // namespace

TEST_CASE("a recorded file is adopted into media/ under the track's name",
          "[media][recording]") {
  FolderFixture fixture("media-recording-adopt");
  REQUIRE(fixture.created);
  const auto file = recorded(fixture, "take-7-1.wav", 4'800, 3);
  const auto adopted = adoptRecording(fixture.folder, file, "Bass", 48'000);
  REQUIRE(adopted.has_value());
  CHECK(adopted->name == "Bass");
  CHECK(adopted->frames == 4'800);
  CHECK(adopted->media.path.starts_with("media/Bass-"));
  CHECK(std::filesystem::exists(fixture.root / adopted->media.path));
  // The recording is gone from where the engine wrote it.
  CHECK(!std::filesystem::exists(file));
  CHECK(!std::filesystem::exists(file.parent_path() / "Bass.wav"));
  // The same content again is stored once; a name that is taken in the
  // recording folder gets a number.
  const auto again = recorded(fixture, "take-7-2.wav", 4'800, 3);
  const auto blocker = recorded(fixture, "Bass.wav", 10, 4);
  const auto second = adoptRecording(fixture.folder, again, "Bass", 48'000);
  REQUIRE(second.has_value());
  CHECK(second->media.path == adopted->media.path);
  CHECK(!std::filesystem::exists(again));
  CHECK(std::filesystem::exists(blocker));
  // A name that is not a file name is made one.
  const auto odd = recorded(fixture, "take-7-3.wav", 480, 5);
  const auto named = adoptRecording(fixture.folder, odd, "a/b", 48'000);
  REQUIRE(named.has_value());
  CHECK(named->media.path.starts_with("media/a_b-"));
}

TEST_CASE("a recording that cannot be adopted stays where it is",
          "[media][recording]") {
  FolderFixture fixture("media-recording-refused");
  REQUIRE(fixture.created);
  const auto folder = fixture.root / "recording";
  std::filesystem::create_directories(folder);
  const auto file = folder / "take-1-1.wav";
  writeText(file, "not audio");
  const auto adopted = adoptRecording(fixture.folder, file, "Voice", 48'000);
  REQUIRE(!adopted.has_value());
  CHECK(adopted.error().problem == ImportProblem::Unsupported);
  CHECK(std::filesystem::exists(file));
  const auto missing =
      adoptRecording(fixture.folder, folder / "gone.wav", "Voice", 48'000);
  REQUIRE(!missing.has_value());
  CHECK(missing.error().problem == ImportProblem::Disk);
}

TEST_CASE("a recorded audio clip goes into the arrangement over what it "
          "covers, in one undo step",
          "[media][recording]") {
  auto fixture = makeFixture();
  Document &document = fixture.document;
  // A clip the recording covers the end of, by two beats.
  const auto before = document.perform(
      "clip", AddClip{
                  .container = fixture.audio,
                  .clip = makeAudioClip(fixture.media, beat(0), beats(4)),
              });
  REQUIRE(before.has_value());
  const Project original = document.project();
  const auto made = addRecordedAudio(document, take(96'000),
                                     {
                                         .track = fixture.audio,
                                         .slot = std::nullopt,
                                         .start = beat(2),
                                         .length = beats(4),
                                     });
  REQUIRE(made.has_value());
  CHECK(document.undoName() == std::optional<std::string_view>("Record"));
  const Track *track = findTrack(document.project(), fixture.audio);
  REQUIRE(track != nullptr);
  REQUIRE(track->arrangement.size() == 2);
  CHECK(track->arrangement.front().extent.length == beats(2));
  const Clip &clip = track->arrangement.back();
  CHECK(clip.name == "Bass");
  CHECK(clip.extent.position == beat(2));
  CHECK(clip.extent.length == beats(4));
  CHECK(!clip.loop.enabled);
  const auto &audio = std::get<AudioContent>(clip.content);
  CHECK(audio.region == SampleRange{.start = 0, .end = 96'000});
  CHECK(audio.followTempo);
  CHECK(audio.warp.origin == SourceTempoOrigin::Manual);
  CHECK(audio.warp.markers.back().tick == TickPosition{beats(4).ticks});
  const MediaReference *media = findMedia(document.project(), audio.media);
  REQUIRE(media != nullptr);
  CHECK(media->path == "media/Bass-01234567.wav");
  // The same file again keeps one reference.
  const auto into =
      addRecordedAudio(document, take(96'000),
                       {
                           .track = fixture.audio,
                           .slot = fixture.slot(fixture.audio, fixture.sceneA),
                           .start = beat(0),
                           .length = beats(4),
                       });
  REQUIRE(into.has_value());
  CHECK(document.project().media.size() == original.media.size() + 1);
  const Slot *slot =
      findSlot(document.project(), fixture.slot(fixture.audio, fixture.sceneA))
          .slot;
  REQUIRE(slot != nullptr);
  REQUIRE(slot->clip.has_value());
  const Clip placed = slot->clip.value_or(Clip{});
  CHECK(placed.loop.enabled);
  CHECK(placed.loop.length == beats(4));
  // Both undo back to the document before.
  REQUIRE(document.undo().has_value());
  REQUIRE(document.undo().has_value());
  CHECK(sameContent(document.project(), original));
  // A taken slot is refused, and nothing changes.
  REQUIRE(document.redo().has_value());
  REQUIRE(document.redo().has_value());
  const Project full = document.project();
  const auto refused =
      addRecordedAudio(document, take(96'000),
                       {
                           .track = fixture.audio,
                           .slot = fixture.slot(fixture.audio, fixture.sceneA),
                           .start = beat(0),
                           .length = beats(4),
                       });
  CHECK(!refused.has_value());
  CHECK(sameContent(document.project(), full));
}

TEST_CASE("a recorded MIDI clip clears the stretch it covers",
          "[media][recording]") {
  auto fixture = makeFixture();
  Document &document = fixture.document;
  REQUIRE(document
              .perform("clip", AddClip{.container = fixture.midi,
                                       .clip = makeMidiClip(
                                           beat(0), beats(8),
                                           {makeNote(60, beat(1), beats(1)),
                                            makeNote(62, beat(6), beats(1))})})
              .has_value());
  MidiContent played;
  played.notes = {makeNote(64, beat(0), beats(1))};
  const auto made = addRecordedMidi(document, played,
                                    {
                                        .track = fixture.midi,
                                        .slot = std::nullopt,
                                        .start = beat(2),
                                        .length = beats(2),
                                    });
  REQUIRE(made.has_value());
  const Track *track = findTrack(document.project(), fixture.midi);
  REQUIRE(track != nullptr);
  // Before it, the recording, and the rest of the old clip after it.
  REQUIRE(track->arrangement.size() == 3);
  CHECK(track->arrangement.at(0).extent.length == beats(2));
  CHECK(track->arrangement.at(1).extent.position == beat(2));
  CHECK(track->arrangement.at(1).name == "Recording");
  CHECK(std::get<MidiContent>(track->arrangement.at(1).content).notes.size() ==
        1);
  CHECK(track->arrangement.at(2).extent.position == beat(4));
  CHECK(track->arrangement.at(2).extent.length == beats(4));
  CHECK(track->arrangement.at(2).extent.contentStart == beat(4));
  CHECK(std::get<MidiContent>(track->arrangement.at(2).content).notes.size() ==
        2);
}

TEST_CASE("a recording keeps a name of its own, and is refused in a "
          "transaction already open",
          "[media][recording]") {
  FolderFixture fixture("media-recording-names");
  REQUIRE(fixture.created);
  // Named after the track already; and no name at all.
  const auto same = recorded(fixture, "Bass.wav", 480, 6);
  const auto kept = adoptRecording(fixture.folder, same, "Bass", 48'000);
  REQUIRE(kept.has_value());
  CHECK(kept->media.path.starts_with("media/Bass-"));
  const auto unnamed = recorded(fixture, "take-1-1.wav", 480, 7);
  const auto fallback = adoptRecording(fixture.folder, unnamed, "", 48'000);
  REQUIRE(fallback.has_value());
  CHECK(fallback->media.path.starts_with("media/Recording-"));
  // Names that are not names of a file are made ones.
  const auto dot = recorded(fixture, "take-1-2.wav", 480, 8);
  CHECK(adoptRecording(fixture.folder, dot, ".", 48'000)
            .value_or(ImportedAudio{})
            .media.path.starts_with("media/Recording-"));
  const auto dots = recorded(fixture, "take-1-3.wav", 480, 9);
  CHECK(adoptRecording(fixture.folder, dots, "..", 48'000)
            .value_or(ImportedAudio{})
            .media.path.starts_with("media/Recording-"));
  const auto nul = recorded(fixture, "take-1-4.wav", 480, 10);
  CHECK(adoptRecording(fixture.folder, nul, std::string("a\0b", 3), 48'000)
            .value_or(ImportedAudio{})
            .media.path.starts_with("media/a_b-"));

  auto document = makeFixture();
  REQUIRE(document.document.begin("open").has_value());
  const auto refused = addRecordedAudio(document.document, take(4'800),
                                        {
                                            .track = document.audio,
                                            .slot = std::nullopt,
                                            .start = beat(0),
                                            .length = beats(1),
                                        });
  CHECK(!refused.has_value());
  REQUIRE(document.document.rollback().has_value());
  // A file at the path of one the document has, with other content: a
  // reference of its own.
  ImportedAudio other = take(4'800);
  other.media.path = "media/loop.wav";
  const auto beside = addRecordedAudio(document.document, other,
                                       {
                                           .track = document.audio,
                                           .slot = std::nullopt,
                                           .start = beat(8),
                                           .length = beats(1),
                                       });
  CHECK(beside.has_value());
  // A media reference the document refuses: nothing changes.
  ImportedAudio bad = take(4'800);
  bad.media.contentHash = "not a hash";
  const Project before = document.project();
  const auto rejected = addRecordedAudio(document.document, bad,
                                         {
                                             .track = document.audio,
                                             .slot = std::nullopt,
                                             .start = beat(0),
                                             .length = beats(1),
                                         });
  CHECK(!rejected.has_value());
  CHECK(sameContent(document.project(), before));
}

TEST_CASE("a recording shorter than its place is not stretched over it",
          "[media][recording][review]") {
  auto fixture = makeFixture();
  // A tenth of a second: a fifth of a beat at 120 beats per minute.
  const auto made = addRecordedAudio(fixture.document, take(4'800),
                                     {
                                         .track = fixture.audio,
                                         .slot = std::nullopt,
                                         .start = beat(0),
                                         .length = beats(4),
                                     });
  REQUIRE(made.has_value());
  const Track *track = findTrack(fixture.project(), fixture.audio);
  REQUIRE(track != nullptr);
  REQUIRE(track->arrangement.size() == 1);
  const Clip &clip = track->arrangement.front();
  CHECK(clip.extent.length == TickDuration{3'024});
  const auto &audio = std::get<AudioContent>(clip.content);
  CHECK(audio.warp.markers.back().tick == TickPosition{3'024});
}
