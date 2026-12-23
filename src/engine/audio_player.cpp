// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/audio_player.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace lina::engine::internal {

namespace te = tracktion;

namespace {

/// An element of a span whose index lies inside it by construction.
template <class T>
T &item(std::span<T> items, std::size_t index) noexcept [[clang::nonblocking]] {
  return items.subspan(index, 1).front();
}

/// The first frame at or after `origin` whose stream position, read at
/// `rate` from `position` at `origin`, reaches `length`.
std::int64_t streamEndFrame(std::int64_t origin, double position,
                            std::int64_t length, double rate) noexcept
    [[clang::nonblocking]] {
  if (length == endless) {
    return endless;
  }
  const double left = std::max(static_cast<double>(length) - position, 0.0);
  return origin + static_cast<std::int64_t>(std::ceil(left / rate));
}

std::int64_t shifted(std::int64_t frame, std::int64_t delta) noexcept
    [[clang::nonblocking]] {
  return frame == endless ? endless : frame + delta;
}

} // namespace

// --- StretcherPool ---

StretcherPool::StretcherPool(double sampleRate, std::size_t count)
    : sampleRate_(sampleRate) {
  for (std::size_t index = 0; index < count; ++index) {
    auto slot = std::make_unique<Slot>();
    slot->stretcher = std::make_unique<Stretcher>(sampleRate, maxStretchTempo);
    slot->ring.assign(static_cast<std::size_t>(ringFrames * 2), 0.0F);
    slots_.push_back(std::move(slot));
  }
}

std::size_t StretcherPool::refreshUsed() {
  std::size_t refreshed = 0;
  for (const auto &slot : slots_) {
    if (slot->used.load()) {
      slot->stretcher =
          std::make_unique<Stretcher>(sampleRate_, maxStretchTempo);
      slot->used.store(false);
      slot->taken.store(false);
      ++refreshed;
    }
  }
  return refreshed;
}

int StretcherPool::acquire() noexcept [[clang::nonblocking]] {
  for (std::size_t index = 0; index < slots_.size(); ++index) {
    Slot &slot = *slots_.at(index);
    if (!slot.taken.load(std::memory_order_relaxed)) {
      slot.taken.store(true, std::memory_order_relaxed);
      slot.used.store(true, std::memory_order_relaxed);
      return static_cast<int>(index);
    }
  }
  return -1;
}

void StretcherPool::release(int slot) noexcept [[clang::nonblocking]] {
  slots_.at(static_cast<std::size_t>(slot))
      ->taken.store(false, std::memory_order_relaxed);
}

Stretcher &StretcherPool::stretcher(int slot) noexcept [[clang::nonblocking]] {
  return *slots_.at(static_cast<std::size_t>(slot))->stretcher;
}

std::span<float> StretcherPool::ring(int slot) noexcept [[clang::nonblocking]] {
  return slots_.at(static_cast<std::size_t>(slot))->ring;
}

// --- TrackPlan ---

TrackPlan::TrackPlan(std::uint64_t number, double sampleRate,
                     std::vector<ClipPlan> arrangement,
                     std::vector<ClipPlan> slots,
                     std::vector<std::shared_ptr<const MediaFile>> files,
                     std::vector<std::shared_ptr<const MediaFile>> kept,
                     std::shared_ptr<StretcherPool> stretchers)
    : number_(number), sampleRate_(sampleRate),
      arrangement_(std::move(arrangement)), slots_(std::move(slots)),
      files_(std::move(files)), kept_(std::move(kept)),
      stretchers_(std::move(stretchers)) {
  byClip_.resize(arrangement_.size());
  for (std::uint32_t index = 0; index < byClip_.size(); ++index) {
    byClip_.at(index) = index;
  }
  std::ranges::sort(byClip_, {}, [this](std::uint32_t index) {
    return arrangement_.at(index).clip.value;
  });
}

const MediaFile *TrackPlan::file(const ClipPlan &clip) const noexcept
    [[clang::nonblocking]] {
  return files_.at(clip.file).get();
}

const ClipPlan *TrackPlan::arrangementClip(model::ClipId clip) const noexcept
    [[clang::nonblocking]] {
  const auto found = std::ranges::lower_bound(
      byClip_, clip.value, {}, [this](std::uint32_t index) {
        return arrangement_.at(index).clip.value;
      });
  if (found == byClip_.end() || arrangement_.at(*found).clip != clip) {
    return nullptr;
  }
  return &arrangement_.at(*found);
}

