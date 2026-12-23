// SPDX-License-Identifier: GPL-3.0-or-later
//
// The source tempo of an audio clip
// (docs/design/07-audio-clips-and-tempo-sync.md, "Source tempo"): a view of the
// clip's warp map, never a value of its own. Plain functions of document
// values; the commands that change a clip are built here and applied by the
// caller like any other.
//
// The view is taken between the outer markers: the source tempo is how many
// quarter notes their ticks span, over the time their samples span. A
// first-release clip has exactly two markers. Where a map has more, every
// change here scales all ticks about the first marker, so the inner markers
// keep their places relative to the outer ones.
#ifndef LINA_MODEL_SOURCE_TEMPO_HPP
#define LINA_MODEL_SOURCE_TEMPO_HPP

#include "lina/model/clip.hpp"
#include "lina/model/command.hpp"
#include "lina/model/ids.hpp"
#include "lina/model/project.hpp"
#include "lina/model/time.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace lina::model {

// The tempo information a file carries, as its metadata states it. A count
// of beats is exact and wins over a tempo, which is rounded to ticks.
struct FileTempo {
  // Quarter notes the whole file spans; 0 when not stated.
  std::int64_t beats{0};
  // Beats per minute; 0 when not stated.
  double beatsPerMinute{0.0};

  friend bool operator==(const FileTempo &, const FileTempo &) = default;
};

// The samples and ticks between the outer markers of a warp map. The map
// must hold at least two markers, which every document guarantees.
struct WarpSpan {
  std::int64_t samples{0};
  TickDuration ticks;

  friend bool operator==(const WarpSpan &, const WarpSpan &) = default;
};

WarpSpan warpSpan(const WarpMap &warp);

// The source tempo in beats per minute of a file at `sampleRate`.
double sourceTempo(const WarpMap &warp, std::uint32_t sampleRate);

// The ticks that `samples` samples at `sampleRate` span at `beatsPerMinute`,
// to the nearest tick. Empty when that is not a storable duration (not
// positive, or not finite).
std::optional<TickDuration> spanAtTempo(std::int64_t samples,
                                        std::uint32_t sampleRate,
                                        double beatsPerMinute);

// The span the file's metadata gives `samples` samples, or empty when it
// gives none that can be stored.
std::optional<TickDuration> spanFromFile(const FileTempo &tempo,
                                         std::int64_t samples,
                                         std::uint32_t sampleRate);

// The fallback when nothing better is known: the span of a whole number of
// bars, at least one, whose tempo lies closest to `projectTempo`. Of two
// equally close, the slower. Exact in ticks.
TickDuration guessedSpan(std::int64_t samples, std::uint32_t sampleRate,
                         Tempo projectTempo, TimeSignature signature);

// A warp map of two markers: the first sample of `region` at tick 0 and its
// end at `span`.
WarpMap warpForRegion(SampleRange region, TickDuration span,
                      SourceTempoOrigin origin);

// The map with its ticks scaled about the first marker so that the outer
// markers span `span`, and `origin` as where the value came from. Empty when
// two markers would fall on one tick or a tick would not be storable.
std::optional<WarpMap> retimed(const WarpMap &warp, TickDuration span,
                               SourceTempoOrigin origin);

// The map at another source tempo, set by hand.
std::optional<WarpMap> withSourceTempo(const WarpMap &warp,
                                       std::uint32_t sampleRate,
                                       double beatsPerMinute);
// The map that says the region is `span` long ("N bars"), set by hand.
std::optional<WarpMap> withSourceLength(const WarpMap &warp, TickDuration span);

// Half and double the source tempo, the correction for the most common wrong
// estimate. Both count as set by hand.
std::optional<WarpMap> halvedTempo(const WarpMap &warp);
std::optional<WarpMap> doubledTempo(const WarpMap &warp);

// What a tempo estimate for a media reference changes in the document: every
// audio clip that plays the reference and whose source tempo is a guess gets
// the estimate, as `Detected`. Clips whose tempo came from the file or was
// set by hand are left alone, and so is a clip for which the estimate cannot
// be stored. A clip whose extent, or loop, covered exactly the span of its
// markers is made to cover the new span, so that it still holds the whole
// region; an arrangement clip only where that leaves it clear of the next
// clip on its track. Empty when nothing changes. Apply all of them in one
// transaction.
std::vector<Command> detectedTempoCommands(const Project &project,
                                           MediaId media,
                                           double beatsPerMinute);

} // namespace lina::model

#endif // LINA_MODEL_SOURCE_TEMPO_HPP
