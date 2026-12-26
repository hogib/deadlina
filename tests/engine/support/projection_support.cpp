// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/testing/projection_support.hpp"

#include "lina/engine/internal/tracktion_access.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace lina::engine::testing {

namespace {

namespace te = tracktion;

using internal::Projection;

/// How many events of a MIDI clip are written out; the rest is covered by a
/// count and a checksum.
constexpr int listedEvents = 512;

const char *kindName(model::TrackKind kind) {
  switch (kind) {
  case model::TrackKind::Audio:
    return "audio";
  case model::TrackKind::Midi:
    return "midi";
  case model::TrackKind::Return:
    return "return";
  case model::TrackKind::Master:
    break;
  }
  return "master";
}

/// Writes the description and keeps count of what it has seen.
class Describer {
public:
  explicit Describer(Engine &engine)
      : edit_(&internal::TracktionAccess::edit(engine)),
        projection_(&internal::TracktionAccess::projection(engine)) {}

  std::string run() {
    const auto time = projection_->timeMap();
    const auto &tempo = edit_->tempoSequence;
    line("tempo {} bpm, {}/{}, {} tempos, {} signatures", tempo.getBpmAt({}),
         tempo.getTimeSig(0)->numerator.get(),
         tempo.getTimeSig(0)->denominator.get(), tempo.getNumTempos(),
         tempo.getNumTimeSigs());
    line("sample rate {}", time.sampleRate());
    line("engine master: position {} pan {} law {} fades {}/{}, click {}, "
         "loop {}",
         edit_->getMasterSliderPosParameter()->getCurrentValue(),
         edit_->getMasterPanParameter()->getCurrentValue(),
         static_cast<int>(edit_->getMasterVolumePlugin()->getPanLaw()),
         edit_->masterFadeIn.get().inSeconds(),
         edit_->masterFadeOut.get().inSeconds(), edit_->clickTrackEnabled.get(),
         edit_->getTransport().looping.get());
    line("undo history: {}",
         edit_->getUndoManager().canUndo() ? "kept" : "none");
    line("master");
    for (auto *plugin : edit_->getMasterPluginList().getPlugins()) {
      if (plugin == projection_->masterStrip().get()) {
        line("  strip {}", gains(*projection_->masterStrip()));
      } else {
        this->plugin(*plugin, nullptr);
      }
    }
    for (auto *track : te::getAudioTracks(*edit_)) {
      this->track(*track);
    }
    leftovers();
    for (const auto &[path, file] : projection_->files()) {
      line("file {}: rate {} playable {} problem {}", path, file.sampleRate,
           file.playable(),
           file.problem.has_value() ? static_cast<int>(*file.problem) : -1);
    }
    for (const auto &report : projection_->mediaProblems()) {
      line("media {} problem {} file rate {}", report.media.value,
           static_cast<int>(report.problem), report.fileSampleRate);
    }
    for (const auto clip : projection_->truncatedClips()) {
      line("clip {} holds more notes than are played", clip.value);
    }
    return std::move(text_);
  }

private:
  template <class... Args>
  void line(std::format_string<Args...> format, Args &&...args) {
    text_ += std::format(format, std::forward<Args>(args)...);
    text_ += '\n';
  }

  static std::string gains(const internal::StripGainPlugin &plugin) {
    const auto gain = plugin.gains();
    std::string text = std::format("left {} right {}", gain.left, gain.right);
    if (const auto automation = plugin.automation()) {
      text +=
          std::format(" at {} Hz, tempo {}, volume{} pan{}",
                      automation->time().sampleRate(),
                      automation->time().tempo().hundredths(),
                      curve(automation->volume()), curve(automation->pan()));
    }
    return text;
  }

  static std::string curve(const internal::AutomationCurve &curve) {
    std::string text;
    for (const auto &point : curve.points()) {
      text += std::format(" {}:{}", point.frame, point.value);
    }
    return text;
  }

  void track(te::AudioTrack &track) {
    const auto &tracks = projection_->tracks();
    const auto known = std::ranges::find_if(tracks, [&](const auto &item) {
      return item.second.track.get() == &track;
    });
    if (known == tracks.end()) {
      line("track not in the projection");
      return;
    }
    seenTracks_.insert(known->first);
    const Projection::TrackEntry &entry = known->second;
    line("track {} {}", known->first.value, kindName(entry.kind));
    line("  engine track: mute {} solo {} isolate {}", track.isMuted(false),
         track.isSolo(false), track.isSoloIsolate(false));
    for (auto *plugin : track.pluginList.getPlugins()) {
      this->plugin(*plugin, &entry);
    }
    // The projection makes no engine clips.
    for (const auto *clip : track.getClips()) {
      line("  engine clip not in the projection: {}",
           clip->getName().toStdString());
    }
    if (entry.sequencer != nullptr) {
      sequence(*entry.sequencer);
      session(*entry.sequencer);
    }
    if (entry.player != nullptr) {
      plan(*entry.player);
      cueContent(*entry.cues);
    }
  }