const ClipPlan *TrackPlan::slotClip(model::ClipId clip) const noexcept
    [[clang::nonblocking]] {
  const auto found = std::ranges::lower_bound(
      slots_, clip.value, {},
      [](const ClipPlan &plan) { return plan.clip.value; });
  if (found == slots_.end() || found->clip != clip) {
    return nullptr;
  }
  return &*found;
}

bool TrackPlan::holds(const MediaFile *file) const noexcept
    [[clang::nonblocking]] {
  const auto same = [file](const std::shared_ptr<const MediaFile> &held) {
    return held.get() == file;
  };
  return std::ranges::any_of(files_, same) || std::ranges::any_of(kept_, same);
}

// --- AudioPlayerPlugin: main thread ---

AudioPlayerPlugin::AudioPlayerPlugin(const te::PluginCreationInfo &info)
    : Plugin(info), scratchLeft_(static_cast<std::size_t>(scratchFrames)),
      scratchRight_(static_cast<std::size_t>(scratchFrames)),
      tailLeft_(static_cast<std::size_t>(scratchFrames)),
      tailRight_(static_cast<std::size_t>(scratchFrames)),
      outLeft_(static_cast<std::size_t>(pieceFrames)),
      outRight_(static_cast<std::size_t>(pieceFrames)),
      feedLeft_(static_cast<std::size_t>(Stretcher::chunk)),
      feedRight_(static_cast<std::size_t>(Stretcher::chunk)),
      feed_(static_cast<std::size_t>(Stretcher::chunk * Stretcher::channels)),
      taken_(static_cast<std::size_t>(Stretcher::chunk * Stretcher::channels)) {
}

AudioPlayerPlugin::~AudioPlayerPlugin() { notifyListenersOfDeletion(); }

juce::ValueTree AudioPlayerPlugin::create() {
  return te::createValueTree(te::IDs::PLUGIN, te::IDs::type, xmlTypeName);
}

void AudioPlayerPlugin::publish(std::shared_ptr<const TrackPlan> plan) {
  const TrackPlan *raw = plan.get();
  published_.push_back(std::move(plan));
  current_.store(raw);
  retire();
}

std::shared_ptr<const TrackPlan> AudioPlayerPlugin::published() const {
  return published_.empty() ? nullptr : published_.back();
}

void AudioPlayerPlugin::retire() {
  // Stored before this is loaded, in one total order with the audio thread's
  // store of the mark and its second load (take()).
  const TrackPlan *used = inUse_.load();
  const TrackPlan *newest =
      published_.empty() ? nullptr : published_.back().get();
  std::erase_if(published_,
                [newest, used](const std::shared_ptr<const TrackPlan> &plan) {
                  return plan.get() != newest && plan.get() != used;
                });
}

void AudioPlayerPlugin::requestStart() {
  // No playback graph runs: what the audio thread keeps can be reset here.
  resetVoices();
  cuesWaiting_ = 0;
  program_ = Program::Arrangement;
  waiting_ = {};
  waitingReported_.store(0);
  running_ = false;
  activeVoices_.store(0);
  for (const auto &plan : published_) {
    if (plan->stretchers() != nullptr) {
      plan->stretchers()->refreshUsed();
    }
  }
}

void AudioPlayerPlugin::initialise(const te::PluginInitialisationInfo &info) {
  ++graphsPrepared_;
  sampleRate_.store(info.sampleRate);
  if (!inGraph_) {
    inGraph_ = true;
    resetVoices();
    running_ = false;
  }
  retire();
}

void AudioPlayerPlugin::initialiseWithoutStopping(
    [[maybe_unused]] const te::PluginInitialisationInfo &info) {
  ++graphsPrepared_;
  retire();
}

void AudioPlayerPlugin::deinitialise() {
  inGraph_ = false;
  resetVoices();
  running_ = false;
  retire();
}

std::size_t AudioPlayerPlugin::activeVoices() const noexcept {
  return activeVoices_.load(std::memory_order_relaxed);
}

// --- Audio thread ---

const TrackPlan *AudioPlayerPlugin::take() noexcept [[clang::nonblocking]] {
  const TrackPlan *latest = current_.load();
  for (;;) {
    inUse_.store(latest);
    const TrackPlan *again = current_.load();
    if (again == latest) {
      return latest;
    }
    latest = again;
  }
}

