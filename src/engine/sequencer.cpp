// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/sequencer.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace lina::engine::internal {

namespace te = tracktion;

namespace {

constexpr std::uint8_t statusMask = 0xF0;
constexpr std::uint8_t dataMask = 0x7F;
constexpr std::uint8_t noteOffStatus = 0x80;
constexpr std::uint8_t noteOnStatus = 0x90;
constexpr std::uint8_t programChangeStatus = 0xC0;
constexpr std::uint8_t pressureStatus = 0xD0;
constexpr std::uint8_t systemStatus = 0xF0;
constexpr std::uint8_t controlStatus = 0xB0;
constexpr std::uint8_t pitchBendStatus = 0xE0;
constexpr int pitchBendCentre = 8'192;
constexpr unsigned dataBits = 7;

/// The controllers that a reset of all controllers puts back (MIDI RP-015),
/// and the values they go back to: modulation, expression, and the sustain,
/// portamento, sostenuto and soft pedals.
constexpr std::array<std::pair<int, int>, SequencerPlugin::latchedControllers>
    resettable{
        {
            {1, 0},
            {11, 127},
            {64, 0},
            {65, 0},
            {66, 0},
            {67, 0},
        },
};

} // namespace

SequencerPlugin::SequencerPlugin(const te::PluginCreationInfo &info)
    : Plugin(info) {}

SequencerPlugin::~SequencerPlugin() {
  // Whatever was being recorded ends with the track.
  capture_.abort(recorder_.latest().get());
  notifyListenersOfDeletion();
}

juce::ValueTree SequencerPlugin::create() {
  return te::createValueTree(te::IDs::PLUGIN, te::IDs::type, xmlTypeName);
}

void SequencerPlugin::publish(std::vector<SequencedClip> clips,
                              double sampleRate,
                              std::shared_ptr<const SessionContent> session) {
  publish(std::move(clips), sampleRate, std::move(session), false);
}

void SequencerPlugin::publish(std::vector<SequencedClip> clips,
                              double sampleRate,
                              std::shared_ptr<const SessionContent> session,
                              bool newOutlet) {
  auto publication = std::make_shared<Publication>();
  publication->sequence = std::make_shared<const TrackSequence>(
      ++lastNumber_, sampleRate, std::move(clips));
  publication->session = std::move(session);
  const std::size_t room =
      roomFor(*publication->sequence, publication->session.get());
  const std::shared_ptr<const Publication> newest = publications_.latest();
  if (newOutlet || newest == nullptr || newest->outlet->capacity() < room) {
    // The audio thread starts on the new outlet with this publication; the
    // old one goes when the publications that hold it go. Buffers are made
    // only while a playback graph holds the plugin; initialise() makes them
    // otherwise.
    publication->outlet = std::make_shared<MidiOutlet>();
    if (inGraph_) {
      publication->outlet->prepare(room);
    } else {
      publication->outlet->releaseFor(room);
    }
  } else {
    publication->outlet = newest->outlet;
    if (inGraph_) {
      publication->outlet->supply();
    }
  }
  publications_.publish(std::move(publication));
}

std::shared_ptr<const TrackSequence> SequencerPlugin::published() const {
  const auto newest = publications_.latest();
  return newest == nullptr ? nullptr : newest->sequence;
}

std::shared_ptr<const SessionContent>
SequencerPlugin::publishedSession() const {
  const auto newest = publications_.latest();
  return newest == nullptr ? nullptr : newest->session;
}

void SequencerPlugin::requestStart() { startPending_.store(true); }

std::uint64_t SequencerPlugin::blocksDropped() const {
  return blocksDropped_.load(std::memory_order_relaxed);
}

MidiOutlet *SequencerPlugin::outlet() const {
  const auto newest = publications_.latest();
  return newest == nullptr ? nullptr : newest->outlet.get();
}

std::size_t SequencerPlugin::room() const {
  return outlet() == nullptr ? 0 : outlet()->capacity();
}

std::size_t SequencerPlugin::buffersReady() const {
  return outlet() == nullptr ? 0 : outlet()->freshCount();
}

bool SequencerPlugin::buffersAccountedFor() const {
  return outlet() == nullptr ||
         outlet()->accountedCount() == outlet()->ownedCount();
}

