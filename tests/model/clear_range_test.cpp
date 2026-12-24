// SPDX-License-Identifier: GPL-3.0-or-later
//
// Clearing a stretch of an arrangement (lina/model/clear_range.hpp;
// docs/design/06, "Clips in the arrangement", rule 1).

#include <catch2/catch_test_macros.hpp>

#include "lina/model/clear_range.hpp"
#include "support/builders.hpp"

#include <variant>
#include <vector>

using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeAudioClip;
using lina::model::testing::makeFixture;
using lina::model::testing::makeMidiClip;
using lina::model::testing::makeNote;

namespace {

/// The clips of the fixture's MIDI track after clearing [from, to).
std::vector<Clip> cleared(Document &document, TrackId track, TickPosition from,
                          TickPosition to) {
  const auto commands = clearRange(document.project(), track, from, to);
  REQUIRE(document.perform("clear", commands).has_value());
  const Track *found = findTrack(document.project(), track);
  REQUIRE(found != nullptr);
  return found->arrangement;
}

} // namespace

TEST_CASE("the content a clip plays runs round its loop", "[clear-range]") {
  Clip clip = makeMidiClip(beat(0), beats(16));
  clip.extent.contentStart = beat(1);
  CHECK(contentAt(clip, beats(5)) == beat(6));
  clip.loop = {.enabled = true, .start = beat(0), .length = beats(4)};
  CHECK(contentAt(clip, beats(2)) == beat(3));
  CHECK(contentAt(clip, beats(3)) == beat(0));
  CHECK(contentAt(clip, beats(9)) == beat(2));
  // A content start at or behind the loop's end never loops.
  clip.extent.contentStart = beat(4);
  CHECK(contentAt(clip, beats(9)) == beat(13));
}

TEST_CASE("clearing removes what is inside, trims what reaches in and "
          "splits what spans",
          "[clear-range]") {
  auto fixture = makeFixture();
  Document &document = fixture.document;
  const auto add = [&](TickPosition at, TickDuration length,
                       const std::vector<Note> &notes = {}) {
    REQUIRE(
        document
            .perform("add", AddClip{.container = fixture.midi,
                                    .clip = makeMidiClip(at, length, notes)})
            .has_value());
  };
  add(beat(0), beats(4));
  add(beat(5), beats(2));
  add(beat(8), beats(4), {makeNote(60, beat(1), beats(1))});
  const Project before = document.project();
  // Nothing in the way, an empty stretch, a track that is not there.
  CHECK(clearRange(before, fixture.midi, beat(12), beat(20)).empty());
  CHECK(clearRange(before, fixture.midi, beat(2), beat(2)).empty());
  CHECK(clearRange(before, TrackId{999}, beat(0), beat(4)).empty());

  const auto clips = cleared(document, fixture.midi, beat(2), beat(9));
  REQUIRE(clips.size() == 2);
  CHECK(clips.at(0).extent.position == beat(0));
  CHECK(clips.at(0).extent.length == beats(2));
  CHECK(clips.at(1).extent.position == beat(9));
  CHECK(clips.at(1).extent.length == beats(3));
  CHECK(clips.at(1).extent.contentStart == beat(1));
  // Undone in one step.
  REQUIRE(document.undo().has_value());
  CHECK(sameContent(document.project(), before));

  // A clip that spans the stretch goes on after it, as a copy of its own.
  const auto split = cleared(document, fixture.midi, beat(9), beat(10));
  REQUIRE(split.size() == 4);
  CHECK(split.at(2).extent.position == beat(8));
  CHECK(split.at(2).extent.length == beats(1));
  CHECK(split.at(3).extent.position == beat(10));
  CHECK(split.at(3).extent.length == beats(2));
  CHECK(split.at(3).extent.contentStart == beat(2));
  CHECK(split.at(3).id != split.at(2).id);
  const auto &notes = std::get<MidiContent>(split.at(3).content).notes;
  REQUIRE(notes.size() == 1);
  CHECK(notes.front().id !=
        std::get<MidiContent>(split.at(2).content).notes.front().id);
}

TEST_CASE("an audio clip that spans the stretch goes on after it",
          "[clear-range]") {
  auto fixture = makeFixture();
  Document &document = fixture.document;
  REQUIRE(document
              .perform("add", AddClip{.container = fixture.audio,
                                      .clip = makeAudioClip(fixture.media,
                                                            beat(0), beats(4))})
              .has_value());
  REQUIRE(document
              .perform("add", AddClip{.container = fixture.audio,
                                      .clip = makeAudioClip(fixture.media,
                                                            beat(8), beats(2))})
              .has_value());
  const auto clips = cleared(document, fixture.audio, beat(1), beat(2));
  REQUIRE(clips.size() == 3);
  CHECK(clips.at(1).extent.position == beat(2));
  CHECK(clips.at(1).extent.contentStart == beat(2));
  CHECK(clips.at(2).extent.position == beat(8));
}
