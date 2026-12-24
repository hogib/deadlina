// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/media/recording.hpp"

#include "lina/model/clear_range.hpp"
#include "lina/model/source_tempo.hpp"

#include <algorithm>
#include <system_error>
#include <utility>
#include <vector>

namespace lina::media {

namespace {

// A file name made of `name`: what a file system takes, never a path.
std::string fileStem(const std::string &name) {
  std::string stem;
  for (const char c : name) {
    stem.push_back(c == '/' || c == '\0' ? '_' : c);
  }
  if (stem.empty() || stem == "." || stem == "..") {
    stem = "Recording";
  }
  return stem;
}

// The commands that put `clip` where `where` says: the arrangement's
// stretch is cleared first.
std::vector<model::Command> placing(const model::Project &project,
                                    model::Clip clip,
                                    const RecordedPlace &where) {
  std::vector<model::Command> commands;
  model::ClipContainer container = where.track;
  if (where.slot) {
    container = *where.slot;
    clip.extent.position = model::TickPosition();
    clip.loop = {
        .enabled = true,
        .start = model::TickPosition(),
        .length = where.length,
    };
  } else {
    clip.extent.position = where.start;
    commands = model::clearRange(project, where.track, where.start,
                                 where.start + where.length);
  }
  clip.extent.length = where.length;
  commands.emplace_back(
      model::AddClip{.container = container, .clip = std::move(clip)});
  return commands;
}

} // namespace

std::expected<ImportedAudio, ImportFailure>
adoptRecording(format::ProjectFolder &folder, const std::filesystem::path &file,
               const std::string &name, std::uint32_t projectSampleRate) {
  // Named after the track first, since an import takes its name from the
  // file's.
  std::error_code error;
  const std::string stem = fileStem(name);
  std::filesystem::path named = file.parent_path() / (stem + ".wav");
  for (int number = 2; named != file && std::filesystem::exists(named, error);
       ++number) {
    named = file.parent_path() / (stem + " " + std::to_string(number) + ".wav");
  }
  if (named != file) {
    std::filesystem::rename(file, named, error);
    if (error) {
      return std::unexpected(ImportFailure{
          .problem = ImportProblem::Disk,
          .message = "cannot rename " + file.string() + ": " + error.message(),
      });
    }
  }
  auto imported = importAudio(folder, named, projectSampleRate);
  if (!imported.has_value()) {
    // The recording keeps its own name, where the engine wrote it.
    std::filesystem::rename(named, file, error);
    return imported;
  }
  std::filesystem::remove(named, error);
  imported->name = name;
  return imported;
}

std::expected<model::ChangeSet, model::Failure>
addRecordedAudio(model::Document &document, const ImportedAudio &audio,
                 const RecordedPlace &where) {
  if (auto opened = document.begin("Record"); !opened.has_value()) {
    return std::unexpected(opened.error());
  }
  model::ChangeSet changes;
  const model::Project &project = document.project();
  const auto known = std::ranges::find_if(
      project.media, [&audio](const model::MediaReference &media) {
        return media.path == audio.media.path &&
               media.contentHash == audio.media.contentHash;
      });
  model::MediaId media;
  if (known != project.media.end()) {
    media = known->id;
  } else {
    model::MediaReference reference;
    reference.path = audio.media.path;
    reference.sizeBytes = audio.media.sizeBytes;
    reference.contentHash = audio.media.contentHash;
    reference.sampleRate = audio.sampleRate;
    auto added = document.apply(model::AddMedia{.media = std::move(reference)});
    if (!added.has_value()) {
      std::ignore = document.rollback();
      return std::unexpected(added.error());
    }
    media = added->firstAdded<model::ObjectKind::Media>().value_or(
        model::MediaId{});
    changes.merge(*added);
  }
  const model::SampleRange region{.start = 0, .end = audio.frames};
  model::AudioContent content;
  content.media = media;
  content.region = region;
  // Recorded at the project's tempo, which is known exactly. A file shorter
  // than its place (a take cut short) spans what it holds, at that tempo,
  // and the clip with it: never stretched over the rest.
  const model::TickDuration held =
      model::spanAtTempo(audio.frames, audio.sampleRate,
                         project.tempo.beatsPerMinute())
          .value_or(where.length);
  RecordedPlace place = where;
  place.length = std::min(where.length, held);
  content.warp = model::warpForRegion(region, place.length,
                                      model::SourceTempoOrigin::Manual);
  content.followTempo = true;
  model::Clip clip;
  clip.name = audio.name;
  clip.content = std::move(content);
  for (const model::Command &command :
       placing(document.project(), std::move(clip), place)) {
    auto applied = document.apply(command);
    if (!applied.has_value()) {
      std::ignore = document.rollback();
      return std::unexpected(applied.error());
    }
    changes.merge(*applied);
  }
  return document.commit().transform([&] { return std::move(changes); });
}

std::expected<model::ChangeSet, model::Failure>
addRecordedMidi(model::Document &document, model::MidiContent content,
                const RecordedPlace &where) {
  model::Clip clip;
  clip.name = "Recording";
  clip.content = std::move(content);
  return document.perform("Record",
                          placing(document.project(), std::move(clip), where));
}

} // namespace lina::media