std::size_t SequencerPlugin::roomFor(const TrackSequence &sequence,
                                     const SessionContent *session) const {
  // The arrangement's block (planBound()): ending what sounds and chasing,
  // besides its events. A track with slot clips can switch sources twice in
  // a block, ending every pitch each time, and play two clips.
  const bool slots = session != nullptr && !session->patterns.empty();
  const std::size_t fixed =
      ((slots ? 4 : 2) * midiPitchCount) + incomingRoom + liveRoom;
  std::size_t events = 0;
  for (const SequencedClip &clip : sequence.clips()) {
    events += clip.playback->events().events.size();
  }
  // Working out the densest stretch reads every event; it is not needed
  // when the room there is takes all of them.
  if (fixed + events > room()) {
    events = sequence.densestStretch(blockFrames_);
  }
  if (slots) {
    // The ticks one block can span, with one to spare for rounding.
    const std::int64_t ticks = session->time.firstTickFrom(blockFrames_) + 2;
    std::size_t densest = 0;
    for (const auto &pattern : session->patterns) {
      densest = std::max(densest, pattern->densestStart(ticks));
    }
    // A note-on and a note-off for each start, of the two clips a block can
    // hold.
    events += 4 * densest;
  }
  const std::size_t needed =
      (fixed + events + roomStep - 1) / roomStep * roomStep;
  return std::clamp(needed, leastRoom, mostRoom);
}

void SequencerPlugin::initialise(const te::PluginInitialisationInfo &info) {
  ++graphsPrepared_;
  sampleRate_.store(info.sampleRate);
  blockFrames_ = std::max(assumedBlockFrames,
                          static_cast<std::int64_t>(info.blockSizeSamples));
  if (inGraph_) {
    // The device has changed while an older graph still holds the plugin,
    // and the audio thread may be running it: what it uses is left alone,
    // and the newest sequence goes out again with buffers for the new
    // graph.
    if (const auto newest = publications_.latest()) {
      publish(newest->sequence->clips(), newest->sequence->sampleRate(),
              newest->session, true);
    }
    return;
  }
  // No graph holds the plugin: the audio thread does not run it.
  inGraph_ = true;
  player_.reset();
  slots_.reset();
  sounding_ = LaneSource::Silence;
  liveSounding_.fill(false);
  publications_.retire();
  recorder_.retire();
  if (const auto newest = publications_.latest()) {
    newest->outlet->prepare(
        std::max(newest->outlet->capacity(),
                 roomFor(*newest->sequence, newest->session.get())));
  }
}

void SequencerPlugin::initialiseWithoutStopping(
    [[maybe_unused]] const te::PluginInitialisationInfo &info) {
  ++graphsPrepared_;
  publications_.retire();
  recorder_.retire();
  if (auto *current = outlet()) {
    current->supply();
  }
}

void SequencerPlugin::deinitialise() {
  // The last graph that held the plugin is gone, and with it the engine's
  // buffers that were the sequencer's.
  // What was being recorded ends here (a device closed, a render, a new
  // run), and the next graph's blocks are counted afresh.
  inGraph_ = false;
  player_.reset();
  slots_.reset();
  sounding_ = LaneSource::Silence;
  liveSounding_.fill(false);
  latched_ = {};
  capture_.abort(recorder_.latest().get());
  cursor_ = {};
  publications_.retire();
  recorder_.retire();
  if (auto *current = outlet()) {
    current->release();
  }
}

void SequencerPlugin::applyToBuffer(const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  auto *out = context.bufferForMidiMessages;
  if (out == nullptr) {
    return;
  }
  if (out->isAllNotesOff) {
    player_.forgetAll();
    slots_.reset();
    liveSounding_.fill(false);
  }
  if (const Publication *latest = publications_.take()) {
    play(*latest, context, *out);
  }
  // Nothing was ever published, or the block is done with what was.
  publications_.release();
}