bool AudioPlayerPlugin::cue(const PlayerCue &cue) noexcept
    [[clang::nonblocking]] {
  if (cuesWaiting_ == cueCount) {
    return false;
  }
  // Kept in order of frames; a cue for the same frame as one waiting comes
  // after it.
  std::size_t at = cuesWaiting_;
  while (at > 0 && cues_.at(at - 1).frame > cue.frame) {
    cues_.at(at) = cues_.at(at - 1);
    --at;
  }
  cues_.at(at) = cue;
  ++cuesWaiting_;
  return true;
}

void AudioPlayerPlugin::clearCues() noexcept [[clang::nonblocking]] {
  cuesWaiting_ = 0;
}

bool AudioPlayerPlugin::replaceCues(std::span<const PlayerCue> cues) noexcept
    [[clang::nonblocking]] {
  if (cues.size() > cueCount) {
    return false;
  }
  clearCues();
  for (const PlayerCue &each : cues) {
    std::ignore = cue(each);
  }
  return true;
}

model::ClipId AudioPlayerPlugin::waitingSlotClip() const noexcept {
  return model::ClipId{waitingReported_.load(std::memory_order_relaxed)};
}

void AudioPlayerPlugin::moveCues(std::int64_t was, std::int64_t now) noexcept
    [[clang::nonblocking]] {
  // Frames count from the project's start at one tempo: the same place is
  // at frames in the ratio of the playhead's. A playhead at the start says
  // nothing about the ratio; cues then stay.
  if (was <= 0 || now <= 0) {
    return;
  }
  for (PlayerCue &waiting : std::span(cues_).first(cuesWaiting_)) {
    waiting.frame = static_cast<std::int64_t>(
        roundedQuotient(Wide{waiting.frame} * now, Wide{was}));
  }
  waitingFrom_ = static_cast<std::int64_t>(
      roundedQuotient(Wide{waitingFrom_} * now, Wide{was}));
}

void AudioPlayerPlugin::startWaiting(const TrackPlan &plan,
                                     std::int64_t at) noexcept
    [[clang::nonblocking]] {
  // Waiting is for a slot cue: any other cue ends it.
  if (!waiting_.assigned()) {
    return;
  }
  const ClipPlan *clip = plan.slotClip(waiting_);
  if (clip == nullptr) {
    return;
  }
  waiting_ = {};
  const std::int64_t end =
      clip->endFrame == endless ? endless : waitingFrom_ + clip->endFrame;
  if (end > at) {
    std::ignore = startVoice(
        plan, *clip, waitingFrom_, at,
        static_cast<double>(at - waitingFrom_) * clip->playback.rate, end);
  }
}

std::int64_t AudioPlayerPlugin::Voice::silentFrom() const noexcept {
  return releaseFrame == endless
             ? endFrame
             : std::min(endFrame, releaseFrame + fadeFrames);
}

void AudioPlayerPlugin::finish(Voice &voice) noexcept [[clang::nonblocking]] {
  if (voice.slot >= 0) {
    voice.pool->release(voice.slot);
  }
  voice = Voice{};
}

void AudioPlayerPlugin::resetVoices() noexcept [[clang::nonblocking]] {
  for (Voice &voice : voices_) {
    if (voice.active) {
      finish(voice);
    }
  }
}

void AudioPlayerPlugin::shiftVoices(std::int64_t delta) noexcept
    [[clang::nonblocking]] {
  for (Voice &voice : voices_) {
    if (!voice.active) {
      continue;
    }
    voice.startFrame += delta;
    voice.origin += delta;
    voice.endFrame = shifted(voice.endFrame, delta);
    voice.clipEnd = shifted(voice.clipEnd, delta);
    voice.releaseFrame = shifted(voice.releaseFrame, delta);
    voice.anchor += delta;
    voice.gainChanged += delta;
  }
}

void AudioPlayerPlugin::setEnd(Voice &voice) noexcept [[clang::nonblocking]] {
  voice.endFrame =
      std::min(voice.clipEnd,
               streamEndFrame(voice.anchor, voice.position,
                              voice.stream.length(), voice.playback.rate));
}

void AudioPlayerPlugin::release(Voice &voice, std::int64_t at) noexcept
    [[clang::nonblocking]] {
  if (voice.releaseFrame == endless) {
    voice.releaseFrame = std::max(at, voice.startFrame);
  }
}