  /// A track's arm, monitoring and input as its scheduler's plugin holds
  /// them.
  void inputs(const internal::TrackInputSettings &settings) {
    line("  armed {}, monitoring {}, input kind {} channel {} stereo {} "
         "device {}",
         settings.armed, static_cast<int>(settings.monitoring),
         static_cast<int>(settings.kind), settings.channel, settings.stereo,
         settings.device);
  }

  /// What a device of LINA's own was handed: it keeps nothing in the
  /// engine's state.
  static std::string builtIn(const te::Plugin &plugin) {
    const auto *device = dynamic_cast<const internal::BuiltInPlugin *>(&plugin);
    if (device == nullptr) {
      return {};
    }
    const auto &description = device->type()->description();
    std::string text =
        std::format(" {} bypassed {}", description.id, !device->plays());
    for (std::size_t at = 0; at < description.parameters.size(); ++at) {
      text += std::format(" {}", device->stored().values.at(at));
    }
    return text;
  }

  void plugin(te::Plugin &plugin, const Projection::TrackEntry *entry) {
    if (entry != nullptr && &plugin == entry->strip.get()) {
      line("  strip {}", gains(*entry->strip));
      return;
    }
    if (entry != nullptr && &plugin == entry->sequencer.get()) {
      line("  sequencer");
      inputs(entry->sequencer->inputSettings());
      return;
    }
    if (entry != nullptr && &plugin == entry->player.get()) {
      line("  audio player");
      return;
    }
    if (entry != nullptr && &plugin == entry->cues.get()) {
      line("  session cues");
      inputs(entry->cues->inputSettings());
      return;
    }
    if (entry != nullptr && &plugin == entry->trackInput.get()) {
      line("  track input");
      return;
    }
    if (entry != nullptr && &plugin == entry->output.get()) {
      line("  output {}", gains(*entry->output));
      return;
    }
    if (entry != nullptr && &plugin == entry->input.get()) {
      line("  input from the sends, enabled {}", plugin.isEnabled());
      return;
    }
    if (entry != nullptr) {
      const auto send =
          std::ranges::find_if(entry->sends, [&](const Projection::Send &item) {
            return item.plugin.get() == &plugin;
          });
      if (send != entry->sends.end()) {
        line("  send to {}: position {}, reaches {}", send->target.value,
             send->plugin->gain->getCurrentValue(),
             busTarget(send->plugin->getBusNumber()));
        return;
      }
      const auto level =
          std::ranges::find_if(entry->sends, [&](const Projection::Send &item) {
            return item.level.get() == &plugin;
          });
      if (level != entry->sends.end()) {
        line("  level of the send to {}: {}", level->target.value,
             gains(*level->level));
        return;
      }
    }
    device(plugin);
  }

  void device(te::Plugin &plugin) {
    const auto &devices = projection_->devices();
    const auto device = std::ranges::find_if(devices, [&](const auto &item) {
      return item.second.plugin.get() == &plugin;
    });
    if (device == devices.end()) {
      line("  plugin not in the projection: {}",
           plugin.getPluginType().toStdString());
      return;
    }
    seenDevices_.insert(device->first);
    std::string properties;
    std::map<std::string, std::string> sorted;
    for (int index = 0; index < plugin.state.getNumProperties(); ++index) {
      const auto name = plugin.state.getPropertyName(index);
      if (name != te::IDs::id) {
        sorted.emplace(name.toString().toStdString(),
                       plugin.state.getProperty(name).toString().toStdString());
      }
    }
    for (const auto &[name, value] : sorted) {
      properties += std::format(" {}={}", name, value);
    }
    properties += builtIn(plugin);
    line("  device {} enabled {}{}{}", device->first.value, plugin.isEnabled(),
         device->second.binding == nullptr ? " placeholder" : "", properties);
    if (device->second.followed) {
      for (const auto &parameter : device->second.followed->parameters) {
        std::string points;
        for (const model::AutomationPoint &point : parameter.points) {
          points += std::format(" {}:{}", point.time.ticks, point.value);
        }
        line("    follows {}:{}", parameter.id, points);
      }
    }
  }

  /// The return track whose input listens on a bus, as text.
  [[nodiscard]] std::string busTarget(int bus) const {
    for (const auto &[id, entry] : projection_->tracks()) {
      if (entry.input != nullptr && entry.bus == bus &&
          dynamic_cast<te::AuxReturnPlugin &>(*entry.input).busNumber.get() ==
              bus) {
        return std::to_string(id.value);
      }
    }
    return "nothing";
  }