void SequencerPlugin::play(const Publication &latest,
                           const te::PluginRenderContext &context,
                           te::MidiMessageArray &out) [[clang::nonblocking]] {
  const double sampleRate = sampleRate_.load(std::memory_order_relaxed);
  const TrackSequence *sequence = latest.sequence->sampleRate() == sampleRate
                                      ? latest.sequence.get()
                                      : nullptr;
  // A count-in's blocks hold the clips; live MIDI is heard all the same.
  const bool playing = context.isPlaying && !live_->held();
  const SequencerBlock block{
      .start = te::toSamples(context.editTime.getStart(), sampleRate),
      .length = context.bufferNumSamples,
      .playing = playing,
      .starting = playing && startPending_.exchange(false),
  };
  const bool rendering = live_->rendering();
  Live live{
      .events = {},
      .offset = 0,
      .length = block.length,
      .settings = TrackInputSettings::unpack(
          inputSettings_.load(std::memory_order_relaxed)),
      .heard = false,
  };
  if (!rendering) {
    const InputBlock &input = live_->block();
    const InputCursor::Part part = cursor_.next(input, block.length);
    live.offset = part.offset;
    const auto from = std::ranges::lower_bound(input.midi, part.offset, {},
                                               &LiveMidiEvent::offset);
    const auto to = std::ranges::lower_bound(
        input.midi, part.offset + part.frames, {}, &LiveMidiEvent::offset);
    live.events = std::span(from, to);
  }
  // What slot clips hold is in ticks: they are placed at the rate the plugin
  // runs at, also while the newest content was made for another.
  const SessionContent *session =
      sampleRate > 0.0 ? latest.session.get() : nullptr;
  if (session == nullptr) {
    live.heard = hearsInput(live.settings, false, rendering);
    send(latest, sequence, block,
         {.plan = nullptr, .session = nullptr, .time = nullptr, .live = live},
         out);
    return;
  }
  const TimeMap time = session->time.atRate(sampleRate);
  const LanePlan &plan = lane_.advance(
      {
          .start = block.start,
          .length = block.length,
          .playing = block.playing,
          .starting = block.starting,
          .armed = live.settings.armed,
          .arrangementRecord = live_->arrangementRecord(),
          .startTick = block.starting ? std::optional(live_->runStartTick())
                                      : std::nullopt,
      },
      time, session->timings);
  // Live MIDI plays over the track's clips.
  live.heard = hearsInput(live.settings, false, rendering);
  if (!rendering) {
    recordLive(plan, time, block, live);
  }
  send(latest, sequence, block,
       {.plan = &plan, .session = session, .time = &time, .live = live}, out);
}

void SequencerPlugin::recordLive(const LanePlan &plan, const TimeMap &time,
                                 const SequencerBlock &block, const Live &live)
    [[clang::nonblocking]] {
  // Nothing to do on a track that cannot record, or while nothing records.
  TakeRecorder *recorder = recorder_.take();
  if (recorder == nullptr ||
      (plan.recordCount == 0 && capture_.active() == 0)) {
    recorder_.release();
    return;
  }
  const TakeCapture::Block where{
      .timelineStart = block.start,
      .deviceStart = live_->block().deviceFrame + live.offset,
      .length = block.length,
      .playing = block.playing,
  };
  capture_.begin(recorder, where, plan.recordEvents(), live_->latency().midi, 0,
                 time);
  for (const LiveMidiEvent &event : live.events) {
    const auto status =
        static_cast<std::uint8_t>(event.bytes.at(0) & statusMask);
    if (live.settings.takesMidiFrom(event.device) && status >= noteOffStatus &&
        status < systemStatus) {
      capture_.captureMidi(*recorder, time,
                           where.deviceStart + (event.offset - live.offset),
                           event.bytes);
    }
  }
  capture_.finish(*recorder, where);
  recorder_.release();
}

std::size_t SequencerPlugin::liveBound(const Live &live) const
    [[clang::nonblocking]] {
  if (!live.heard) {
    return static_cast<std::size_t>(std::ranges::count(liveSounding_, true)) +
           latched_.count();
  }
  return std::min(live.events.size(), liveMessages);
}

void SequencerPlugin::playLive(const Live &live, double sampleRate,
                               te::MidiMessageArray &out)
    [[clang::nonblocking]] {
  if (!live.heard) {
    for (std::size_t pitch = 0; pitch < liveSounding_.size(); ++pitch) {
      if (liveSounding_.at(pitch)) {
        sendNoteOff(out, pitch, 0, sampleRate);
        liveSounding_.at(pitch) = false;
      }
    }
    resetLatched(sampleRate, out);
    return;
  }
  std::size_t sent = 0;
  for (const LiveMidiEvent &event : live.events) {
    if (sent == liveMessages) {
      break;
    }
    const auto status =
        static_cast<std::uint8_t>(event.bytes.at(0) & statusMask);
    if (!live.settings.takesMidiFrom(event.device) || status < noteOffStatus ||
        status >= systemStatus) {
      continue;
    }
    const std::int64_t frame = event.offset - live.offset;
    const std::size_t pitch = event.bytes.at(1) & dataMask;
    const auto velocity =
        static_cast<std::uint8_t>(event.bytes.at(2) & dataMask);
    if (status == noteOnStatus && velocity != 0) {
      sendNoteOn(out, pitch, velocity, frame, sampleRate);
      liveSounding_.at(pitch) = true;
    } else if (status == noteOnStatus || status == noteOffStatus) {
      // Only a note that was passed on is ended.
      if (!liveSounding_.at(pitch)) {
        continue;
      }
      sendNoteOff(out, pitch, frame, sampleRate);
      liveSounding_.at(pitch) = false;
    } else {
      // Every other channel message, on the sequencer's channel.
      const double time =
          (static_cast<double>(frame) + noteOnOffsetFrames) / sampleRate;
      const int first = event.bytes.at(1) & dataMask;
      const int second = event.bytes.at(2) & dataMask;
      const bool oneByte =
          status == programChangeStatus || status == pressureStatus;
      out.addMidiMessage(oneByte
                             ? juce::MidiMessage(status, first, time)
                             : juce::MidiMessage(status, first, second, time),
                         time, te::MPESourceID{});
      latch(status, first, second);
    }
    ++sent;
  }
}