void AudioPlayerPlugin::rebind(const TrackPlan &plan, std::int64_t now) noexcept
    [[clang::nonblocking]] {
  for (Voice &voice : voices_) {
    if (!voice.active) {
      continue;
    }
    // A voice must not outlive the file it reads or the stretcher it uses.
    if (!plan.holds(voice.file) ||
        (voice.slot >= 0 && voice.pool != plan.stretchers().get())) {
      finish(voice);
      continue;
    }
    const ClipPlan *clip = voice.inSlot ? plan.slotClip(voice.clip)
                                        : plan.arrangementClip(voice.clip);
    const bool same = clip != nullptr && clip->revision == voice.revision &&
                      plan.file(*clip) == voice.file &&
                      clip->playback.rendering == voice.playback.rendering &&
                      voice.releaseFrame == endless;
    if (!same) {
      // A slot clip has no place to start again from by itself.
      if (voice.inSlot && clip != nullptr && voice.releaseFrame == endless) {
        carryOver(plan, *clip, voice, now);
      }
      release(voice, now);
      continue;
    }
    // Plays on from where it is, at the clip's speed now. Positions are
    // counted from the same frame for as long as the speed stays, so that
    // they do not depend on when plans came.
    // (The pitch ratio changes only with the device's rate, which starts
    // every voice anew.)
    if (clip->playback.rate != voice.playback.rate) {
      const auto frames = static_cast<double>(now - voice.anchor);
      voice.position += frames * voice.playback.rate;
      voice.outputPosition += frames * voice.playback.pitchRatio;
      voice.anchor = now;
    }
    if (!voice.inSlot) {
      voice.clipEnd = clip->endFrame;
    } else if (voice.clipEnd != endless) {
      // What is left of a slot clip's length, at the new speed.
      voice.clipEnd = now + static_cast<std::int64_t>(std::llround(
                                static_cast<double>(voice.clipEnd - now) *
                                voice.playback.rate / clip->playback.rate));
    }
    // A change of gain only: in place, ramped from the level now.
    if (clip->playback.gain != voice.playback.gain) {
      voice.gainFrom = gainAt(voice, now);
      voice.gainChanged = now;
    }
    voice.playback = clip->playback;
    if (voice.slot >= 0) {
      voice.pool->stretcher(voice.slot).setTempo(voice.playback.stretchTempo);
    }
    setEnd(voice);
  }
}

void AudioPlayerPlugin::carryOver(const TrackPlan &plan, const ClipPlan &clip,
                                  Voice &old, std::int64_t now) noexcept
    [[clang::nonblocking]] {
  // The same content at another speed goes on from where it is; content
  // that has changed plays from where the cue put it.
  const bool sameContent = clip.revision == old.revision;
  const double position =
      sameContent ? old.position + (static_cast<double>(now - old.anchor) *
                                    old.playback.rate)
                  : static_cast<double>(now - old.origin) * clip.playback.rate;
  std::int64_t clipEnd = endless;
  if (clip.endFrame != endless) {
    // The same content keeps its end; it has one, as the clip has.
    clipEnd = sameContent ? now + static_cast<std::int64_t>(std::llround(
                                      static_cast<double>(old.clipEnd - now) *
                                      old.playback.rate / clip.playback.rate))
                          : old.origin + clip.endFrame;
  }
  startVoice(plan, clip, old.origin, now, position, clipEnd);
}

bool AudioPlayerPlugin::startVoice(const TrackPlan &plan, const ClipPlan &clip,
                                   std::int64_t origin, std::int64_t at,
                                   double position,
                                   std::int64_t clipEnd) noexcept
    [[clang::nonblocking]] {
  if (position >= static_cast<double>(clip.stream.length())) {
    return false;
  }
  auto *const free =
      std::ranges::find_if(voices_, [](const Voice &v) { return !v.active; });
  if (free == voices_.end()) {
    return false;
  }
  Voice voice;
  if (clip.playback.rendering == Rendering::Stretched) {
    if (plan.stretchers() == nullptr) {
      return false;
    }
    voice.slot = plan.stretchers()->acquire();
    if (voice.slot < 0) {
      return false;
    }
    voice.pool = plan.stretchers().get();
    // Fed from before the first frame wanted, and as much dropped from
    // what comes out (stretcher.hpp, "Alignment").
    voice.drop = plan.stretchers()
                     ->stretcher(voice.slot)
                     .restart(clip.playback.stretchTempo);
    voice.fed = static_cast<std::int64_t>(std::floor(position)) - voice.drop;
  }
  voice.active = true;
  voice.inSlot = clip.inSlot;
  voice.clip = clip.clip;
  voice.revision = clip.revision;
  voice.stream = clip.stream;
  voice.playback = clip.playback;
  voice.fadeFrames = clip.fadeFrames;
  voice.gainFrom = clip.playback.gain;
  voice.gainChanged = at;
  voice.file = plan.file(clip);
  voice.startFrame = at;
  voice.clipEnd = clipEnd;
  voice.origin = origin;
  voice.position = position;
  voice.anchor = at;
  setEnd(voice);
  *free = voice;
  return true;
}

