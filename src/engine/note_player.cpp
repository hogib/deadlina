// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/note_player.hpp"

namespace lina::engine::internal {

namespace te = tracktion;

namespace {

std::uint64_t numberOf(const TrackSequence *sequence) [[clang::nonblocking]] {
  return sequence == nullptr ? 0 : sequence->number();
}

} // namespace

void sendNoteOff(te::MidiMessageArray &out, std::size_t pitch,
                 std::int64_t frameInBuffer, double sampleRate)
    [[clang::nonblocking]] {
  out.addMidiMessage(
      juce::MidiMessage::noteOff(sequencerMidiChannel, static_cast<int>(pitch)),
      (static_cast<double>(frameInBuffer) + noteOffOffsetFrames) / sampleRate,
      te::MPESourceID{});
}

void sendNoteOn(te::MidiMessageArray &out, std::size_t pitch,
                std::uint8_t velocity, std::int64_t frameInBuffer,
                double sampleRate) [[clang::nonblocking]] {
  out.addMidiMessage(
      juce::MidiMessage::noteOn(sequencerMidiChannel, static_cast<int>(pitch),
                                juce::uint8{velocity}),
      (static_cast<double>(frameInBuffer) + noteOnOffsetFrames) / sampleRate,
      te::MPESourceID{});
}

void NotePlayer::reset() [[clang::nonblocking]] {
  sounding_.fill(false);
  expectedFrame_ = nowhere;
  playingNumber_ = 0;
}

void NotePlayer::forgetAll() [[clang::nonblocking]] { sounding_.fill(false); }

std::size_t NotePlayer::soundingCount() const [[clang::nonblocking]] {
  std::size_t count = 0;
  for (const bool sounding : sounding_) {
    count += sounding ? 1 : 0;
  }
  return count;
}

bool NotePlayer::mustCheck(const TrackSequence *sequence,
                           const SequencerBlock &block) const
    [[clang::nonblocking]] {
  return block.start != expectedFrame_ || numberOf(sequence) != playingNumber_;
}

std::size_t NotePlayer::bound(const TrackSequence *sequence,
                              const SequencerBlock &block) const
    [[clang::nonblocking]] {
  if (!block.playing) {
    return soundingCount();
  }
  std::size_t count = 0;
  if (block.starting || mustCheck(sequence, block)) {
    count += soundingCount();
  }
  if (sequence != nullptr) {
    count += block.starting ? midiPitchCount : 0;
    count += sequence->eventsIn(block.start, block.start + block.length);
  }
  return count;
}

void NotePlayer::play(const TrackSequence *sequence,
                      const SequencerBlock &block, te::MidiMessageArray &out,
                      double sampleRate) [[clang::nonblocking]] {
  if (!block.playing) {
    endAll(out, block.offset, sampleRate);
    moveOn(sequence, block);
    return;
  }
  if (block.starting) {
    endAll(out, block.offset, sampleRate);
    if (sequence != nullptr) {
      chase(*sequence, block, out, sampleRate);
    }
  } else if (mustCheck(sequence, block)) {
    endUnheld(sequence, block, out, sampleRate);
  }
  if (sequence != nullptr) {
    playEvents(*sequence, block, out, sampleRate);
  }
  moveOn(sequence, block);
}

void NotePlayer::stop(te::MidiMessageArray &out, std::int64_t frameInBuffer,
                      double sampleRate) [[clang::nonblocking]] {
  endAll(out, frameInBuffer, sampleRate);
  expectedFrame_ = nowhere;
}

void NotePlayer::skip(const TrackSequence *sequence,
                      const SequencerBlock &block) [[clang::nonblocking]] {
  sounding_.fill(false);
  moveOn(sequence, block);
}

void NotePlayer::moveOn(const TrackSequence *sequence,
                        const SequencerBlock &block) [[clang::nonblocking]] {
  expectedFrame_ = block.playing ? block.start + block.length : nowhere;
  playingNumber_ = numberOf(sequence);
}

void NotePlayer::endAll(te::MidiMessageArray &out, std::int64_t frameInBuffer,
                        double sampleRate) [[clang::nonblocking]] {
  for (std::size_t pitch = 0; pitch < midiPitchCount; ++pitch) {
    // The index is below the size of the array, so at() never throws.
    if (sounding_.at(pitch)) {
      sendNoteOff(out, pitch, frameInBuffer, sampleRate);
      sounding_.at(pitch) = false;
    }
  }
}

void NotePlayer::endUnheld(const TrackSequence *sequence,
                           const SequencerBlock &block,
                           te::MidiMessageArray &out, double sampleRate)
    [[clang::nonblocking]] {
  for (std::size_t pitch = 0; pitch < midiPitchCount; ++pitch) {
    if (sounding_.at(pitch) &&
        (sequence == nullptr ||
         sequence->across(pitch, block.start) == nullptr)) {
      sendNoteOff(out, pitch, block.offset, sampleRate);
      sounding_.at(pitch) = false;
    }
  }
}

void NotePlayer::chase(const TrackSequence &sequence,
                       const SequencerBlock &block, te::MidiMessageArray &out,
                       double sampleRate) [[clang::nonblocking]] {
  for (std::size_t pitch = 0; pitch < midiPitchCount; ++pitch) {
    // A note that ends on the frame is over; one that starts on it is
    // played with the block's events.
    const PlayedNote *note = sequence.across(pitch, block.start);
    if (note != nullptr && note->off > block.start) {
      sendNoteOn(out, pitch, note->velocity, block.offset, sampleRate);
      sounding_.at(pitch) = true;
    }
  }
}

void NotePlayer::playEvents(const TrackSequence &sequence,
                            const SequencerBlock &block,
                            te::MidiMessageArray &out, double sampleRate)
    [[clang::nonblocking]] {
  const std::int64_t end = block.start + block.length;
  const auto &clips = sequence.clips();
  for (std::size_t index = sequence.firstEndingFrom(block.start);
       index < clips.size() && clips.at(index).playback->startFrame() < end;
       ++index) {
    const ClipPlayback &clip = *clips.at(index).playback;
    const auto &events = clip.events().events;
    for (std::size_t at = clip.firstEventFrom(block.start);
         at < events.size() && events.at(at).frame < end; ++at) {
      const NoteEvent &event = events.at(at);
      const std::size_t pitch = event.pitch % midiPitchCount;
      const std::int64_t frameInBuffer =
          event.frame - block.start + block.offset;
      if (event.isNoteOn()) {
        sendNoteOn(out, pitch, event.velocity, frameInBuffer, sampleRate);
        sounding_.at(pitch) = true;
      } else if (sounding_.at(pitch)) {
        sendNoteOff(out, pitch, frameInBuffer, sampleRate);
        sounding_.at(pitch) = false;
      }
    }
  }
}

} // namespace lina::engine::internal
