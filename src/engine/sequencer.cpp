// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/sequencer.hpp"

#include <algorithm>
#include <utility>

namespace lina::engine::internal {

namespace te = tracktion;

SequencerPlugin::SequencerPlugin(const te::PluginCreationInfo &info)
    : Plugin(info) {}

SequencerPlugin::~SequencerPlugin() { notifyListenersOfDeletion(); }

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
  auto publication = std::make_unique<Publication>();
  publication->sequence = std::make_shared<const TrackSequence>(
      ++lastNumber_, sampleRate, std::move(clips));
  publication->session = std::move(session);
  const std::size_t room =
      roomFor(*publication->sequence, publication->session.get());
  if (newOutlet || published_.empty() ||
      published_.back()->outlet->capacity() < room) {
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
    publication->outlet = published_.back()->outlet;
    if (inGraph_) {
      publication->outlet->supply();
    }
  }
  const Publication *raw = publication.get();
  published_.push_back(std::move(publication));
  current_.store(raw);
  retire();
}

std::shared_ptr<const TrackSequence> SequencerPlugin::published() const {
  return published_.empty() ? nullptr : published_.back()->sequence;
}

std::shared_ptr<const SessionContent>
SequencerPlugin::publishedSession() const {
  return published_.empty() ? nullptr : published_.back()->session;
}

void SequencerPlugin::requestStart() { startPending_.store(true); }

std::uint64_t SequencerPlugin::blocksDropped() const {
  return blocksDropped_.load(std::memory_order_relaxed);
}

MidiOutlet *SequencerPlugin::outlet() const {
  return published_.empty() ? nullptr : published_.back()->outlet.get();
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
  const std::size_t fixed = ((slots ? 4 : 2) * midiPitchCount) + incomingRoom;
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

void SequencerPlugin::retire() {
  // Stored before this is loaded, in one total order with the audio thread's
  // store of the mark and its second load (take()).
  const Publication *used = inUse_.load();
  const Publication *newest =
      published_.empty() ? nullptr : published_.back().get();
  std::erase_if(published_,
                [newest, used](const std::unique_ptr<const Publication> &p) {
                  return p.get() != newest && p.get() != used;
                });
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
    if (!published_.empty()) {
      const auto newest = published_.back()->sequence;
      publish(newest->clips(), newest->sampleRate(), published_.back()->session,
              true);
    }
    return;
  }
  // No graph holds the plugin: the audio thread does not run it.
  inGraph_ = true;
  player_.reset();
  slots_.reset();
  sounding_ = LaneSource::Silence;
  retire();
  if (auto *current = outlet()) {
    current->prepare(std::max(current->capacity(),
                              roomFor(*published_.back()->sequence,
                                      published_.back()->session.get())));
  }
}

void SequencerPlugin::initialiseWithoutStopping(
    [[maybe_unused]] const te::PluginInitialisationInfo &info) {
  ++graphsPrepared_;
  retire();
  if (auto *current = outlet()) {
    current->supply();
  }
}

void SequencerPlugin::deinitialise() {
  // The last graph that held the plugin is gone, and with it the engine's
  // buffers that were the sequencer's.
  inGraph_ = false;
  player_.reset();
  slots_.reset();
  sounding_ = LaneSource::Silence;
  retire();
  if (auto *current = outlet()) {
    current->release();
  }
}

const SequencerPlugin::Publication *SequencerPlugin::take()
    [[clang::nonblocking]] {
  // Marked, then checked to be still current: once both agree, the main
  // thread sees the mark before it frees anything (retire()).
  const Publication *latest = current_.load();
  for (;;) {
    inUse_.store(latest);
    const Publication *again = current_.load();
    if (again == latest) {
      return latest;
    }
    latest = again;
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
  }
  if (const Publication *latest = take()) {
    play(*latest, context, *out);
  }
  // Nothing was ever published, or the block is done with what was.
  inUse_.store(nullptr, std::memory_order_release);
}

void SequencerPlugin::play(const Publication &latest,
                           const te::PluginRenderContext &context,
                           te::MidiMessageArray &out) [[clang::nonblocking]] {
  const double sampleRate = sampleRate_.load(std::memory_order_relaxed);
  const TrackSequence *sequence = latest.sequence->sampleRate() == sampleRate
                                      ? latest.sequence.get()
                                      : nullptr;
  const bool playing = context.isPlaying;
  const SequencerBlock block{
      .start = te::toSamples(context.editTime.getStart(), sampleRate),
      .length = context.bufferNumSamples,
      .playing = playing,
      .starting = playing && startPending_.exchange(false),
  };
  // What slot clips hold is in ticks: they are placed at the rate the plugin
  // runs at, also while the newest content was made for another.
  const SessionContent *session =
      sampleRate > 0.0 ? latest.session.get() : nullptr;
  if (session == nullptr) {
    send(latest, sequence, block, Scheduled(), out);
    return;
  }
  const TimeMap time = session->time.atRate(sampleRate);
  const LanePlan &plan = lane_.advance(
      {
          .start = block.start,
          .length = block.length,
          .playing = block.playing,
          .starting = block.starting,
      },
      time, session->timings);
  send(latest, sequence, block,
       {.plan = &plan, .session = session, .time = &time}, out);
}

void SequencerPlugin::send(const Publication &latest,
                           const TrackSequence *sequence,
                           const SequencerBlock &block,
                           const Scheduled &scheduled,
                           te::MidiMessageArray &out) [[clang::nonblocking]] {
  const double sampleRate = sampleRate_.load(std::memory_order_relaxed);
  const LanePlan *plan = scheduled.plan;
  const std::size_t ours = plan == nullptr
                               ? player_.bound(sequence, block)
                               : planBound(*plan, sequence, *scheduled.session,
                                           *scheduled.time, block);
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
    if (player_.soundingCount() + slots_.soundingCount() > 0) {
      out.isAllNotesOff = true;
    }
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