void AudioPlayerPlugin::startArrangementVoices(const TrackPlan &plan,
                                               std::int64_t from,
                                               std::int64_t to) noexcept
    [[clang::nonblocking]] {
  const auto &clips = plan.arrangement();
  // Clips on a track do not overlap, so their ends are in order too.
  auto clip = std::ranges::upper_bound(clips, from, {}, &ClipPlan::endFrame);
  for (; clip != clips.end() && clip->startFrame < to; ++clip) {
    const bool sounding = std::ranges::any_of(voices_, [&](const Voice &v) {
      return v.active && !v.inSlot && v.clip == clip->clip &&
             v.revision == clip->revision && v.releaseFrame == endless;
    });
    if (!sounding) {
      const std::int64_t at = std::max(clip->startFrame, from);
      startVoice(plan, *clip, clip->startFrame, at,
                 static_cast<double>(at - clip->startFrame) *
                     clip->playback.rate,
                 clip->endFrame);
    }
  }
}

void AudioPlayerPlugin::applyCue(const TrackPlan &plan,
                                 const PlayerCue &cue) noexcept
    [[clang::nonblocking]] {
  // Back to the arrangement lets the slot's clip go; anything else lets
  // everything go. (Letting go of a voice that is not sounding does nothing:
  // a voice started later is made anew.)
  const bool toArrangement = cue.kind == PlayerCue::Kind::Arrangement;
  waiting_ = {};
  for (Voice &voice : voices_) {
    if (voice.inSlot || !toArrangement) {
      release(voice, cue.frame);
    }
  }
  if (toArrangement) {
    program_ = Program::Arrangement;
    return;
  }
  if (cue.kind == PlayerCue::Kind::Silence) {
    program_ = Program::Silence;
    return;
  }
  program_ = Program::Slot;
  if (const ClipPlan *clip = plan.slotClip(cue.clip)) {
    const std::int64_t end =
        clip->endFrame == endless ? endless : cue.frame + clip->endFrame;
    startVoice(plan, *clip, cue.frame, cue.frame, 0.0, end);
  } else {
    waiting_ = cue.clip;
    waitingFrom_ = cue.frame;
  }
}

void AudioPlayerPlugin::applyToBuffer(const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  const TrackPlan *latest = take();
  const double sampleRate = sampleRate_.load(std::memory_order_relaxed);
  auto *buffer = context.destBuffer;
  if (!context.isPlaying) {
    resetVoices();
    running_ = false;
    activeVoices_.store(0, std::memory_order_relaxed);
    inUse_.store(nullptr, std::memory_order_release);
    return;
  }
  const std::int64_t start =
      te::toSamples(context.editTime.getStart(), sampleRate);
  // Every playing block counts, whether the player can play in it or not
  // (no plan yet, a plan for another rate): the playhead going on through
  // blocks is time passing, and only a jump between one block and the next
  // is a change of tempo (the header, "Session slots").
  if (running_ && start != expected_) {
    // The playhead moved under the voices (a change of tempo keeps the
    // musical place): they go on from where they are, and what waits keeps
    // its musical place.
    shiftVoices(start - expected_);
    moveCues(expected_, start);
  }
  if (latest == nullptr || buffer == nullptr ||
      latest->sampleRate() != sampleRate) {
    if (running_) {
      expected_ = start + context.bufferNumSamples;
    }
    inUse_.store(nullptr, std::memory_order_release);
    return;
  }
  const Block block{
      .start = start,
      .length = context.bufferNumSamples,
      .left = std::span(buffer->getWritePointer(0, context.bufferStartSample),
                        static_cast<std::size_t>(context.bufferNumSamples)),
      .right =
          buffer->getNumChannels() > 1
              ? std::span(buffer->getWritePointer(1, context.bufferStartSample),
                          static_cast<std::size_t>(context.bufferNumSamples))
              : std::span<float>{},
  };
  if (!running_) {
    running_ = true;
    expected_ = block.start;
    boundNumber_ = latest->number();
  }
  if (latest->number() != boundNumber_) {
    rebind(*latest, block.start);
    boundNumber_ = latest->number();
  }
  startWaiting(*latest, block.start);

  const std::int64_t end = block.start + block.length;
  std::int64_t from = block.start;
  for (;;) {
    takeCues(*latest, from);
    const std::int64_t to =
        cuesWaiting_ > 0 ? std::min(end, cues_.front().frame) : end;
    if (program_ == Program::Arrangement) {
      startArrangementVoices(*latest, from, to);
    }
    for (Voice &voice : voices_) {
      if (voice.active) {
        render(voice, block, from, to);
      }
    }
    if (to >= end) {
      break;
    }
    from = to;
  }
  expected_ = end;
  waitingReported_.store(waiting_.value, std::memory_order_relaxed);
  activeVoices_.store(static_cast<std::size_t>(std::ranges::count_if(
                          voices_, [](const Voice &v) { return v.active; })),
                      std::memory_order_relaxed);
  inUse_.store(nullptr, std::memory_order_release);
}

