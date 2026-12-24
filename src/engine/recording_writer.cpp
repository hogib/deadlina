// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/recording_writer.hpp"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <iterator>
#include <map>
#include <optional>
#include <system_error>
#include <tuple>
#include <utility>

namespace lina::engine::internal {

namespace {

constexpr std::uint8_t statusMask = 0xF0;
constexpr std::uint8_t noteOff = 0x80;
constexpr std::uint8_t noteOn = 0x90;
constexpr std::uint8_t controlChange = 0xB0;
constexpr std::uint8_t channelPressure = 0xD0;
constexpr std::uint8_t pitchBend = 0xE0;
constexpr std::uint8_t dataMask = 0x7F;
constexpr std::int32_t pitchBendCentre = 8'192;
constexpr unsigned dataBits = 7;
constexpr std::size_t pitchCount = 128;

constexpr auto drainInterval = std::chrono::milliseconds(20);

/// The order the model keeps controller envelopes in.
auto envelopeKey(model::ControllerKind kind, std::uint8_t controller) {
  return std::pair(static_cast<int>(kind), static_cast<int>(controller));
}

} // namespace

model::MidiContent midiTakeContent(std::span<const MidiRecord> records,
                                   std::int64_t startTick,
                                   std::int64_t endTick) {
  model::MidiContent content;
  struct Held {
    std::int64_t tick{0};
    std::uint8_t velocity{0};
  };
  std::array<std::optional<Held>, pitchCount> held{};
  const auto end = [&](std::uint8_t pitch, std::int64_t tick) {
    auto &note = held.at(pitch);
    if (!note) {
      return;
    }
    // A note lasts a tick at least; one that would not, because the same
    // pitch starts again on its tick, is left out.
    if (tick > note->tick) {
      model::Note made;
      made.pitch = pitch;
      made.start = model::TickPosition{note->tick - startTick};
      made.length = model::TickDuration{tick - note->tick};
      made.velocity = note->velocity;
      content.notes.push_back(made);
    }
    note.reset();
  };
  std::map<std::pair<int, int>, model::ControllerEnvelope> envelopes;
  const auto point = [&](model::ControllerKind kind, std::uint8_t controller,
                         std::int64_t tick, std::int32_t value) {
    auto &envelope = envelopes[envelopeKey(kind, controller)];
    envelope.kind = kind;
    envelope.controller = controller;
    envelope.points.push_back(
        {.time = model::TickPosition{tick - startTick}, .value = value});
  };
  for (const MidiRecord &record : records) {
    const std::int64_t tick = std::clamp(record.tick, startTick, endTick);
    const auto status =
        static_cast<std::uint8_t>(record.bytes.at(0) & statusMask);
    const auto first = static_cast<std::uint8_t>(record.bytes.at(1) & dataMask);
    const auto second =
        static_cast<std::uint8_t>(record.bytes.at(2) & dataMask);
    if (status == noteOn && second != 0) {
      end(first, tick);
      if (tick < endTick) {
        held.at(first) = Held{.tick = tick, .velocity = second};
      }
    } else if (status == noteOff || status == noteOn) {
      end(first, tick);
    } else if (status == controlChange) {
      point(model::ControllerKind::ControlChange, first, tick, second);
    } else if (status == channelPressure) {
      point(model::ControllerKind::ChannelPressure, 0, tick, first);
    } else if (status == pitchBend) {
      const std::int32_t value =
          static_cast<std::int32_t>(
              (static_cast<unsigned>(second) << dataBits) | first) -
          pitchBendCentre;
      point(model::ControllerKind::PitchBend, 0, tick, value);
    }
  }
  // Notes held when recording ends end with it (doc 08, "Recording", 3).
  for (std::size_t pitch = 0; pitch < held.size(); ++pitch) {
    end(static_cast<std::uint8_t>(pitch), endTick);
  }
  std::ranges::sort(content.notes,
                    [](const model::Note &a, const model::Note &b) {
                      return std::pair(a.start.ticks, a.pitch) <
                             std::pair(b.start.ticks, b.pitch);
                    });
  for (auto &[key, envelope] : envelopes) {
    std::ranges::stable_sort(envelope.points, {},
                             &model::ControllerPoint::time);
    content.controllers.push_back(std::move(envelope));
  }
  return content;
}

/// A take the writer has been told of and not yet finished.
struct RecordingWriter::OpenTake {
  TakeMark start;
  std::optional<TakeMark> end;
  std::filesystem::path file;
  std::unique_ptr<juce::AudioFormatWriter> writer;
  /// Frames (with silence) or messages taken from the rings, and frames in
  /// the file.
  std::uint64_t consumed{0};
  std::uint64_t written{0};
  std::uint64_t sinceFlush{0};
  std::vector<MidiRecord> midi;
  std::string problem;
};

/// The rings of one track, and its takes under way.
struct RecordingWriter::Source {
  std::shared_ptr<TakeRecorder> recorder;
  // Under the state lock.
  bool armed{false};
  bool gone{false};
  // Under the drain lock.
  std::vector<OpenTake> open;
};

RecordingWriter::RecordingWriter() = default;

RecordingWriter::~RecordingWriter() {
  thread_ = {};
  // A take the engine is torn down under keeps what was written.
}

void RecordingWriter::setFolder(const std::filesystem::path &folder) {
  const std::scoped_lock lock(stateMutex_);
  folder_ = folder;
}

void RecordingWriter::watch(std::shared_ptr<TakeRecorder> recorder,
                            bool armed) {
  {
    const std::scoped_lock lock(stateMutex_);
    const auto found = std::ranges::find_if(sources_, [&](const auto &source) {
      return source->recorder == recorder;
    });
    if (found != sources_.end()) {
      (*found)->armed = armed;
    } else {
      auto source = std::make_shared<Source>();
      source->recorder = std::move(recorder);
      source->armed = armed;
      sources_.push_back(std::move(source));
    }
    if (armed && !thread_.joinable()) {
      thread_ = std::jthread(
          [this](const std::stop_token &stop) { runThread(stop); });
    }
  }
  wake_.notify_all();
}

void RecordingWriter::forget(const TakeRecorder *recorder) {
  {
    const std::scoped_lock lock(stateMutex_);
    for (const auto &source : sources_) {
      if (source->recorder.get() == recorder) {
        source->gone = true;
        source->armed = false;
      }
    }
  }
  wake_.notify_all();
}

std::vector<RecordedTake> RecordingWriter::finished() {
  const std::scoped_lock lock(stateMutex_);
  return std::exchange(finished_, {});
}

void RecordingWriter::drain() {
  const std::scoped_lock drainLock(drainMutex_);
  std::vector<std::shared_ptr<Source>> sources;
  std::vector<bool> gone;
  std::filesystem::path folder;
  {
    const std::scoped_lock lock(stateMutex_);
    sources = sources_;
    for (const auto &source : sources) {
      gone.push_back(source->gone);
    }
    folder = folder_;
  }
  // The disk is written with no lock the main thread takes.
  std::vector<RecordedTake> done;
  std::vector<const Source *> ended;
  std::size_t open = 0;
  for (std::size_t index = 0; index < sources.size(); ++index) {
    drainSource(*sources.at(index), gone.at(index), folder, done);
    open += sources.at(index)->open.size();
    if (gone.at(index)) {
      ended.push_back(sources.at(index).get());
    }
  }
  const std::scoped_lock lock(stateMutex_);
  std::ranges::move(done, std::back_inserter(finished_));
  // A track that was gone when the drain began has had its takes ended: it
  // is let go, and what is left in its rings belongs to no take it knows.
  std::erase_if(sources_, [&ended](const std::shared_ptr<Source> &source) {
    return std::ranges::find(ended, source.get()) != ended.end();
  });
  openTakes_ = open;
}

void RecordingWriter::giveUp(OpenTake &take, std::string problem) {
  take.problem = std::move(problem);
  take.writer.reset();
}

RecordingWriter::OpenTake *RecordingWriter::find(Source &source,
                                                 std::uint64_t number) {
  const auto found =
      std::ranges::find_if(source.open, [number](const OpenTake &take) {
        return take.start.take == number;
      });
  return found == source.open.end() ? nullptr : &*found;
}

bool RecordingWriter::drainMarks(Source &source,
                                 const std::filesystem::path &folder) {
  bool moved = false;
  while (const auto mark = source.recorder->marks().pop()) {
    moved = true;
    if (mark->kind == TakeMark::Kind::Start) {
      startTake(source, *mark, folder);
    } else if (OpenTake *take = find(source, mark->take)) {
      take->end = *mark;
    }
  }
  return moved;
}

void RecordingWriter::write(OpenTake &take, const AudioChunk &chunk) {
  if (take.writer == nullptr) {
    return;
  }
  const std::uint32_t channels = take.start.channels;
  std::array<std::array<float, AudioChunk::maxFrames>, AudioChunk::maxChannels>
      planes{};
  std::array<const float *, AudioChunk::maxChannels> pointers{};
  for (std::uint32_t channel = 0; channel < channels; ++channel) {
    pointers.at(channel) = planes.at(channel).data();
  }
  // Silence in place of frames lost to a full ring, then the frames.
  for (std::uint64_t left = chunk.silenceBefore; left > 0;) {
    const auto count =
        static_cast<int>(std::min<std::uint64_t>(left, AudioChunk::maxFrames));
    if (!writeFrames(take, pointers.data(), count)) {
      return;
    }
    left -= static_cast<std::uint64_t>(count);
  }
  for (std::uint32_t channel = 0; channel < channels; ++channel) {
    for (std::uint32_t frame = 0; frame < chunk.frames; ++frame) {
      planes.at(channel).at(frame) =
          chunk.samples.at((frame * channels) + channel);
    }
  }
  std::ignore =
      writeFrames(take, pointers.data(), static_cast<int>(chunk.frames));
}

bool RecordingWriter::writeFrames(OpenTake &take, const float *const *channels,
                                  int frames) {
  if (!take.writer->writeFromFloatArrays(
          channels, static_cast<int>(take.start.channels), frames)) {
    giveUp(take, "writing " + take.file.string() + " failed");
    return false;
  }
  take.written += static_cast<std::uint64_t>(frames);
  take.sinceFlush += static_cast<std::uint64_t>(frames);
  if (static_cast<double>(take.sinceFlush) >= take.start.sampleRate) {
    // The header says how long the file is now: a crash keeps this.
    take.writer->flush();
    take.sinceFlush = 0;
  }
  return true;
}

bool RecordingWriter::drainData(Source &source) {
  bool moved = false;
  // Data of a take whose start mark has not been seen yet waits for it.
  while (const AudioChunk *chunk = source.recorder->audio().peek()) {
    OpenTake *take = find(source, chunk->take);
    if (take == nullptr) {
      break;
    }
    write(*take, *chunk);
    take->consumed += chunk->silenceBefore + chunk->frames;
    source.recorder->audio().drop();
    moved = true;
  }
  while (const MidiRecord *record = source.recorder->midi().peek()) {
    OpenTake *take = find(source, record->take);
    if (take == nullptr) {
      break;
    }
    take->midi.push_back(*record);
    ++take->consumed;
    source.recorder->midi().drop();
    moved = true;
  }
  return moved;
}

void RecordingWriter::drainSource(Source &source, bool gone,
                                  const std::filesystem::path &folder,
                                  std::vector<RecordedTake> &done) {
  // Marks again after data: a take's start may have arrived meanwhile.
  for (bool moved = true; moved;) {
    moved = drainMarks(source, folder);
    moved = drainData(source) || moved;
  }
  std::erase_if(source.open, [&](OpenTake &take) {
    if (take.end && take.consumed >= take.end->count) {
      done.push_back(endTake(source, take, *take.end));
      return true;
    }
    if (!gone) {
      return false;
    }
    // Its track went before the take ended: as far as it got. Whatever its
    // capture says later is for a take the writer no longer knows.
    done.push_back(endTake(source, take, cutShort(take)));
    return true;
  });
}

TakeMark RecordingWriter::cutShort(const OpenTake &take) {
  TakeMark end = take.start;
  end.kind = TakeMark::Kind::End;
  end.cutShort = true;
  end.thenPlay = false;
  end.count = take.consumed;
  if (take.end) {
    end.tick = take.end->tick;
    end.lost = take.end->lost;
    return end;
  }
  // As long as what arrived, at the tempo it started at.
  if (!take.midi.empty()) {
    end.tick = take.midi.back().tick + 1;
    return end;
  }
  const TimeMap time(
      model::Tempo::fromHundredths(take.start.tempo).value_or(model::Tempo{}),
      take.start.sampleRate);
  end.tick = time.firstTickFrom(time.frame(take.start.tick) +
                                static_cast<std::int64_t>(take.consumed));
  return end;
}

void RecordingWriter::startTake(Source &source, const TakeMark &mark,
                                const std::filesystem::path &folder) {
  OpenTake take;
  take.start = mark;
  if (source.recorder->isAudio()) {
    if (folder.empty()) {
      take.problem = "no folder to record into was set";
    } else {
      std::error_code error;
      std::filesystem::create_directories(folder, error);
      const std::string prefix =
          "take-" + std::to_string(source.recorder->track().value) + "-";
      take.file = folder / (prefix + std::to_string(nextFile_++) + ".wav");
      while (std::filesystem::exists(take.file, error)) {
        take.file = folder / (prefix + std::to_string(nextFile_++) + ".wav");
      }
      auto stream = std::make_unique<juce::FileOutputStream>(
          juce::File(juce::String(take.file.string())));
      if (!stream->openedOk()) {
        giveUp(take, "cannot create " + take.file.string());
      } else {
        // Given a stream and 32-bit samples, WavAudioFormat makes a writer
        // for any number of channels, and the writer takes the stream over
        // (JUCE's ownership idiom).
        juce::WavAudioFormat wav;
        constexpr int floatBits = 32;
        take.writer.reset(wav.createWriterFor(
            stream.release(), mark.sampleRate,
            std::max<std::uint32_t>(mark.channels, 1), floatBits, {}, 0));
      }
    }
  }
  source.open.push_back(std::move(take));
}

RecordedTake RecordingWriter::endTake(Source &source, OpenTake &take,
                                      const TakeMark &end) {
  RecordedTake made;
  made.track = source.recorder->track();
  if (take.start.slot.assigned()) {
    made.slot = take.start.slot;
  }
  made.start = model::TickPosition{take.start.tick};
  made.length = model::TickDuration{
      std::max<std::int64_t>(end.tick - take.start.tick, 1),
  };
  made.playsOnArrival = end.thenPlay;
  made.lost = end.lost;
  made.problem = take.problem;
  if (made.problem.empty() && end.cutShort) {
    made.problem = "the recording was cut short";
  }
  if (!source.recorder->isAudio()) {
    made.content = midiTakeContent(take.midi, take.start.tick, end.tick);
    return made;
  }
  // Closing the writer completes the file's header.
  take.writer.reset();
  if (take.written == 0) {
    // Nothing to keep: the file goes.
    std::error_code error;
    if (!take.file.empty()) {
      std::filesystem::remove(take.file, error);
    }
    if (made.problem.empty()) {
      made.problem = "nothing was recorded";
    }
  }
  made.content = RecordedAudio{
      .file = take.written == 0 ? std::filesystem::path() : take.file,
      .frames = static_cast<std::int64_t>(take.written),
      .sampleRate = static_cast<std::uint32_t>(take.start.sampleRate),
      .channels = std::max<std::uint32_t>(take.start.channels, 1),
  };
  return made;
}

bool RecordingWriter::anyWork() const {
  return openTakes_ > 0 ||
         std::ranges::any_of(sources_, [](const auto &source) {
           return source->armed || source->gone;
         });
}

void RecordingWriter::runThread(const std::stop_token &stop) {
  for (;;) {
    {
      // Asleep while nothing is armed or under way.
      std::unique_lock lock(stateMutex_);
      wake_.wait(lock, stop, [this] { return anyWork(); });
    }
    if (stop.stop_requested()) {
      return;
    }
    drain();
    std::unique_lock lock(stateMutex_);
    wake_.wait_for(lock, stop, drainInterval, [] { return false; });
  }
}

} // namespace lina::engine::internal