  /// The slot clips an audio track's scheduler was given last, with the time
  /// map they are placed under.
  void cueContent(const internal::SessionCuePlugin &cues) {
    const auto published = cues.published();
    if (published == nullptr) {
      line("  cues: none");
      return;
    }
    line("  cues at {} Hz, tempo {}, {} slot clips",
         published->time.sampleRate(), published->time.tempo().hundredths(),
         published->timings.size());
    for (const internal::SlotClipTiming &timing : published->timings) {
      line("  cued clip {} in slot {} intro {} cycle {}", timing.clip.value,
           timing.slot.value, timing.timing.introTicks,
           timing.timing.cycleTicks);
    }
  }

  /// What an audio track's player was given last: the clips it plays, in
  /// order, without their revisions, which depend on the way there.
  void plan(const internal::AudioPlayerPlugin &player) {
    const auto published = player.published();
    if (published == nullptr) {
      line("  plan: none");
      return;
    }
    // Whether the track has stretchers depends on the way there: they are
    // kept once made.
    line("  plan at {} Hz, {} clips, {} in slots, {} files",
         published->sampleRate(), published->arrangement().size(),
         published->slots().size(), published->files().size());
    for (const auto *clips : {&published->arrangement(), &published->slots()}) {
      for (const internal::ClipPlan &clip : *clips) {
        planned_.insert(clip.clip);
        const auto *file = published->file(clip);
        line("  clip {} audio {} frames {} to {} stream {} to {} loop {} to "
             "{} crossfade {} rendering {} rate {:.12f} tempo {:.12f} pitch "
             "{:.12f} gain {} fade {} file of {} frames at {}",
             clip.clip.value, clip.inSlot ? "slot" : "arrangement",
             clip.startFrame, clip.endFrame, clip.stream.first,
             clip.stream.regionEnd, clip.stream.loopStart, clip.stream.loopEnd,
             clip.stream.crossfade, static_cast<int>(clip.playback.rendering),
             clip.playback.rate, clip.playback.stretchTempo,
             clip.playback.pitchRatio, clip.playback.gain, clip.fadeFrames,
             file->frames(), file->sampleRate());
      }
    }
  }

  /// What a MIDI track's sequencer was given last: the clips it plays, in
  /// order, and their events. Asking for them changes nothing.
  void sequence(const internal::SequencerPlugin &sequencer) {
    const auto published = sequencer.published();
    if (published == nullptr) {
      line("  sequence: none");
      return;
    }
    line("  sequence at {} Hz, {} clips", published->sampleRate(),
         published->clips().size());
    for (const internal::SequencedClip &clip : published->clips()) {
      sequenced_.insert(clip.clip);
      const internal::ClipEvents &events = clip.playback->events();
      line("  clip {} midi frames {} to {}", clip.clip.value, events.startFrame,
           events.endFrame);
      this->events(events);
    }
  }

  /// The slot clips a MIDI track's sequencer was given last, with the time
  /// map they are placed under and what each plays from its launch.
  void session(const internal::SequencerPlugin &sequencer) {
    const auto published = sequencer.publishedSession();
    if (published == nullptr) {
      line("  session: none");
      return;
    }
    line("  session at {} Hz, tempo {}, {} slot clips",
         published->time.sampleRate(), published->time.tempo().hundredths(),
         published->timings.size());
    for (std::size_t index = 0; index < published->timings.size(); ++index) {
      const internal::SlotClipTiming &timing = published->timings.at(index);
      slotted_.insert(timing.clip);
      const auto &pattern = *published->patterns.at(index);
      line("  slot clip {} in slot {} intro {} cycle {}", timing.clip.value,
           timing.slot.value, timing.timing.introTicks,
           timing.timing.cycleTicks);
      if (!(pattern.timing() == timing.timing)) {
        line("    timing differs from its pattern's");
      }
      patternNotes("intro", pattern.introNotes());
      patternNotes("cycle", pattern.cycleNotes());
    }
  }

  void patternNotes(const char *part,
                    const std::vector<internal::PatternNote> &notes) {
    std::uint64_t checksum = 14'695'981'039'346'656'037ULL;
    const auto mix = [&](std::uint64_t value) {
      constexpr std::uint64_t prime = 1'099'511'628'211ULL;
      checksum = (checksum ^ value) * prime;
    };
    for (const internal::PatternNote &note : notes) {
      mix(static_cast<std::uint64_t>(note.on));
      mix(static_cast<std::uint64_t>(note.off));
      mix(note.pitch);
      mix(note.velocity);
    }
    line("    {} {} notes, checksum {}", part, notes.size(), checksum);
  }

