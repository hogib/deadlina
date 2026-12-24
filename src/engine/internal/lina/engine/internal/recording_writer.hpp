// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where recordings leave the audio thread's rings (recorder.hpp) and become
// files and takes (docs/design/05, "Recording into slots", rule 5; 10,
// "Recovery", rule 3).
//
// A thread of LINA's own empties the rings of every track that is armed or
// still has a take under way, every 20 ms: audio goes into a 32-bit floating
// point WAV file in the recording folder, whose header is brought up to date
// once a second, so that a crash loses at most about the last second of what
// was played; MIDI is collected and turned into notes and controller data
// when the take ends. A finished take waits for the main thread
// (finished()). The main thread can also empty the rings itself (drain()), so
// that a test that runs its blocks by hand gets its takes at once and
// whatever the thread did meanwhile. One lock orders the two; the audio thread
// never takes it.
//
// The thread is made with the first armed track and sleeps while nothing is
// armed or under way. The main thread never waits for the disk: watching,
// forgetting and taking finished takes hold a lock that only guards
// bookkeeping; the files are written under another. A track that goes ends
// its takes as far as they got, marked as cut short; a take with no frames
// leaves no file.
#ifndef LINA_ENGINE_INTERNAL_RECORDING_WRITER_HPP
#define LINA_ENGINE_INTERNAL_RECORDING_WRITER_HPP

#include "lina/engine/internal/recorder.hpp"
#include "lina/engine/recording.hpp"

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace juce {
class AudioFormatWriter;
} // namespace juce

namespace lina::engine::internal {

/// The notes and controller data of a MIDI take: `records` in the order they
/// arrived, ticks on the timeline; the take runs from `startTick` to
/// `endTick` (docs/design/08, "Recording" and "Controller data"). Notes
/// count from the take's start; a note held at its end ends there; a second
/// note-on of a sounding pitch ends the note before it. Pitch bend, channel
/// pressure and control changes each become an envelope; other messages are
/// left out.
model::MidiContent midiTakeContent(std::span<const MidiRecord> records,
                                   std::int64_t startTick,
                                   std::int64_t endTick);

class RecordingWriter {
public:
  RecordingWriter();
  ~RecordingWriter();

  RecordingWriter(const RecordingWriter &) = delete;
  RecordingWriter &operator=(const RecordingWriter &) = delete;
  RecordingWriter(RecordingWriter &&) = delete;
  RecordingWriter &operator=(RecordingWriter &&) = delete;

  // --- Main thread ---

  /// Where audio takes are written from the next take on. Empty: nowhere,
  /// and an audio take fails.
  void setFolder(const std::filesystem::path &folder);

  /// Empties the rings of `recorder` from now on, while it is armed (and
  /// until its takes are done).
  void watch(std::shared_ptr<TakeRecorder> recorder, bool armed);
  /// The track of `recorder` is gone: its rings are emptied until its takes
  /// are done, then it is let go.
  void forget(const TakeRecorder *recorder);

  /// Empties every ring now, writing the files on the calling thread,
  /// which waits for the disk. The writer's thread does the same every
  /// 20 ms while anything is armed or under way.
  void drain();
  /// The takes finished since the last call, in the order they finished.
  /// Never waits for the disk.
  [[nodiscard]] std::vector<RecordedTake> finished();

private:
  struct OpenTake;
  struct Source;

  void drainSource(Source &source, bool gone,
                   const std::filesystem::path &folder,
                   std::vector<RecordedTake> &done);
  static OpenTake *find(Source &source, std::uint64_t number);
  bool drainMarks(Source &source, const std::filesystem::path &folder);
  static bool drainData(Source &source);
  static void write(OpenTake &take, const AudioChunk &chunk);
  static bool writeFrames(OpenTake &take, const float *const *channels,
                          int frames);
  /// The take's audio is not written any further, for `problem`.
  static void giveUp(OpenTake &take, std::string problem);
  void startTake(Source &source, const TakeMark &mark,
                 const std::filesystem::path &folder);
  static RecordedTake endTake(Source &source, OpenTake &take,
                              const TakeMark &end);
  /// The end of a take whose track went before its end came.
  static TakeMark cutShort(const OpenTake &take);
  /// Under the state lock.
  [[nodiscard]] bool anyWork() const;
  void runThread(const std::stop_token &stop);

  /// Held while the rings are emptied and the files written: by the
  /// writer's thread, or by whoever calls drain().
  std::mutex drainMutex_;
  /// Held only briefly, never around the disk: what is watched, the
  /// folder, the takes finished, and the thread's sleep.
  mutable std::mutex stateMutex_;
  std::condition_variable_any wake_;
  std::filesystem::path folder_;
  std::vector<std::shared_ptr<Source>> sources_;
  std::vector<RecordedTake> finished_;
  std::size_t openTakes_{0};
  /// Under the drain lock.
  std::uint64_t nextFile_{1};
  std::jthread thread_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_RECORDING_WRITER_HPP