void SequencerPlugin::latch(std::uint8_t status, int first, int second)
    [[clang::nonblocking]] {
  if (status == pitchBendStatus) {
    latched_.bend =
        static_cast<int>((static_cast<unsigned>(second) << dataBits) |
                         static_cast<unsigned>(first)) != pitchBendCentre;
  } else if (status == pressureStatus) {
    latched_.pressure = first != 0;
  } else if (status == controlStatus) {
    for (std::size_t index = 0; index < resettable.size(); ++index) {
      if (resettable.at(index).first == first) {
        latched_.controllers.at(index) = second != resettable.at(index).second;
      }
    }
  }
}

void SequencerPlugin::resetLatched(double sampleRate, te::MidiMessageArray &out)
    [[clang::nonblocking]] {
  const double time = noteOffOffsetFrames / sampleRate;
  for (std::size_t index = 0; index < resettable.size(); ++index) {
    if (latched_.controllers.at(index)) {
      out.addMidiMessage(juce::MidiMessage::controllerEvent(
                             sequencerMidiChannel, resettable.at(index).first,
                             resettable.at(index).second),
                         time, te::MPESourceID{});
    }
  }
  if (latched_.bend) {
    out.addMidiMessage(
        juce::MidiMessage::pitchWheel(sequencerMidiChannel, pitchBendCentre),
        time, te::MPESourceID{});
  }
  if (latched_.pressure) {
    out.addMidiMessage(
        juce::MidiMessage::channelPressureChange(sequencerMidiChannel, 0), time,
        te::MPESourceID{});
  }
  latched_ = {};
}

std::size_t SequencerPlugin::Latched::count() const [[clang::nonblocking]] {
  return static_cast<std::size_t>(std::ranges::count(controllers, true)) +
         (bend ? 1U : 0U) + (pressure ? 1U : 0U);
}

