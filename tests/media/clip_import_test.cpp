// SPDX-License-Identifier: GPL-3.0-or-later
//
// From an imported file to a clip, by one undoable transaction.

#include <catch2/catch_test_macros.hpp>

#include "lina/media/clip_import.hpp"
#include "lina/model/source_tempo.hpp"
#include "support/builders.hpp"

#include <variant>

using namespace lina::media;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeFixture;

namespace {

ImportedAudio importedLoop(std::int64_t frames,
                           std::optional<FileTempo> tempo = std::nullopt) {
  return {
      .media =
          {
              .path = "media/loop-0123abcd.wav",
              .sizeBytes = 4'000,
              .contentHash = std::string(64, 'a'),
          },
      .sampleRate = 48'000,
      .frames = frames,
      .channels = 2,
      .sourceSampleRate = 44'100,
      .sourceFormat = "MP3 file",
      .converted = true,
      .fileTempo = tempo,
      .name = "loop",
  };
}

const AudioContent &audioOf(const Document &document, ClipId id) {
  const Clip *clip = findClip(document.project(), id).clip;
  REQUIRE(clip != nullptr);
  return std::get<AudioContent>(clip->content);
}

} // namespace

TEST_CASE("files that look like loops follow the tempo from the start",
          "[media][clip-import]") {
  CHECK(followsTempoByDefault(importedLoop(96'000)));
  // Too short: a one-shot. Too long: a piece or speech.
  CHECK(!followsTempoByDefault(importedLoop(47'999)));
  CHECK(followsTempoByDefault(importedLoop(48'000)));
  CHECK(followsTempoByDefault(importedLoop(std::int64_t{60} * 48'000)));
  CHECK(!followsTempoByDefault(importedLoop((std::int64_t{60} * 48'000) + 1)));
  // A file that states its tempo is a loop whatever its length.
  CHECK(followsTempoByDefault(importedLoop(100, FileTempo{.beats = 1})));
}

TEST_CASE("an imported file becomes a clip with its media reference, in one "
          "undo step",
          "[media][clip-import]") {
  auto fixture = makeFixture();
  Document &document = fixture.document;
  const std::size_t mediaBefore = document.project().media.size();

  // 2.2 seconds without a stated tempo at 120 bpm: a guess of one bar.
  const auto made =
      addImportedClip(document, importedLoop(105'600), fixture.audio, beat(8));
  REQUIRE(made.has_value());
  CHECK(made->wantsTempoEstimate);
  CHECK(document.undoName() == std::optional<std::string_view>("Import loop"));
  REQUIRE(document.project().media.size() == mediaBefore + 1);
  const MediaReference *media = findMedia(document.project(), made->media);
  REQUIRE(media != nullptr);
  CHECK(media->path == "media/loop-0123abcd.wav");
  CHECK(media->sampleRate == 48'000);
  CHECK(media->contentHash == std::string(64, 'a'));
  CHECK(made->changes.firstAdded<ObjectKind::Media>() == made->media);
  CHECK(made->changes.firstAdded<ObjectKind::Clip>() == made->clip);

  const Clip *clip = findClip(document.project(), made->clip).clip;
  REQUIRE(clip != nullptr);
  CHECK(clip->name == "loop");
  CHECK(clip->extent.position == beat(8));
  const AudioContent &audio = audioOf(document, made->clip);
  CHECK(audio.media == made->media);
  CHECK(audio.region == SampleRange{.start = 0, .end = 105'600});
  CHECK(audio.followTempo);
  CHECK(audio.warp.origin == SourceTempoOrigin::Guessed);
  CHECK(warpSpan(audio.warp) ==
        WarpSpan{.samples = 105'600, .ticks = TickDuration{ticksPerWholeNote}});
  CHECK(clip->extent.length == TickDuration{ticksPerWholeNote});
  CHECK(!clip->loop.enabled);

  // The same file again: the reference is shared.
  const auto again =
      addImportedClip(document, importedLoop(105'600), fixture.audio, beat(40));
  REQUIRE(again.has_value());
  CHECK(again->media == made->media);
  CHECK(!again->changes.firstAdded<ObjectKind::Media>().has_value());
  CHECK(document.project().media.size() == mediaBefore + 1);

  // Undo takes the clip and its reference away together.
  REQUIRE(document.undo().has_value());
  REQUIRE(document.undo().has_value());
  CHECK(document.project().media.size() == mediaBefore);
  CHECK(findClip(document.project(), made->clip).clip == nullptr);
}

TEST_CASE("a stated tempo is the clip's source tempo; a short file keeps its "
          "own speed",
          "[media][clip-import]") {
  auto fixture = makeFixture();
  Document &document = fixture.document;
  const auto stated = addImportedClip(
      document,
      importedLoop(96'000, FileTempo{.beats = 8, .beatsPerMinute = 0.0}),
      fixture.slot(fixture.audio, fixture.sceneA), {});
  REQUIRE(stated.has_value());
  CHECK(!stated->wantsTempoEstimate);
  const AudioContent &audio = audioOf(document, stated->clip);
  CHECK(audio.warp.origin == SourceTempoOrigin::File);
  CHECK(warpSpan(audio.warp).ticks == beats(8));
  const Clip *clip = findClip(document.project(), stated->clip).clip;
  REQUIRE(clip != nullptr);
  // In a slot, it loops over the whole region.
  CHECK(clip->loop == LoopSettings{.enabled = true,
                                   .start = TickPosition{},
                                   .length = beats(8)});
  CHECK(clip->extent.length == beats(8));

  // A stated tempo that cannot be stored is no tempo: a guess it is.
  const auto unusable = addImportedClip(
      document,
      importedLoop(96'000, FileTempo{.beats = 0, .beatsPerMinute = 1e-12}),
      fixture.audio, beat(100));
  REQUIRE(unusable.has_value());
  CHECK(unusable->wantsTempoEstimate);
  CHECK(audioOf(document, unusable->clip).warp.origin ==
        SourceTempoOrigin::Guessed);

  // Half a second: a one-shot that keeps its speed and lasts a beat at
  // 120 bpm.
  const auto hit =
      addImportedClip(document, importedLoop(24'000), fixture.audio, beat(200));
  REQUIRE(hit.has_value());
  CHECK(!audioOf(document, hit->clip).followTempo);
  CHECK(findClip(document.project(), hit->clip).clip->extent.length ==
        beats(1));
}

TEST_CASE("an import the document refuses changes nothing",
          "[media][clip-import]") {
  auto fixture = makeFixture();
  Document &document = fixture.document;
  const SlotId slot = fixture.slot(fixture.audio, fixture.sceneB);
  REQUIRE(
      addImportedClip(document, importedLoop(96'000), slot, {}).has_value());
  const Project before = document.project();
  // The slot is taken now, and the new file's reference goes with the
  // refusal.
  ImportedAudio other = importedLoop(96'000);
  other.media.path = "media/other-11112222.wav";
  other.media.contentHash = std::string(64, 'b');
  const auto refused = addImportedClip(document, other, slot, {});
  REQUIRE(!refused.has_value());
  CHECK(sameContent(document.project(), before));
  CHECK(!document.inTransaction());
  // An arrangement clip over another one is refused the same way.
  REQUIRE(
      addImportedClip(document, importedLoop(96'000), fixture.audio, beat(0))
          .has_value());
  const auto overlapping =
      addImportedClip(document, importedLoop(96'000), fixture.audio, beat(2));
  REQUIRE(!overlapping.has_value());
  CHECK(!document.inTransaction());
}

TEST_CASE("an import is its own transaction, and a reference must be whole",
          "[media][clip-import]") {
  auto fixture = makeFixture();
  Document &document = fixture.document;
  // Inside a transaction that is open already, an import cannot begin one.
  REQUIRE(document.begin("something else").has_value());
  CHECK(!addImportedClip(document, importedLoop(96'000), fixture.audio, beat(0))
             .has_value());
  REQUIRE(document.rollback().has_value());

  // A reference the document refuses (no path) refuses the import.
  ImportedAudio nameless = importedLoop(96'000);
  nameless.media.path.clear();
  CHECK(
      !addImportedClip(document, nameless, fixture.audio, beat(0)).has_value());
  CHECK(!document.inTransaction());

  // The same path with other content is another reference.
  const auto first =
      addImportedClip(document, importedLoop(96'000), fixture.audio, beat(0));
  ImportedAudio changed = importedLoop(96'000);
  changed.media.contentHash = std::string(64, 'c');
  const auto second =
      addImportedClip(document, changed, fixture.audio, beat(40));
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  CHECK(first->media != second->media);
}