void AudioPlayerPlugin::takeCues(const TrackPlan &plan,
                                 std::int64_t from) noexcept
    [[clang::nonblocking]] {
  // Every cue due by now takes effect on this frame, so only the last one
  // counts: a launch an earlier cue would have started and a later one
  // stopped again on the same frame would only click.
  std::size_t due = 0;
  while (due < cuesWaiting_ && cues_.at(due).frame <= from) {
    ++due;
  }
  if (due == 0) {
    return;
  }
  PlayerCue last = cues_.at(due - 1);
  last.frame = from;
  for (std::size_t index = due; index < cuesWaiting_; ++index) {
    cues_.at(index - due) = cues_.at(index);
  }
  cuesWaiting_ -= due;
  applyCue(plan, last);
}

float AudioPlayerPlugin::gainAt(const Voice &voice, std::int64_t frame) noexcept
    [[clang::nonblocking]] {
  // Never before the change: it is made at the start of a block, and moves
  // with the voice when the playhead jumps.
  const std::int64_t since = frame - voice.gainChanged;
  if (since >= voice.fadeFrames) {
    return voice.playback.gain;
  }
  const float step =
      (static_cast<float>(since) + 0.5F) / static_cast<float>(voice.fadeFrames);
  return voice.gainFrom + ((voice.playback.gain - voice.gainFrom) * step);
}

float AudioPlayerPlugin::envelope(const Voice &voice,
                                  std::int64_t frame) noexcept
    [[clang::nonblocking]] {
  const std::int64_t fade = voice.fadeFrames;
  const std::int64_t sinceStart = frame - voice.startFrame;
  const std::int64_t beforeEnd = voice.endFrame - frame;
  // A voice is let go at the start of what it renders next, never before.
  const bool released = voice.releaseFrame != endless;
  if (sinceStart >= fade && beforeEnd > fade && !released) {
    return 1.0F;
  }
  const auto part = [fade](double frames) {
    return std::clamp(frames / static_cast<double>(fade), 0.0, 1.0);
  };
  double gain = part(static_cast<double>(sinceStart) + 0.5) *
                part(static_cast<double>(beforeEnd) - 0.5);
  if (released) {
    gain *= part(static_cast<double>(voice.releaseFrame + fade - frame) - 0.5);
  }
  return static_cast<float>(gain);
}

void AudioPlayerPlugin::mix(const Voice &voice, const Block &block,
                            std::int64_t from, std::span<const float> left,
                            std::span<const float> right) noexcept
    [[clang::nonblocking]] {
  for (std::size_t index = 0; index < left.size(); ++index) {
    const std::int64_t frame = from + static_cast<std::int64_t>(index);
    const float level = gainAt(voice, frame) * envelope(voice, frame);
    const auto at = static_cast<std::size_t>(frame - block.start);
    if (!block.right.empty()) {
      item(block.left, at) += item(left, index) * level;
      item(block.right, at) += item(right, index) * level;
    } else {
      item(block.left, at) +=
          (item(left, index) + item(right, index)) * 0.5F * level;
    }
  }
}

