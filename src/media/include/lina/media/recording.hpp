// SPDX-License-Identifier: GPL-3.0-or-later
//
// From a finished recording to a clip in the document, by command
// (docs/design/05, "Recording into slots"; 06, "Recording into the
// arrangement"; 13, "What flows back, and how"): the engine hands over its
// takes, and nothing recorded enters the document but through these.
//
// An audio take's file is adopted into the project's media/ folder like an
// import (lina/media/import.hpp): stored once by content, under a name after
// the track. A clip recorded into the arrangement first clears the stretch it
// covers (model::clearRange; doc 06, "Recording into the arrangement", rule
// 2), in the same undoable transaction; the recordings it covers keep their
// files.
#ifndef LINA_MEDIA_RECORDING_HPP
#define LINA_MEDIA_RECORDING_HPP

#include "lina/format/project_folder.hpp"
#include "lina/media/import.hpp"
#include "lina/model/change_set.hpp"
#include "lina/model/clip.hpp"
#include "lina/model/document.hpp"
#include "lina/model/fault.hpp"

#include <expected>
#include <filesystem>
#include <optional>
#include <string>

namespace lina::media {

// Where a recording goes, and how long it is.
struct RecordedPlace {
  model::TrackId track;
  // Empty for the arrangement.
  std::optional<model::SlotId> slot;
  // Arrangement: where the clip starts.
  model::TickPosition start;
  model::TickDuration length;
};

// Moves the recorded file `file` into `folder`'s media/ folder, named after
// `name`, and returns it as an import returns what it stored. The recorded
// file is gone afterwards, also when the content was in media/ already; on
// failure it stays where it is. Blocks: for a worker.
std::expected<ImportedAudio, ImportFailure>
adoptRecording(format::ProjectFolder &folder, const std::filesystem::path &file,
               const std::string &name, std::uint32_t projectSampleRate);

// Adds an audio clip that plays the whole recording where `where` says, as
// one transaction named "Record". It follows the tempo, with the tempo it was
// recorded at as its source tempo; a clip in a slot loops. A file shorter
// than `where` says (a take cut short) makes a clip as long as the file at the
// project's tempo, never stretched over the rest. Fails, and changes
// nothing, where the document refuses (a slot that is taken, a track that is
// gone).
std::expected<model::ChangeSet, model::Failure>
addRecordedAudio(model::Document &document, const ImportedAudio &audio,
                 const RecordedPlace &where);

// Adds a MIDI clip holding what was played, as one transaction named
// "Record"; a clip in a slot loops.
std::expected<model::ChangeSet, model::Failure>
addRecordedMidi(model::Document &document, model::MidiContent content,
                const RecordedPlace &where);

} // namespace lina::media

#endif // LINA_MEDIA_RECORDING_HPP
