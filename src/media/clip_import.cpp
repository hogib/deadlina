// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/media/clip_import.hpp"

#include "lina/model/source_tempo.hpp"

#include <algorithm>
#include <utility>
#include <variant>

namespace lina::media {

bool followsTempoByDefault(const ImportedAudio &audio) {
  if (audio.fileTempo.has_value()) {
    return true;
  }
  const double seconds =
      static_cast<double>(audio.frames) /
      static_cast<double>(std::max<std::uint32_t>(audio.sampleRate, 1));
  return seconds >= shortestLoopSeconds && seconds <= longestLoopSeconds;
}

std::expected<ImportedClip, model::Failure>
addImportedClip(model::Document &document, const ImportedAudio &audio,
                const model::ClipContainer &container,
                model::TickPosition position) {
  const model::Project &project = document.project();
  const model::SampleRange region{.start = 0, .end = audio.frames};

  model::SourceTempoOrigin origin = model::SourceTempoOrigin::Guessed;
  model::TickDuration span = model::guessedSpan(
      audio.frames, audio.sampleRate, project.tempo, project.timeSignature);
  if (audio.fileTempo.has_value()) {
    if (const auto stated = model::spanFromFile(*audio.fileTempo, audio.frames,
                                                audio.sampleRate);
        stated.has_value()) {
      span = *stated;
      origin = model::SourceTempoOrigin::File;
    }
  }

  model::AudioContent content;
  content.region = region;
  content.warp = model::warpForRegion(region, span, origin);
  content.followTempo = followsTempoByDefault(audio);
  // At its own speed, the clip lasts as long as the file at the project's
  // tempo.
  const model::TickDuration length =
      content.followTempo ? span
                          : model::spanAtTempo(audio.frames, audio.sampleRate,
                                               project.tempo.beatsPerMinute())
                                .value_or(model::TickDuration{1});

  model::Clip clip;
  clip.name = audio.name;
  clip.extent = {.position = position, .length = length, .contentStart = {}};
  clip.loop.enabled = std::holds_alternative<model::SlotId>(container);
  clip.loop.length = span;

  const std::string transaction = "Import " + audio.name;
  if (auto opened = document.begin(transaction); !opened.has_value()) {
    return std::unexpected(opened.error());
  }
  model::ChangeSet changes;
  const auto fail = [&document](model::Failure failure) {
    std::ignore = document.rollback();
    return std::unexpected(failure);
  };

  // A document that has this file already keeps one reference to it.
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
      return fail(added.error());
    }
    media = added->firstAdded<model::ObjectKind::Media>().value_or(
        model::MediaId{});
    changes.merge(*added);
  }
  content.media = media;
  clip.content = std::move(content);
  auto placed = document.apply(
      model::AddClip{.container = container, .clip = std::move(clip)});
  if (!placed.has_value()) {
    return fail(placed.error());
  }
  changes.merge(*placed);
  const model::ClipId id =
      placed->firstAdded<model::ObjectKind::Clip>().value_or(model::ClipId{});
  // A transaction that was opened here commits; were it not to, the import
  // says so rather than claim a clip that is not in the history.
  return document.commit().transform([&] {
    return ImportedClip{
        .changes = std::move(changes),
        .media = media,
        .clip = id,
        .wantsTempoEstimate = origin == model::SourceTempoOrigin::Guessed,
    };
  });
}

} // namespace lina::media