void AudioPlayerPlugin::readStream(const Voice &voice, std::int64_t index,
                                   std::span<float> left,
                                   std::span<float> right) noexcept
    [[clang::nonblocking]] {
  const auto count = static_cast<std::int64_t>(left.size());
  const std::int64_t length = voice.stream.length();
  std::int64_t done = 0;
  while (done < count) {
    const std::int64_t at = index + done;
    const std::int64_t left_ = count - done;
    const auto offset = static_cast<std::size_t>(done);
    if (at < 0 || at >= length) {
      // Before the stream starts, or after it ends: silence.
      const std::int64_t quiet = at < 0 ? std::min(left_, -at) : left_;
      std::fill_n(left.begin() + static_cast<std::ptrdiff_t>(offset), quiet,
                  0.0F);
      std::fill_n(right.begin() + static_cast<std::ptrdiff_t>(offset), quiet,
                  0.0F);
      done += quiet;
      continue;
    }
    const StreamTap tap = locate(voice.stream, at);
    const std::int64_t run =
        std::min({tap.run, left_, length == endless ? left_ : length - at});
    const auto size = static_cast<std::size_t>(run);
    voice.file->read(tap.frame, left.subspan(offset, size),
                     right.subspan(offset, size));
    if (tap.intoJoin >= 0) {
      if (tap.tail >= 0) {
        voice.file->read(tap.tail, std::span(tailLeft_).first(size),
                         std::span(tailRight_).first(size));
      } else {
        std::fill_n(tailLeft_.begin(), size, 0.0F);
        std::fill_n(tailRight_.begin(), size, 0.0F);
      }
      for (std::size_t k = 0; k < size; ++k) {
        const JoinGains gains =
            joinGains(tap.intoJoin + static_cast<std::int64_t>(k),
                      voice.stream.crossfade);
        item(left, offset + k) =
            (item(left, offset + k) * gains.in) + (tailLeft_.at(k) * gains.out);
        item(right, offset + k) = (item(right, offset + k) * gains.in) +
                                  (tailRight_.at(k) * gains.out);
      }
    }
    done += run;
  }
}

void AudioPlayerPlugin::render(Voice &voice, const Block &block,
                               std::int64_t from, std::int64_t to) noexcept
    [[clang::nonblocking]] {
  const std::int64_t first = std::max(from, voice.startFrame);
  const std::int64_t last = std::min(to, voice.silentFrom());
  // Each renders nothing for an empty range.
  if (voice.playback.rendering == Rendering::Direct) {
    renderDirect(voice, block, first, last);
  } else if (voice.playback.rendering == Rendering::Resampled) {
    renderResampled(voice, block, first, last);
  } else {
    renderStretched(voice, block, first, last);
  }
  if (voice.silentFrom() <= to) {
    finish(voice);
  }
}

void AudioPlayerPlugin::renderDirect(Voice &voice, const Block &block,
                                     std::int64_t from,
                                     std::int64_t to) noexcept
    [[clang::nonblocking]] {
  // The rate is one: positions are whole frames.
  const auto start =
      static_cast<std::int64_t>(voice.position) + (from - voice.anchor);
  for (std::int64_t done = 0; done < to - from;) {
    const auto count =
        static_cast<std::size_t>(std::min(scratchFrames, to - from - done));
    const auto left = std::span(scratchLeft_).first(count);
    const auto right = std::span(scratchRight_).first(count);
    readStream(voice, start + done, left, right);
    mix(voice, block, from + done, left, right);
    done += static_cast<std::int64_t>(count);
  }
}

void AudioPlayerPlugin::renderResampled(Voice &voice, const Block &block,
                                        std::int64_t from,
                                        std::int64_t to) noexcept
    [[clang::nonblocking]] {
  const double rate = voice.playback.rate;
  const int reach = SincKernel::reach(rate);
  const auto positionAt = [&voice, rate](std::int64_t frame) {
    return voice.position + (static_cast<double>(frame - voice.anchor) * rate);
  };
  for (std::int64_t piece = from; piece < to; piece += pieceFrames) {
    const std::int64_t pieceEnd = std::min(to, piece + pieceFrames);
    const auto low =
        static_cast<std::int64_t>(std::floor(positionAt(piece))) - reach + 1;
    const auto high =
        static_cast<std::int64_t>(std::floor(positionAt(pieceEnd - 1))) + reach;
    const auto span = static_cast<std::size_t>(high - low + 1);
    const auto inLeft = std::span(scratchLeft_).first(span);
    const auto inRight = std::span(scratchRight_).first(span);
    readStream(voice, low, inLeft, inRight);
    const auto count = static_cast<std::size_t>(pieceEnd - piece);
    for (std::size_t index = 0; index < count; ++index) {
      const double position =
          positionAt(piece + static_cast<std::int64_t>(index));
      outLeft_.at(index) = kernel_.at(inLeft, low, position, rate);
      outRight_.at(index) = kernel_.at(inRight, low, position, rate);
    }
    mix(voice, block, piece, std::span(outLeft_).first(count),
        std::span(outRight_).first(count));
  }
}

