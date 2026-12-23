// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/slot_notes.hpp"

#include "lina/engine/internal/note_player.hpp"

#include <algorithm>

namespace lina::engine::internal {

void SlotNotePlayer::reset() [[clang::nonblocking]] {
  sounding_.fill(false);
  off_.fill(0);
}

std::size_t SlotNotePlayer::soundingCount() const [[clang::nonblocking]] {
  std::size_t count = 0;
  for (const bool sounding : sounding_) {
    count += sounding ? 1 : 0;
  }
  return count;
}

std::size_t SlotNotePlayer::bound(const SessionPattern &pattern,
                                  const SlotStretch &stretch,
                                  const TimeMap &time) const
    [[clang::nonblocking]] {
  // A note-on and a note-off for every start, and an end for every note
  // that sounds already.
  return (2 *
          pattern.startsIn(stretch.launch, stretch.from, stretch.to, time)) +
         soundingCount();
}

void SlotNotePlayer::end(std::size_t pitch, std::int64_t frame,
                         std::int64_t bufferStart, double sampleRate,
                         tracktion::MidiMessageArray &out)
    [[clang::nonblocking]] {
  sendNoteOff(out, pitch, frame - bufferStart, sampleRate);
  sounding_.at(pitch) = false;
}

void SlotNotePlayer::play(const SessionPattern &pattern,
                          const SlotStretch &stretch, const TimeMap &time,
                          tracktion::MidiMessageArray &out)
    [[clang::nonblocking]] {
  const double rate = time.sampleRate();
  if (stretch.version != version_) {
    version_ = stretch.version;
    for (std::size_t pitch = 0; pitch < midiPitchCount; ++pitch) {
      if (!sounding_.at(pitch)) {
        continue;
      }
      const auto held =
          pattern.across(pitch, stretch.launch, stretch.from, time);
      if (held) {
        off_.at(pitch) = held->off;
      } else {
        end(pitch, stretch.from, stretch.bufferStart, rate, out);
      }
    }
  }
  pattern.forEachNote(stretch.launch, stretch.from, stretch.to, time,
                      [&](const LaunchedNote &note) [[clang::nonblocking]] {
                        const std::size_t pitch = note.pitch % midiPitchCount;
                        if (sounding_.at(pitch)) {
                          // Notes of a pitch do not overlap: it ends here at
                          // the latest.
                          end(pitch, std::min(off_.at(pitch), note.on),
                              stretch.bufferStart, rate, out);
                        }
                        sendNoteOn(out, pitch, note.velocity,
                                   note.on - stretch.bufferStart, rate);
                        sounding_.at(pitch) = true;
                        off_.at(pitch) = note.off;
                      });
  for (std::size_t pitch = 0; pitch < midiPitchCount; ++pitch) {
    if (sounding_.at(pitch) && off_.at(pitch) < stretch.to) {
      end(pitch, std::max(off_.at(pitch), stretch.from), stretch.bufferStart,
          rate, out);
    }
  }
}

void SlotNotePlayer::endAll(std::int64_t frame, std::int64_t bufferStart,
                            double sampleRate, tracktion::MidiMessageArray &out)
    [[clang::nonblocking]] {
  for (std::size_t pitch = 0; pitch < midiPitchCount; ++pitch) {
    if (sounding_.at(pitch)) {
      end(pitch, frame, bufferStart, sampleRate, out);
    }
  }
}

} // namespace lina::engine::internal
