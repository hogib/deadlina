// SPDX-License-Identifier: GPL-3.0-or-later
//
// The audio thread's part of playing a launched MIDI slot clip: what goes to
// the track's instrument in one stretch of a block, given the clip
// (session_pattern.hpp) and the tick it was launched on.
//
// Like NotePlayer (note_player.hpp) it keeps its own record of the notes it
// started, by pitch, with the frame each ends on, and it ends exactly those:
// no note it started is left without its end. Per stretch [from, to):
//   - When what the clip plays has changed since the stretch before (an
//     edit of the clip, a change of tempo: `version` differs), every note it
//     started that the clip no longer holds across `from` is ended there; a
//     held note runs on to its new end, and nothing is started (doc 08,
//     "Playback", rule 9).
//   - Every note that starts in the stretch is started on its frame; a note
//     still sounding of its pitch is ended on the same frame first.
//   - Every note it started that ends in the stretch is ended on its frame.
// Messages are timed as NotePlayer's are, so a note-off sorts before a
// note-on of the same frame.
#ifndef LINA_ENGINE_INTERNAL_SLOT_NOTES_HPP
#define LINA_ENGINE_INTERNAL_SLOT_NOTES_HPP

#include "lina/engine/internal/session_pattern.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace lina::engine::internal {

/// One stretch of a block in which a launched clip plays.
struct SlotStretch {
  /// [from, to) in frames of the arrangement.
  std::int64_t from{0};
  std::int64_t to{0};
  /// The frame the MIDI buffer starts on.
  std::int64_t bufferStart{0};
  /// The tick the clip was launched on.
  std::int64_t launch{0};
  /// Changes whenever what the clip plays may have changed.
  std::uint64_t version{0};
};

class SlotNotePlayer {
public:
  /// Nothing has been started. For when the instrument is set up afresh, or
  /// has been told to end every note.
  void reset() [[clang::nonblocking]];

  /// The most messages play() sends for the stretch.
  [[nodiscard]] std::size_t bound(const SessionPattern &pattern,
                                  const SlotStretch &stretch,
                                  const TimeMap &time) const
      [[clang::nonblocking]];

  /// Appends the stretch's messages to `out`, which must have room for
  /// bound() more.
  void play(const SessionPattern &pattern, const SlotStretch &stretch,
            const TimeMap &time, tracktion::MidiMessageArray &out)
      [[clang::nonblocking]];

  /// Ends every note it started on `frame`; afterwards a stretch starts the
  /// clip afresh.
  void endAll(std::int64_t frame, std::int64_t bufferStart, double sampleRate,
              tracktion::MidiMessageArray &out) [[clang::nonblocking]];

  /// The version of the clip that a stretch starting afresh plays.
  void begin(std::uint64_t version) [[clang::nonblocking]] {
    version_ = version;
  }

  [[nodiscard]] std::size_t soundingCount() const [[clang::nonblocking]];

private:
  void end(std::size_t pitch, std::int64_t frame, std::int64_t bufferStart,
           double sampleRate, tracktion::MidiMessageArray &out)
      [[clang::nonblocking]];

  std::array<bool, midiPitchCount> sounding_{};
  /// For a pitch that sounds, the frame its note ends on.
  std::array<std::int64_t, midiPitchCount> off_{};
  std::uint64_t version_{0};
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SLOT_NOTES_HPP