void AudioPlayerPlugin::produce(Voice &voice, std::int64_t upTo) noexcept
    [[clang::nonblocking]] {
  StretcherPool *pool = voice.pool;
  Stretcher &stretcher = pool->stretcher(voice.slot);
  const std::span<float> ring = pool->ring(voice.slot);
  constexpr auto chunk = static_cast<std::size_t>(Stretcher::chunk);
  while (voice.produced < upTo) {
    if (stretcher.ready() == 0) {
      // Fed from the stream, past its end with silence, so that the
      // stretcher lets go of what it holds.
      readStream(voice, voice.fed, feedLeft_, feedRight_);
      for (std::size_t frame = 0; frame < chunk; ++frame) {
        feed_.at(2 * frame) = feedLeft_.at(frame);
        feed_.at((2 * frame) + 1) = feedRight_.at(frame);
      }
      stretcher.put(feed_);
      voice.fed += Stretcher::chunk;
      continue;
    }
    if (voice.drop > 0) {
      voice.drop -=
          stretcher.take(std::span(taken_).first(static_cast<std::size_t>(
              std::min<std::int64_t>(
                  {voice.drop, stretcher.ready(), Stretcher::chunk}) *
              2)));
      continue;
    }
    const auto want = std::min<std::int64_t>(
        {upTo - voice.produced, stretcher.ready(), Stretcher::chunk});
    const std::int64_t got = stretcher.take(
        std::span(taken_).first(static_cast<std::size_t>(want * 2)));
    for (std::int64_t frame = 0; frame < got; ++frame) {
      const auto at = static_cast<std::size_t>(
          ((voice.produced + frame) % StretcherPool::ringFrames) * 2);
      item(ring, at) = taken_.at(static_cast<std::size_t>(2 * frame));
      item(ring, at + 1) = taken_.at(static_cast<std::size_t>((2 * frame) + 1));
    }
    voice.produced += got;
  }
}

void AudioPlayerPlugin::renderStretched(Voice &voice, const Block &block,
                                        std::int64_t from,
                                        std::int64_t to) noexcept
    [[clang::nonblocking]] {
  const double ratio = voice.playback.pitchRatio;
  const int reach = ratio == 1.0 ? 0 : SincKernel::reach(ratio);
  const auto outputAt = [&voice, ratio](std::int64_t frame) {
    return voice.outputPosition +
           (static_cast<double>(frame - voice.anchor) * ratio);
  };
  const std::span<float> ring = voice.pool->ring(voice.slot);
  const auto ringFrame = [&ring](std::int64_t index, std::size_t side) {
    return index < 0 ? 0.0F
                     : item(ring, static_cast<std::size_t>(
                                      (index % StretcherPool::ringFrames) * 2) +
                                      side);
  };
  for (std::int64_t piece = from; piece < to; piece += pieceFrames) {
    const std::int64_t pieceEnd = std::min(to, piece + pieceFrames);
    const auto count = static_cast<std::size_t>(pieceEnd - piece);
    const auto low = static_cast<std::int64_t>(std::floor(outputAt(piece))) -
                     reach + (reach > 0 ? 1 : 0);
    const auto high =
        static_cast<std::int64_t>(std::floor(outputAt(pieceEnd - 1))) + reach;
    produce(voice, high + 1);
    if (reach == 0) {
      for (std::size_t index = 0; index < count; ++index) {
        const std::int64_t at = low + static_cast<std::int64_t>(index);
        outLeft_.at(index) = ringFrame(at, 0);
        outRight_.at(index) = ringFrame(at, 1);
      }
    } else {
      const auto span = static_cast<std::size_t>(high - low + 1);
      for (std::size_t index = 0; index < span; ++index) {
        const std::int64_t at = low + static_cast<std::int64_t>(index);
        scratchLeft_.at(index) = ringFrame(at, 0);
        scratchRight_.at(index) = ringFrame(at, 1);
      }
      const auto inLeft = std::span(scratchLeft_).first(span);
      const auto inRight = std::span(scratchRight_).first(span);
      for (std::size_t index = 0; index < count; ++index) {
        const double position =
            outputAt(piece + static_cast<std::int64_t>(index));
        outLeft_.at(index) = kernel_.at(inLeft, low, position, ratio);
        outRight_.at(index) = kernel_.at(inRight, low, position, ratio);
      }
    }
    mix(voice, block, piece, std::span(outLeft_).first(count),
        std::span(outRight_).first(count));
  }
}

} // namespace lina::engine::internal