void SequencerPlugin::send(const Publication &latest,
                           const TrackSequence *sequence,
                           const SequencerBlock &block,
                           const Scheduled &scheduled,
                           te::MidiMessageArray &out) [[clang::nonblocking]] {
  const double sampleRate = sampleRate_.load(std::memory_order_relaxed);
  const LanePlan *plan = scheduled.plan;
  const std::size_t ours =
      (plan == nullptr ? player_.bound(sequence, block)
                       : planBound(*plan, sequence, *scheduled.session,
                                   *scheduled.time, block)) +
      liveBound(scheduled.live);
  if (ours == 0) {
    // Nothing to send; the record moves on with the block.
    if (plan == nullptr) {
      player_.play(sequence, block, out, sampleRate);
    } else {
      playPlan(latest, *plan, sequence, *scheduled.session, *scheduled.time,
               block, out);
    }
    return;
  }
  auto *buffer =
      latest.outlet->acquire(static_cast<std::size_t>(out.size()) + ours);
  if (buffer == nullptr) {
    const bool liveHeld =
        std::ranges::find(liveSounding_, true) != liveSounding_.end();
    if (player_.soundingCount() + slots_.soundingCount() > 0 || liveHeld) {
      out.isAllNotesOff = true;
    }
    liveSounding_.fill(false);
    player_.skip(sequence, block);
    slots_.reset();
    if (plan != nullptr) {
      // Every plan covers its block with one segment at least.
      const LaneSegment &last = plan->segments.at(plan->count - 1);
      sounding_ = last.source;
      if (last.source != LaneSource::Arrangement) {
        // The arrangement did not follow on: it begins again when it is
        // taken up.
        player_.reset();
      }
    }
    blocksDropped_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  for (auto &message : out) {
    buffer->add(std::move(message));
  }
  buffer->isAllNotesOff = out.isAllNotesOff;
  if (plan == nullptr) {
    player_.play(sequence, block, *buffer, sampleRate);
  } else {
    playPlan(latest, *plan, sequence, *scheduled.session, *scheduled.time,
             block, *buffer);
  }
  playLive(scheduled.live, sampleRate, *buffer);
  // What came in and what the sequencer adds, in order of time, a note-off
  // before a note-on at the same time. The sort does not allocate.
  buffer->sortByTimestamp();
  latest.outlet->handOver(out);
}

std::size_t
SequencerPlugin::planBound(const LanePlan &plan, const TrackSequence *sequence,
                           const SessionContent &session, const TimeMap &time,
                           const SequencerBlock &block) const
    [[clang::nonblocking]] {
  if (!plan.playing) {
    return player_.soundingCount() + slots_.soundingCount();
  }
  // As playPlan() goes: what the old source sounds is ended where another
  // takes over, at the block's start what sounds now, later every pitch at
  // most. A block that goes on with what played before costs what it did
  // before the session existed.
  std::size_t count = 0;
  LaneSource current = sounding_;
  bool atStart = true;
  for (const LaneSegment &segment : plan.view()) {
    const bool change = segment.begins || segment.source != current;
    if (change && current == LaneSource::Arrangement) {
      count += atStart ? player_.soundingCount() : midiPitchCount;
    } else if (change && current == LaneSource::Clip) {
      count += atStart ? slots_.soundingCount() : midiPitchCount;
    }
    if (segment.source == LaneSource::Arrangement) {
      count += player_.bound(sequence, {
                                           .start = segment.from,
                                           .length = segment.to - segment.from,
                                           .playing = true,
                                           .starting = segment.begins,
                                           .offset = segment.from - block.start,
                                       });
    } else if (segment.source == LaneSource::Clip) {
      // Notes that sound on from before end once, here or in the stretch.
      count += 2 * session.patterns.at(segment.clipIndex)
                       ->startsIn(segment.launchTick, segment.from, segment.to,
                                  time);
      count += change ? 0 : slots_.soundingCount();
    }
    current = segment.source;
    atStart = false;
  }
  return count;
}

void SequencerPlugin::endCurrent(std::int64_t frame,
                                 const SequencerBlock &block, double sampleRate,
                                 te::MidiMessageArray &out)
    [[clang::nonblocking]] {
  if (sounding_ == LaneSource::Arrangement) {
    player_.stop(out, frame - block.start, sampleRate);
  } else if (sounding_ == LaneSource::Clip) {
    slots_.endAll(frame, block.start, sampleRate, out);
  }
}

void SequencerPlugin::playPlan(const Publication &latest, const LanePlan &plan,
                               const TrackSequence *sequence,
                               const SessionContent &session,
                               const TimeMap &time, const SequencerBlock &block,
                               te::MidiMessageArray &out)
    [[clang::nonblocking]] {
  const double sampleRate = time.sampleRate();
  if (!plan.playing) {
    player_.play(sequence, block, out, sampleRate);
    slots_.endAll(block.start, block.start, sampleRate, out);
    sounding_ = LaneSource::Silence;
    return;
  }
  for (const LaneSegment &segment : plan.view()) {
    // A launched clip, and the arrangement taken up, always begin; a clip
    // that ends or stops gives way to silence.
    if (segment.begins || segment.source != sounding_) {
      endCurrent(segment.from, block, sampleRate, out);
      sounding_ = segment.source;
      slots_.begin(latest.sequence->number());
    }
    if (segment.source == LaneSource::Arrangement) {
      player_.play(sequence,
                   {
                       .start = segment.from,
                       .length = segment.to - segment.from,
                       .playing = true,
                       .starting = segment.begins,
                       .offset = segment.from - block.start,
                   },
                   out, sampleRate);
    } else if (segment.source == LaneSource::Clip) {
      slots_.play(*session.patterns.at(segment.clipIndex),
                  {
                      .from = segment.from,
                      .to = segment.to,
                      .bufferStart = block.start,
                      .launch = segment.launchTick,
                      .version = latest.sequence->number(),
                  },
                  time, out);
    }
  }
}

} // namespace lina::engine::internal