  void events(const internal::ClipEvents &events) {
    std::uint64_t checksum = 14'695'981'039'346'656'037ULL;
    const auto mix = [&](std::uint64_t value) {
      constexpr std::uint64_t prime = 1'099'511'628'211ULL;
      checksum = (checksum ^ value) * prime;
    };
    int index = 0;
    for (const internal::NoteEvent &event : events.events) {
      mix(static_cast<std::uint64_t>(event.frame));
      mix(event.pitch);
      mix(event.velocity);
      if (index++ < listedEvents) {
        line("    {} {} {} {}", event.frame, event.isNoteOn() ? "on" : "off",
             event.pitch, event.velocity);
      }
    }
    line("    {} events from {} to {}, checksum {}{}", events.events.size(),
         events.startFrame, events.endFrame, checksum,
         events.truncated ? ", cut short" : "");
  }

  /// Entries of the projection whose engine objects the walk did not meet.
  void leftovers() {
    for (const auto &[id, entry] : projection_->tracks()) {
      if (!seenTracks_.contains(id)) {
        line("track {} of the projection is not in the edit", id.value);
      }
    }
    for (const auto &[id, entry] : projection_->devices()) {
      if (!seenDevices_.contains(id)) {
        line("device {} of the projection is not in the edit", id.value);
      }
    }
    for (const auto &[id, entry] : projection_->slotClips()) {
      if (!slotted_.contains(id)) {
        line("slot clip {} of the projection is missing from its track's "
             "session",
             id.value);
      }
    }
    for (const auto &[id, entry] : projection_->clips()) {
      if (entry.playback != nullptr) {
        midiLeftover(id, entry);
        continue;
      }
      // An audio clip that is not in its track's plan has nothing to play:
      // its file is not playable, or it lies behind the horizon.
      if (!planned_.contains(id)) {
        line("clip {} lies behind the horizon or plays nothing", id.value);
      }
    }
  }

  /// A MIDI clip of the projection that its track's sequencer does not
  /// play, or plays although it has nothing to play.
  void midiLeftover(model::ClipId id, const Projection::ClipEntry &entry) {
    const bool plays = !entry.playback->events().events.empty();
    if (plays != sequenced_.contains(id)) {
      line("clip {} of the projection is {} its track's sequence", id.value,
           plays ? "missing from" : "in");
    } else if (!plays) {
      line("clip {} lies behind the horizon or plays nothing", id.value);
    }
  }

  te::Edit *edit_;
  const Projection *projection_;
  std::string text_;
  std::set<model::TrackId> seenTracks_;
  std::set<model::DeviceId> seenDevices_;
  std::set<model::ClipId> planned_;
  std::set<model::ClipId> sequenced_;
  std::set<model::ClipId> slotted_;
};

} // namespace

std::string describeEdit(Engine &engine) { return Describer(engine).run(); }

void writeWav(const std::filesystem::path &file, const AudioBuffer &audio) {
  std::filesystem::create_directories(file.parent_path());
  std::filesystem::remove(file);
  auto stream =
      std::make_unique<juce::FileOutputStream>(juce::File(file.string()));
  juce::WavAudioFormat wav;
  constexpr int bitsPerSample = 32;
  const std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(
      stream.get(), audio.sampleRate,
      static_cast<unsigned int>(audio.channels.size()), bitsPerSample, {}, 0));
  if (writer == nullptr) {
    throw std::runtime_error("cannot write " + file.string());
  }
  // The writer has taken the stream over, which is JUCE's ownership idiom.
  std::ignore = stream.release();
  std::vector<const float *> pointers;
  pointers.reserve(audio.channels.size());
  for (const auto &channel : audio.channels) {
    pointers.push_back(channel.data());
  }
  if (!writer->writeFromFloatArrays(pointers.data(),
                                    static_cast<int>(pointers.size()),
                                    static_cast<int>(audio.frameCount()))) {
    throw std::runtime_error("cannot write " + file.string());
  }
}

AudioBuffer readWav(const std::filesystem::path &file) {
  juce::WavAudioFormat wav;
  auto stream =
      std::make_unique<juce::FileInputStream>(juce::File(file.string()));
  if (!stream->openedOk()) {
    throw std::runtime_error("cannot open " + file.string());
  }
  // The reader takes the stream over, also when it cannot read it.
  const std::unique_ptr<juce::AudioFormatReader> reader(
      wav.createReaderFor(stream.release(), true));
  if (reader == nullptr) {
    throw std::runtime_error("not a WAV file: " + file.string());
  }
  AudioBuffer audio;
  audio.sampleRate = reader->sampleRate;
  const auto frameCount = static_cast<int>(reader->lengthInSamples);
  juce::AudioBuffer<float> buffer(static_cast<int>(reader->numChannels),
                                  frameCount);
  reader->read(&buffer, 0, frameCount, 0, true, true);
  for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
    const std::span samples(buffer.getReadPointer(channel),
                            static_cast<std::size_t>(frameCount));
    audio.channels.emplace_back(samples.begin(), samples.end());
  }
  return audio;
}

} // namespace lina::engine::testing
