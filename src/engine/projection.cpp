// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/projection.hpp"

#include "lina/dsp/levels.hpp"
#include "lina/engine/internal/built_in_devices.hpp"
#include "lina/engine/internal/hosted_plugins.hpp"
#include "lina/engine/internal/mixing.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <stdexcept>
#include <utility>

namespace lina::engine::internal {

namespace {

namespace te = tracktion;

using model::ChangeKind;
using model::ObjectKind;
using model::Property;
using model::PropertySet;

/// The level the engine treats as silence.
constexpr float engineSilenceDb = -100.0F;

float engineDb(double db) {
  return db <= model::silenceDb ? engineSilenceDb : static_cast<float>(db);
}

/// True when two clips play the same material, whatever their gain.
bool sameMaterial(const internal::AudioClipContent &a,
                  internal::AudioClipContent b) {
  b.audio.gainDb = a.audio.gainDb;
  return a == b;
}

/// True when a change says that one of the properties changed.
bool touches(const model::Change &change,
             std::initializer_list<Property> properties) {
  return change.kind == ChangeKind::Changed &&
         std::ranges::any_of(properties, [&](Property property) {
           return change.properties.contains(property);
         });
}

/// The engine answers with null when it will not make what it was asked
/// for: a plugin of a type nobody registered, or one object more than its
/// limits allow. That must not pass for success.
void requireMade(bool made, const char *what) {
  if (!made) {
    throw std::runtime_error(std::string("the engine did not create ") + what);
  }
}

te::Plugin::Ptr insertPlugin(te::PluginList &list,
                             const juce::ValueTree &state) {
  auto plugin = list.insertPlugin(state, -1);
  requireMade(plugin != nullptr, "a plugin");
  return plugin;
}

/// The media reference of an audio clip. A document always has it; a
/// project that was never checked may not.
const model::MediaReference &mediaOf(const model::Project &project,
                                     model::MediaId media) {
  const model::MediaReference *reference = model::findMedia(project, media);
  if (reference == nullptr) {
    throw std::invalid_argument(
        "the project has an audio clip without its media reference");
  }
  return *reference;
}

/// Puts the plugins of a list into the given order. Plugins of the list that
/// are not named end up behind them.
void orderPlugins(te::PluginList &list,
                  const std::vector<te::Plugin *> &wanted) {
  for (std::size_t index = 0; index < wanted.size(); ++index) {
    const auto position = static_cast<int>(index);
    if (list.getPlugins().getObjectPointer(position) != wanted.at(index)) {
      list.insertPlugin(te::Plugin::Ptr(wanted.at(index)), position, nullptr);
      requireMade(list.getPlugins().getObjectPointer(position) ==
                      wanted.at(index),
                  "a place in a plugin chain");
    }
  }
}

template <class Plugin>
juce::ReferenceCountedObjectPtr<Plugin> insertOwn(te::PluginList &list,
                                                  const char *what) {
  const auto plugin = insertPlugin(list, Plugin::create());
  juce::ReferenceCountedObjectPtr<Plugin> own(
      dynamic_cast<Plugin *>(plugin.get()));
  requireMade(own != nullptr, what);
  return own;
}

/// Every clip the projection plays: arrangement clips, and audio clips in
/// slots, which are planned ready to be cued.
template <class Each>
void forEachProjectedClip(const model::Project &project, const Each &each) {
  for (const model::Track &track : project.tracks) {
    for (const model::Slot &slot : track.slots) {
      if (slot.clip.has_value() &&
          std::holds_alternative<model::AudioContent>(slot.clip->content)) {
        each(track, *slot.clip, true);
      }
    }
    for (const model::Clip &clip : track.arrangement) {
      each(track, clip, false);
    }
  }
}

/// True when the file runs on from `loopEnd` into `loopStart` without a
/// step: the sample at the loop start is, on every channel, close to the
/// one that would follow the loop end (or to the last one, at the end of
/// the file).
bool joinsCleanly(const MediaFile &file, std::int64_t loopStart,
                  std::int64_t loopEnd) {
  std::array<float, 2> startLeft{};
  std::array<float, 2> startRight{};
  std::array<float, 2> nextLeft{};
  std::array<float, 2> nextRight{};
  file.read(loopStart, std::span(startLeft).first(1),
            std::span(startRight).first(1));
  const std::int64_t next = loopEnd < file.frames() ? loopEnd : loopEnd - 1;
  file.read(next, std::span(nextLeft).first(1), std::span(nextRight).first(1));
  return std::max(std::abs(startLeft.front() - nextLeft.front()),
                  std::abs(startRight.front() - nextRight.front())) <=
         cleanJoinTolerance;
}

template <class Each>
void forEachTrack(const model::Project &project, const Each &each) {
  for (const model::Track &track : project.tracks) {
    each(track);
  }
  for (const model::Track &track : project.returns) {
    each(track);
  }
}

} // namespace

/// What a change set asks for, sorted into the work it leads to.
struct Projection::Pending {
  bool timing{false};
  bool trackList{false};
  bool mixer{false};
  std::set<model::TrackId> inputs;
  std::set<model::TrackId> automation;
  bool allChains{false};
  std::set<model::TrackId> chains;
  std::set<model::DeviceId> devices;
  std::vector<model::DeviceId> removedDevices;
  std::set<model::ClipId> clips;
  std::vector<model::ClipId> removedClips;
  std::set<model::MediaId> media;

  void see(const model::Change &change);
  void seeProject(const model::Change &change);
  void seeTrack(const model::Change &change);
  void seeDevice(const model::Change &change);
  void seeClip(const model::Change &change);
};

void Projection::Pending::see(const model::Change &change) {
  // Scenes and slots are not projected.
  const ObjectKind kind = change.object.kind;
  if (kind == ObjectKind::Project) {
    seeProject(change);
  } else if (kind == ObjectKind::Media) {
    if (touches(change, {Property::Path})) {
      media.insert(model::MediaId{change.object.id});
    }
  } else if (kind == ObjectKind::Track) {
    seeTrack(change);
  } else if (kind == ObjectKind::Device) {
    seeDevice(change);
  } else if (kind == ObjectKind::Clip) {
    seeClip(change);
  } else if (kind == ObjectKind::Note) {
    clips.insert(model::ClipId{change.parent.id});
  } else if (kind == ObjectKind::Envelope) {
    // An envelope that went with its device is on another track now.
    for (const model::ObjectRef parent :
         {change.parent, change.previousParent}) {
      automation.insert(model::TrackId{parent.id});
    }
  }
}

void Projection::Pending::seeProject(const model::Change &change) {
  // The project has one entry at most. The time signature is not projected.
  timing = touches(change, {Property::Tempo});
  if (touches(change, {Property::TrackOrder, Property::ReturnOrder})) {
    trackList = true;
    allChains = true;
  }
}

void Projection::Pending::seeTrack(const model::Change &change) {
  const bool restored = change.kind == ChangeKind::Changed &&
                        change.properties == PropertySet::all();
  if (change.kind != ChangeKind::Changed || restored) {
    trackList = true;
    allChains = true;
    mixer = true;
    return;
  }
  if (touches(change, {Property::DeviceOrder})) {
    chains.insert(model::TrackId{change.object.id});
  }
  if (touches(change,
              {Property::Armed, Property::Monitoring, Property::Input})) {
    inputs.insert(model::TrackId{change.object.id});
  }
  mixer = mixer || touches(change, {
                                       Property::Volume,
                                       Property::Pan,
                                       Property::Mute,
                                       Property::Solo,
                                       Property::Sends,
                                   });
}

void Projection::Pending::seeDevice(const model::Change &change) {
  const model::DeviceId device{change.object.id};
  if (change.kind == ChangeKind::Removed) {
    removedDevices.push_back(device);
    return;
  }
  // A device that moved is also reported on both of its tracks, as a change
  // of their device order.
  if (change.kind == ChangeKind::Added ||
      change.properties == PropertySet::all()) {
    chains.insert(model::TrackId{change.parent.id});
  }
  if (change.kind == ChangeKind::Added ||
      touches(change,
              {Property::Bypassed, Property::State, Property::Parameters})) {
    devices.insert(device);
  }
}

void Projection::Pending::seeClip(const model::Change &change) {
  const model::ClipId clip{change.object.id};
  if (change.kind == ChangeKind::Removed) {
    removedClips.push_back(clip);
  } else {
    clips.insert(clip);
  }
}

Projection::Projection(const DeviceRegistry &devices, SessionControl &session,
                       LiveControl &live, RecordingWriter &writer)
    : registry_(&devices), session_(&session), live_(&live), writer_(&writer) {}

void Projection::setMediaBase(const std::filesystem::path &mediaBase) {
  if (!mediaBase.is_absolute()) {
    throw std::invalid_argument("the media base must be an absolute path");
  }
  mediaBase_ = mediaBase;
}

void Projection::build(const model::Project &project,
                       const std::filesystem::path &mediaBase) {
  setMediaBase(mediaBase);
  suspended_.clear();
  held_.clear();
  buildAll(project);
}

void Projection::buildAll(const model::Project &project) {
  clear();
  // Identities start again in another project: no request is for it.
  session_->clear();
  try {
    setEngineDefaults();
    setTiming(project);
    masterId_ = project.master.id;
    masterStrip_ = insertOwn<StripGainPlugin>(edit_->getMasterPluginList(),
                                              "a strip gain");
    masterStrip_->attachLive(*live_);
    createMissingTracks(project);
    orderTracks(project);
    syncAutomation(project, {}, true);
    syncChains(project, {}, true);
    forEachTrack(project, [this](const model::Track &track) {
      for (const model::Device &device : track.devices) {
        syncDevice(device);
      }
    });
    for (const model::Device &device : project.master.devices) {
      syncDevice(device);
    }
    forEachProjectedClip(
        project, [&](const model::Track &track, const model::Clip &clip,
                     bool inSlot) { syncClip(project, track, clip, inSlot); });
    for (const model::Track &track : project.tracks) {
      for (const model::Slot &slot : track.slots) {
        if (slot.clip.has_value()) {
          syncSlotClip(track, slot.id, *slot.clip);
        }
      }
    }
    syncMixer(project);
    followAll();
    syncInputs(project, {}, true);
  } catch (...) {
    clear();
    throw;
  }
  forgetUnusedFiles();
  edit_->getUndoManager().clearUndoHistory();
  built_ = true;
}

void Projection::apply(const model::Project &project,
                       const model::ChangeSet &changes) {
  if (!built_) {
    throw std::logic_error("Projection::apply needs a built projection");
  }
  try {
    applyChanges(project, changes);
  } catch (...) {
    // Whatever threw left the edit somewhere between two documents. The
    // project says where it should be.
    buildAll(project);
    throw;
  }
}

void Projection::applyChanges(const model::Project &project,
                              const model::ChangeSet &changes) {
  Pending pending;
  for (const model::Change &change : changes.changes()) {
    pending.see(change);
  }

  const bool tempoChanged = pending.timing && project.tempo != tempo_;
  if (pending.timing) {
    setTiming(project);
  }
  for (const model::ClipId clip : pending.removedClips) {
    removeClip(clip);
  }
  for (const model::DeviceId device : pending.removedDevices) {
    removeDevice(device);
  }
  // New tracks first, so that what moved onto them finds them; tracks that
  // are gone last, so that what moved off them is taken out before.
  if (pending.trackList) {
    createMissingTracks(project);
  }
  // Whether a track's sends are automated decides what its chain holds.
  syncAutomation(project, pending.automation, pending.trackList);
  pending.chains.merge(std::set(pending.automation));
  syncChains(project, pending.chains, pending.allChains);
  syncDevices(project, pending.devices);
  syncClips(project, pending.clips);
  relink(project, pending.media);
  if (tempoChanged) {
    placeAllClips();
    republishAll();
  }
  if (pending.mixer) {
    syncMixer(project);
  }
  if (pending.trackList) {
    removeGoneTracks(project);
    orderTracks(project);
  }
  if (tempoChanged || pending.trackList || !pending.automation.empty()) {
    followAll();
  }
  syncInputs(project, pending.inputs, pending.trackList);
  forgetUnusedFiles();
  edit_->getUndoManager().clearUndoHistory();
}

void Projection::setSampleRate(double sampleRate) {
  if (sampleRate == sampleRate_) {
    return;
  }
  sampleRate_ = sampleRate;
  placeAllClips();
  republishAll();
  if (built_) {
    followAll();
  }
  // Audio rings hold seconds of audio at the rate they were made for.
  for (auto &[id, entry] : tracks_) {
    if (entry.recorder != nullptr && entry.recorder->isAudio()) {
      makeRecorder(id, entry);
    }
  }
  edit_->getUndoManager().clearUndoHistory();
}

void Projection::clear() {
  releaseEngineObjects();
  for (auto *track : te::getAudioTracks(*edit_)) {
    edit_->deleteTrack(track);
  }
  edit_->getMasterPluginList().clear();
  edit_->getUndoManager().clearUndoHistory();
}

void Projection::releaseEngineObjects() {
  built_ = false;
  clips_.clear();
  slotClips_.clear();
  for (const auto &[id, entry] : devices_) {
    if (entry.binding != nullptr) {
      entry.binding->release(*entry.plugin, id);
    }
  }
  devices_.clear();
  for (auto &[id, entry] : tracks_) {
    entry.track->removeListener(&quietListener_);
    forgetRecorder(entry);
  }
  tracks_.clear();
  masterStrip_ = nullptr;
  masterLevels_ = {};
  files_.clear();
  unpublished_.clear();
}

void Projection::setEngineDefaults() {
  // Everything the engine would otherwise decide for itself and that can be
  // heard. Its master volume plugin stays in the path at unity; the
  // master's level is the strip gain in front of it.
  edit_->setMasterVolumeSliderPos(te::decibelsToVolumeFaderPosition(0.0F));
  edit_->setMasterPanPos(0.0F);
  edit_->getMasterVolumePlugin()->setPanLaw(te::PanLawLinear);
  edit_->masterFadeIn = te::TimeDuration{};
  edit_->masterFadeOut = te::TimeDuration{};
  edit_->clickTrackEnabled = false;
  edit_->getTransport().looping = false;
  auto *signature = edit_->tempoSequence.getTimeSig(0);
  signature->numerator = 4;
  signature->denominator = 4;
}

void Projection::setTiming(const model::Project &project) {
  tempo_ = project.tempo;
  edit_->tempoSequence.getTempo(0)->setBpm(project.tempo.beatsPerMinute());
}

void Projection::createMissingTracks(const model::Project &project) {
  forEachTrack(project, [this](const model::Track &track) {
    if (tracks_.contains(track.id)) {
      return;
    }
    TrackEntry entry;
    entry.kind = track.kind;
    entry.track = edit_->insertNewAudioTrack(
        te::TrackInsertPoint(nullptr, te::getTopLevelTracks(*edit_).getLast()),
        nullptr, false);
    requireMade(entry.track != nullptr, "a track");
    entry.track->addListener(&quietListener_);
    auto &list = entry.track->pluginList;
    if (track.kind == model::TrackKind::Midi) {
      entry.sequencer = insertOwn<SequencerPlugin>(list, "a sequencer");
      entry.sequencer->lane().attach(*session_, track.id);
      entry.sequencer->attachLive(*live_);
      unpublished_.insert(track.id);
    }
    if (track.kind == model::TrackKind::Audio) {
      entry.player = insertOwn<AudioPlayerPlugin>(list, "an audio player");
      entry.cues = insertOwn<SessionCuePlugin>(list, "a session cue plugin");
      entry.cues->attach(*session_, track.id, *entry.player, live_);
      entry.trackInput =
          insertOwn<TrackInputPlugin>(list, "a track input plugin");
      entry.trackInput->attach(*live_, *entry.cues, *entry.player);
      entry.player->attachLive(*live_);
      unpublished_.insert(track.id);
    }
    if (track.kind == model::TrackKind::Return) {
      entry.bus = nextBus_++;
      entry.input = insertPlugin(
          list, te::createValueTree(te::IDs::PLUGIN, te::IDs::type,
                                    te::AuxReturnPlugin::xmlTypeName,
                                    te::IDs::busNum, entry.bus));
      entry.strip = insertOwn<StripGainPlugin>(list, "a strip gain");
    } else {
      entry.strip = insertOwn<StripGainPlugin>(list, "a strip gain");
      entry.output = insertOwn<StripGainPlugin>(list, "a strip gain");
      // What the strip put out, whatever a send's level made of it since.
      entry.output->setSource(entry.strip);
    }
    entry.strip->attachLive(*live_);
    tracks_.emplace(track.id, std::move(entry));
  });
}

void Projection::removeGoneTracks(const model::Project &project) {
  std::vector<model::TrackId> gone;
  std::erase_if(tracks_, [&](const auto &item) {
    if (model::findTrack(project, item.first) != nullptr) {
      return false;
    }
    gone.push_back(item.first);
    item.second.track->removeListener(&quietListener_);
    forgetRecorder(item.second);
    edit_->deleteTrack(item.second.track.get());
    return true;
  });
  session_->forget(gone);
}

void Projection::orderTracks(const model::Project &project) {
  std::vector<te::AudioTrack *> wanted;
  forEachTrack(project, [&](const model::Track &track) {
    wanted.push_back(tracks_.at(track.id).track.get());
  });
  for (std::size_t index = 0; index < wanted.size(); ++index) {
    auto *current =
        te::getAudioTracks(*edit_).getUnchecked(static_cast<int>(index));
    if (current == wanted.at(index)) {
      continue;
    }
    edit_->moveTrack(wanted.at(index), te::TrackInsertPoint(*current, true));
  }
}

void Projection::syncChains(const model::Project &project,
                            const std::set<model::TrackId> &only, bool all) {
  if (!all && only.empty()) {
    return;
  }
  forEachTrack(project, [&](const model::Track &track) {
    if (all || only.contains(track.id)) {
      syncChain(project, track);
    }
  });
  if (all || only.contains(project.master.id)) {
    syncMasterChain(project.master);
  }
}

void Projection::syncChain(const model::Project &project,
                           const model::Track &track) {
  TrackEntry &entry = tracks_.at(track.id);
  auto &list = entry.track->pluginList;
  std::vector<te::Plugin *> wanted;
  if (entry.sequencer != nullptr) {
    wanted.push_back(entry.sequencer.get());
  }
  if (entry.player != nullptr) {
    // The cues for a block are given before the player plays it, and the
    // input joins what it played.
    wanted.push_back(entry.cues.get());
    wanted.push_back(entry.player.get());
    wanted.push_back(entry.trackInput.get());
  }
  if (entry.input != nullptr) {
    wanted.push_back(entry.input.get());
  }
  for (const model::Device &device : track.devices) {
    wanted.push_back(deviceFor(device, list));
  }
  wanted.push_back(entry.strip.get());
  if (entry.output != nullptr) {
    syncSends(project, entry);
    for (const Send &send : entry.sends) {
      if (send.level != nullptr) {
        wanted.push_back(send.level.get());
      }
      wanted.push_back(send.plugin.get());
    }
    wanted.push_back(entry.output.get());
  }
  orderPlugins(list, wanted);
}

void Projection::syncMasterChain(const model::Track &master) {
  auto &list = edit_->getMasterPluginList();
  std::vector<te::Plugin *> wanted;
  wanted.reserve(master.devices.size() + 1);
  for (const model::Device &device : master.devices) {
    wanted.push_back(deviceFor(device, list));
  }
  wanted.push_back(masterStrip_.get());
  orderPlugins(list, wanted);
}

te::Plugin *Projection::deviceFor(const model::Device &device,
                                  te::PluginList &list) {
  if (const auto found = devices_.find(device.id); found != devices_.end()) {
    return found->second.plugin.get();
  }
  DeviceEntry entry;
  entry.binding = registry_->find(device.plugin);
  entry.stored = device;
  entry.plugin = insertPlugin(list, entry.binding != nullptr
                                        ? entry.binding->createState(device)
                                        : PlaceholderPlugin::create());
  return devices_.emplace(device.id, std::move(entry))
      .first->second.plugin.get();
}

void Projection::syncSends(const model::Project &project, TrackEntry &entry) {
  // One automated send makes the levels of all the track's sends plugins of
  // LINA's own: behind the first, the engine's sends no longer get what the
  // strip put out.
  const bool levelled = std::ranges::any_of(
      entry.levels.automation, [](const model::Envelope &envelope) {
        return std::holds_alternative<model::SendTarget>(envelope.target);
      });
  std::vector<Send> sends;
  for (const model::Track &target : project.returns) {
    const auto existing = std::ranges::find_if(
        entry.sends, [&target, levelled](const Send &send) {
          return send.target == target.id &&
                 (send.level != nullptr) == levelled;
        });
    if (existing != entry.sends.end()) {
      sends.push_back(*existing);
      entry.sends.erase(existing);
      continue;
    }
    const auto plugin = insertPlugin(
        entry.track->pluginList,
        te::createValueTree(te::IDs::PLUGIN, te::IDs::type,
                            te::AuxSendPlugin::xmlTypeName, te::IDs::busNum,
                            tracks_.at(target.id).bus));
    auto *send = dynamic_cast<te::AuxSendPlugin *>(plugin.get());
    requireMade(send != nullptr, "a send");
    sends.push_back({.target = target.id, .plugin = send, .level = {}});
    if (levelled) {
      sends.back().level =
          insertOwn<StripGainPlugin>(entry.track->pluginList, "a send level");
      sends.back().level->attachLive(*live_);
      sends.back().level->setSource(entry.strip);
    }
  }
  // What is left sends to return tracks that are gone, or in the other way.
  // A send is never changed from one way to the other: the graph that plays
  // until the new one is taken up would play it at the wrong level.
  for (const Send &send : entry.sends) {
    send.plugin->deleteFromParent();
    if (send.level != nullptr) {
      entry.levels.followed.erase(send.level.get());
      send.level->deleteFromParent();
    }
  }
  entry.sends = std::move(sends);
}

void Projection::syncDevices(const model::Project &project,
                             const std::set<model::DeviceId> &devices) {
  if (devices.empty()) {
    return;
  }
  const auto syncIn = [&](const model::Track &track) {
    for (const model::Device &device : track.devices) {
      if (devices.contains(device.id)) {
        syncDevice(device);
      }
    }
  };
  forEachTrack(project, syncIn);
  syncIn(project.master);
}

void Projection::setBypassed(te::Plugin &plugin, bool bypassed) {
  // Hosted plugins and built-in devices each fade in and out of their bypass
  // themselves; Tracktion's own switch would click (hosted_plugins.hpp,
  // built_in_devices.hpp). It is left for placeholders, which change nothing.
  if (auto *hosted = dynamic_cast<HostedPlugin *>(&plugin)) {
    hosted->setBypassed(bypassed);
  } else if (auto *builtIn = dynamic_cast<BuiltInPlugin *>(&plugin)) {
    builtIn->setBypassed(bypassed);
  } else {
    plugin.setEnabled(!bypassed);
  }
}

void Projection::syncDevice(const model::Device &device) {
  DeviceEntry &entry = devices_.at(device.id);
  entry.stored = device;
  setBypassed(*entry.plugin, device.bypassed);
  if (entry.binding != nullptr) {
    entry.binding->apply(*entry.plugin, device);
  }
}

void Projection::removeDevice(model::DeviceId device) {
  const auto found = devices_.find(device);
  if (found == devices_.end()) {
    return;
  }
  if (found->second.binding != nullptr) {
    found->second.binding->release(*found->second.plugin, device);
  }
  found->second.plugin->deleteFromParent();
  devices_.erase(found);
}

bool Projection::rebind() {
  bool made = false;
  for (auto &[id, entry] : devices_) {
    if (entry.binding != nullptr) {
      continue;
    }
    const DeviceBinding *binding = registry_->find(entry.stored.plugin);
    if (binding == nullptr) {
      continue;
    }
    auto *list = entry.plugin->getOwnerList();
    requireMade(list != nullptr, "a placeholder's chain");
    const int index = list->getPlugins().indexOf(entry.plugin.get());
    const auto plugin =
        list->insertPlugin(binding->createState(entry.stored), index);
    requireMade(plugin != nullptr, "a plugin");
    entry.plugin->deleteFromParent();
    entry.plugin = plugin;
    entry.binding = binding;
    setBypassed(*entry.plugin, entry.stored.bypassed);
    binding->apply(*entry.plugin, entry.stored);
    made = true;
  }
  if (made) {
    followAll();
  }
  // The edit's own undo history is not used (doc 13).
  edit_->getUndoManager().clearUndoHistory();
  return made;
}

void Projection::syncMixer(const model::Project &project) {
  const SoloState solo = soloState(project);
  for (const model::Track &track : project.tracks) {
    TrackEntry &entry = tracks_.at(track.id);
    entry.levels.mixer = track.mixer;
    entry.levels.audible = trackFeedsSends(track.mixer, solo);
    const float direct = trackReachesMaster(track.mixer, solo) ? 1.0F : 0.0F;
    entry.output->setGains({.left = direct, .right = direct});
    followTrack(entry);
  }
  for (const model::Track &track : project.returns) {
    TrackEntry &entry = tracks_.at(track.id);
    entry.levels.mixer = track.mixer;
    entry.levels.audible = returnReachesMaster(track.mixer, solo);
    followTrack(entry);
  }
  masterLevels_.mixer = project.master.mixer;
  masterLevels_.mixer.pan = 0.0;
  followStrip(masterLevels_, *masterStrip_);
}

void Projection::syncAutomation(const model::Project &project,
                                const std::set<model::TrackId> &only,
                                bool all) {
  forEachTrack(project, [&](const model::Track &track) {
    if (all || only.contains(track.id)) {
      tracks_.at(track.id).levels.automation = track.automation;
    }
  });
  if (all || only.contains(project.master.id)) {
    masterLevels_.automation = project.master.automation;
  }
}

void Projection::setSuspended(std::set<model::EnvelopeId> suspended) {
  suspended_ = std::move(suspended);
  if (built_) {
    followAll();
  }
}

void Projection::setHeld(const std::vector<HeldEnvelope> &held) {
  held_.clear();
  for (const HeldEnvelope &each : held) {
    model::Envelope still;
    still.id = each.envelope;
    still.points = {{.time = {}, .value = each.value}};
    held_.emplace(each.envelope, std::move(still));
  }
  if (built_) {
    followAll();
  }
}

void Projection::setRendering(bool rendering) {
  rendering_ = rendering;
  if (built_) {
    followAll();
  }
}

const model::Envelope *
Projection::played(const model::Envelope &envelope) const {
  if (envelope.points.empty() ||
      (!rendering_ && suspended_.contains(envelope.id))) {
    return nullptr;
  }
  const auto held = held_.find(envelope.id);
  return rendering_ || held == held_.end() ? &envelope : &held->second;
}

const model::Envelope *
Projection::active(const std::vector<model::Envelope> &automation,
                   const model::AutomationTarget &target) const {
  const auto found =
      std::ranges::find(automation, target, &model::Envelope::target);
  return found != automation.end() ? played(*found) : nullptr;
}

void Projection::followAll() {
  std::vector<const model::Envelope *> envelopes;
  const auto collect = [&envelopes](const Levels &levels) {
    for (const model::Envelope &envelope : levels.automation) {
      envelopes.push_back(&envelope);
    }
  };
  for (auto &[id, entry] : tracks_) {
    followTrack(entry);
    collect(entry.levels);
  }
  followStrip(masterLevels_, *masterStrip_);
  collect(masterLevels_);
  followDevices(envelopes);
}

void Projection::followTrack(TrackEntry &entry) {
  followStrip(entry.levels, *entry.strip);
  for (const Send &send : entry.sends) {
    const auto stored = std::ranges::find(entry.levels.mixer.sends, send.target,
                                          &model::Send::target);
    // Between the steps of an edit of the return tracks there may be a send
    // to one whose level is not known yet; the last step follows again.
    if (stored == entry.levels.mixer.sends.end()) {
      continue;
    }
    const double levelDb = stored->levelDb;
    if (send.level == nullptr) {
      send.plugin->setGainDb(engineDb(levelDb));
      continue;
    }
    const auto steady = static_cast<float>(dsp::gainFromDb(levelDb));
    follow(entry.levels, *send.level, {.left = steady, .right = steady},
           {
               .steady = levelDb,
               .envelope = active(entry.levels.automation,
                                  model::SendTarget{send.target}),
           },
           {});
  }
}

void Projection::followStrip(Levels &levels, StripGainPlugin &plugin) {
  // A strip that is not heard stays silent whatever its envelopes say.
  const auto source = [&](model::MixerParameter parameter, double steady) {
    return LevelSource{
        .steady = steady,
        .envelope = levels.audible ? active(levels.automation,
                                            model::MixerTarget{parameter})
                                   : nullptr,
    };
  };
  follow(levels, plugin, stripGains(levels.mixer, levels.audible),
         source(model::MixerParameter::Volume, levels.mixer.volumeDb),
         source(model::MixerParameter::Pan, levels.mixer.pan));
}

void Projection::follow(Levels &levels, StripGainPlugin &plugin,
                        StereoGain steady, const LevelSource &volume,
                        const LevelSource &pan) {
  plugin.setGains(steady);
  const auto known = levels.followed.find(&plugin);
  if (volume.envelope == nullptr && pan.envelope == nullptr) {
    if (known != levels.followed.end()) {
      plugin.setAutomation(nullptr);
      levels.followed.erase(known);
    }
    return;
  }
  const std::array constant{
      model::AutomationPoint{.time = {}, .value = volume.steady},
      model::AutomationPoint{.time = {}, .value = pan.steady},
  };
  const auto points = [](const LevelSource &source,
                         const model::AutomationPoint &still) {
    return source.envelope != nullptr ? std::span(source.envelope->points)
                                      : std::span(&still, 1);
  };
  const std::span volumePoints = points(volume, constant.front());
  const std::span panPoints = points(pan, constant.back());
  const TimeMap time = timeMap();
  if (known != levels.followed.end() && known->second.time == time &&
      std::ranges::equal(known->second.volume, volumePoints) &&
      std::ranges::equal(known->second.pan, panPoints)) {
    return;
  }
  plugin.setAutomation(std::make_shared<const GainAutomation>(
      nextGain_++, time, AutomationCurve::fromPoints(volumePoints, time, false),
      AutomationCurve::fromPoints(panPoints, time, false)));
  levels.followed.insert_or_assign(
      &plugin, FollowedGain{
                   .time = time,
                   .volume = {volumePoints.begin(), volumePoints.end()},
                   .pan = {panPoints.begin(), panPoints.end()},
               });
}

void Projection::followDevices(
    const std::vector<const model::Envelope *> &automation) {
  std::map<model::DeviceId, DeviceAutomation> wanted;
  for (const model::Envelope *envelope : automation) {
    const auto *target =
        std::get_if<model::DeviceParameterTarget>(&envelope->target);
    const model::Envelope *shape =
        target != nullptr ? played(*envelope) : nullptr;
    if (shape != nullptr) {
      wanted
          .try_emplace(target->device,
                       DeviceAutomation{.time = timeMap(), .parameters = {}})
          .first->second.parameters.push_back(
              {.id = target->parameter, .points = shape->points});
    }
  }
  for (auto &[id, entry] : devices_) {
    if (entry.binding == nullptr) {
      continue;
    }
    const auto found = wanted.find(id);
    if (found == wanted.end()) {
      if (entry.followed) {
        entry.binding->automate(*entry.plugin, id,
                                {.time = timeMap(), .parameters = {}}, *live_);
        entry.followed.reset();
      }
      continue;
    }
    if (entry.followed != found->second) {
      entry.binding->automate(*entry.plugin, id, found->second, *live_);
      entry.followed = std::move(found->second);
    }
  }
}

void Projection::syncClips(const model::Project &project,
                           const std::set<model::ClipId> &clips) {
  if (clips.empty()) {
    return;
  }
  // One walk over the project finds them all; the document has no index.
  for (const model::Track &track : project.tracks) {
    for (const model::Slot &slot : track.slots) {
      if (!slot.clip.has_value() || !clips.contains(slot.clip->id)) {
        continue;
      }
      if (std::holds_alternative<model::AudioContent>(slot.clip->content)) {
        syncClip(project, track, *slot.clip, true);
      } else {
        removeEntry(slot.clip->id);
      }
      syncSlotClip(track, slot.id, *slot.clip);
    }
    for (const model::Clip &clip : track.arrangement) {
      if (clips.contains(clip.id)) {
        removeSlotClip(clip.id);
        syncClip(project, track, clip, false);
      }
    }
  }
}

void Projection::syncSlotClip(const model::Track &track, model::SlotId slot,
                              const model::Clip &clip) {
  const auto *midi = std::get_if<model::MidiContent>(&clip.content);
  if (midi == nullptr) {
    // An audio clip in a slot is planned with the track's audio (syncClip);
    // its scheduler needs to know which slot it is in.
    ClipEntry &entry = clips_.at(clip.id);
    if (entry.slot != slot) {
      entry.slot = slot;
      unpublished_.insert(track.id);
    }
    return;
  }
  MidiClipContent content{
      .extent = clip.extent,
      .loop = clip.loop,
      .notes = midi->notes,
  };
  SlotClipEntry &entry = slotClips_[clip.id];
  if (entry.pattern != nullptr && entry.track != track.id) {
    // The track it moved off goes, if it goes, after this (applyChanges()).
    tracks_.at(entry.track).slotClips.erase(clip.id);
    unpublished_.insert(entry.track);
    entry.pattern = nullptr;
  }
  entry.track = track.id;
  tracks_.at(track.id).slotClips.insert(clip.id);
  if (entry.slot != slot) {
    entry.slot = slot;
    unpublished_.insert(track.id);
  }
  // A change of name or colour leaves what the clip plays as it was.
  if (entry.pattern == nullptr || entry.content != content) {
    entry.pattern = std::make_shared<const SessionPattern>(content);
    entry.content = std::move(content);
    unpublished_.insert(track.id);
  }
}

void Projection::removeSlotClip(model::ClipId clip) {
  const auto found = slotClips_.find(clip);
  if (found == slotClips_.end()) {
    return;
  }
  // A track goes after the clips taken out with it (applyChanges()).
  tracks_.at(found->second.track).slotClips.erase(clip);
  unpublished_.insert(found->second.track);
  slotClips_.erase(found);
}

void Projection::republishAll() {
  for (const auto &[id, entry] : tracks_) {
    if (entry.sequencer != nullptr || entry.player != nullptr) {
      unpublished_.insert(id);
    }
  }
}

void Projection::syncClip(const model::Project &project,
                          const model::Track &track, const model::Clip &clip,
                          bool inSlot) {
  ClipEntry &entry = clips_[clip.id];
  if (const auto *midi = std::get_if<model::MidiContent>(&clip.content)) {
    syncMidiClip(clip.id, entry, track,
                 {
                     .extent = clip.extent,
                     .loop = clip.loop,
                     .notes = midi->notes,
                 });
    return;
  }
  const auto &audio = std::get<model::AudioContent>(clip.content);
  const model::MediaReference &media = mediaOf(project, audio.media);
  syncAudioClip(clip.id, entry, track,
                {
                    .extent = clip.extent,
                    .loop = clip.loop,
                    .audio = audio,
                    .fileSampleRate = media.sampleRate,
                },
                inSlot);
  setFile(entry, mediaFile(media));
}

void Projection::syncAudioClip(model::ClipId id, ClipEntry &entry,
                               const model::Track &track,
                               AudioClipContent content, bool inSlot) {
  const bool known = entry.revision != 0;
  if (known && entry.track != track.id) {
    leaveTrack(id, entry);
  }
  // A change of name or colour leaves what the clip plays as it was, and
  // so its revision; so does a change of gain, which the player applies to
  // what it plays, in place.
  if (!known || entry.track != track.id || entry.inSlot != inSlot ||
      !sameMaterial(std::get<AudioClipContent>(entry.content), content)) {
    entry.revision = nextRevision_++;
  }
  entry.track = track.id;
  entry.inSlot = inSlot;
  entry.content = std::move(content);
  tracks_.at(track.id).audioClips.insert(id);
  unpublished_.insert(track.id);
}

void Projection::syncMidiClip(model::ClipId id, ClipEntry &entry,
                              const model::Track &track,
                              MidiClipContent content) {
  // A clip new to the projection has no playback yet.
  const bool known = entry.playback != nullptr && entry.track == track.id;
  if (!known) {
    leaveTrack(id, entry);
    entry.track = track.id;
  }
  // A change of name or colour leaves what the clip plays as it was.
  if (!known || std::get<MidiClipContent>(entry.content) != content) {
    entry.content = std::move(content);
    placeClip(id, entry);
  }
}

void Projection::leaveTrack(model::ClipId id, const ClipEntry &entry) {
  const auto found = tracks_.find(entry.track);
  if (found == tracks_.end()) {
    return;
  }
  // The track had the clip: its plan or sequence changes.
  found->second.midiClips.erase(id);
  found->second.audioClips.erase(id);
  unpublished_.insert(entry.track);
}

void Projection::removeClip(model::ClipId clip) {
  removeEntry(clip);
  removeSlotClip(clip);
}

void Projection::removeEntry(model::ClipId clip) {
  const auto found = clips_.find(clip);
  if (found == clips_.end()) {
    return;
  }
  leaveTrack(clip, found->second);
  filesChanged_ =
      filesChanged_ || !found->second.file.getFullPathName().isEmpty();
  clips_.erase(found);
}

void Projection::setFile(ClipEntry &entry, const juce::File &file) {
  if (file != entry.file) {
    entry.file = file;
    entry.revision = nextRevision_++;
    filesChanged_ = true;
    // Looked at now, so that a render never waits for it.
    std::ignore = fileState(file);
  }
}

void Projection::placeClip(model::ClipId id, ClipEntry &entry) {
  if (const auto *midi = std::get_if<MidiClipContent>(&entry.content)) {
    entry.playback = std::make_shared<const ClipPlayback>(*midi, timeMap());
    tracks_.at(entry.track).midiClips.insert(id);
  }
  unpublished_.insert(entry.track);
}

void Projection::placeAllClips() {
  for (auto &[id, entry] : clips_) {
    placeClip(id, entry);
  }
}

void Projection::relink(const model::Project &project,
                        const std::set<model::MediaId> &media) {
  if (media.empty()) {
    return;
  }
  for (auto &[id, entry] : clips_) {
    const auto *audio = std::get_if<AudioClipContent>(&entry.content);
    if (audio == nullptr || !media.contains(audio->audio.media)) {
      continue;
    }
    const juce::File before = entry.file;
    setFile(entry, mediaFile(mediaOf(project, audio->audio.media)));
    if (before != entry.file) {
      unpublished_.insert(entry.track);
    }
  }
}

juce::File Projection::mediaFile(const model::MediaReference &media) const {
  std::filesystem::path path(media.path);
  if (path.is_relative()) {
    path = mediaBase_ / path;
  }
  return {juce::String(path.lexically_normal().string())};
}

const Projection::FileState &Projection::fileState(const juce::File &file) {
  const std::string path = file.getFullPathName().toStdString();
  if (const auto known = files_.find(path); known != files_.end()) {
    return known->second;
  }
  FileState state;
  auto opened = MediaFile::open(path);
  if (opened.has_value()) {
    state.file = std::move(*opened);
    state.sampleRate = state.file->sampleRate();
    // Its pages are loaded off the main and audio threads before playback
    // needs them.
    prefaulter_.request(state.file);
  } else {
    state.problem = opened.error().problem;
    state.sampleRate = opened.error().sampleRate;
  }
  return files_.emplace(path, std::move(state)).first->second;
}

void Projection::forgetUnusedFiles() {
  if (!std::exchange(filesChanged_, false)) {
    return;
  }
  std::set<std::string> used;
  for (const auto &[id, entry] : clips_) {
    if (std::holds_alternative<AudioClipContent>(entry.content)) {
      used.insert(entry.file.getFullPathName().toStdString());
    }
  }
  std::erase_if(files_,
                [&](const auto &item) { return !used.contains(item.first); });
}

std::vector<MediaReport> Projection::mediaProblems() const {
  std::map<model::MediaId, MediaReport> reports;
  for (const auto &[id, entry] : clips_) {
    const auto *audio = std::get_if<AudioClipContent>(&entry.content);
    if (audio == nullptr) {
      continue;
    }
    const FileState &file =
        files_.at(entry.file.getFullPathName().toStdString());
    std::optional<MediaProblem> problem = file.problem;
    if (!problem.has_value() &&
        file.sampleRate != static_cast<double>(audio->fileSampleRate)) {
      problem = MediaProblem::SampleRateDiffers;
    }
    if (problem.has_value()) {
      reports.insert_or_assign(audio->audio.media,
                               MediaReport{
                                   .media = audio->audio.media,
                                   .problem = *problem,
                                   .fileSampleRate = file.sampleRate,
                               });
    }
  }
  std::vector<MediaReport> list;
  list.reserve(reports.size());
  for (const auto &[media, report] : reports) {
    list.push_back(report);
  }
  return list;
}

std::shared_ptr<const TrackPlan> Projection::planTrack(TrackEntry &entry) {
  const TimeMap time = timeMap();
  std::vector<std::shared_ptr<const MediaFile>> files;
  std::vector<ClipPlan> arrangement;
  std::vector<ClipPlan> slots;
  bool stretches = false;
  for (const model::ClipId id : entry.audioClips) {
    const ClipEntry &clip = clips_.at(id);
    const FileState &state = fileState(clip.file);
    if (!state.playable()) {
      continue;
    }
    // The file's own rate counts, whatever the media reference states.
    AudioClipContent played = std::get<AudioClipContent>(clip.content);
    played.fileSampleRate =
        static_cast<std::uint32_t>(std::lround(state.file->sampleRate()));
    const MediaFile &file = *state.file;
    std::optional<ClipPlan> plan =
        planClip(id, played, time, clip.inSlot,
                 [&file](std::int64_t loopStart, std::int64_t loopEnd) {
                   return joinsCleanly(file, loopStart, loopEnd);
                 });
    if (!plan.has_value()) {
      continue;
    }
    plan->revision = clip.revision;
    const auto known = std::ranges::find(files, state.file);
    plan->file = static_cast<std::size_t>(known - files.begin());
    if (known == files.end()) {
      files.push_back(state.file);
    }
    stretches = stretches || plan->playback.rendering == Rendering::Stretched;
    (clip.inSlot ? slots : arrangement).push_back(*plan);
  }
  std::ranges::sort(arrangement, {}, &ClipPlan::startFrame);
  std::ranges::sort(slots, {},
                    [](const ClipPlan &plan) { return plan.clip.value; });
  if (stretches && (entry.stretchers == nullptr ||
                    entry.stretchers->sampleRate() != sampleRate_)) {
    entry.stretchers = std::make_shared<StretcherPool>(
        sampleRate_, AudioPlayerPlugin::stretchSlots);
  }
  // The files of the plan before stay alive for as long as this one, for
  // clips that fade out after an edit took them away.
  const auto previous = entry.player->published();
  return std::make_shared<const TrackPlan>(
      nextPlan_++, sampleRate_, std::move(arrangement), std::move(slots),
      std::move(files),
      previous == nullptr ? std::vector<std::shared_ptr<const MediaFile>>{}
                          : previous->files(),
      entry.stretchers);
}

std::vector<TrackLevel> Projection::takeLevels() const {
  std::vector<TrackLevel> levels;
  if (!built_) {
    return levels;
  }
  levels.reserve(tracks_.size() + 1);
  const auto take = [&levels](model::TrackId track, StripGainPlugin &strip) {
    const StereoPeak peak = strip.takePeaks();
    levels.push_back({.track = track, .left = peak.left, .right = peak.right});
  };
  for (const auto &[id, entry] : tracks_) {
    take(id, *entry.strip);
  }
  take(masterId_, *masterStrip_);
  return levels;
}

std::vector<model::ClipId> Projection::truncatedClips() const {
  std::vector<model::ClipId> clips;
  for (const auto &[id, entry] : clips_) {
    if (entry.playback != nullptr && entry.playback->events().truncated) {
      clips.push_back(id);
    }
  }
  return clips;
}

void Projection::syncInputs(const model::Project &project,
                            const std::set<model::TrackId> &only, bool all) {
  if (!all && only.empty()) {
    return;
  }
  for (const model::Track &track : project.tracks) {
    if (all || only.contains(track.id)) {
      syncInput(track, tracks_.at(track.id));
    }
  }
}

void Projection::syncInput(const model::Track &track, TrackEntry &entry) {
  TrackInputSettings settings{
      .armed = track.mixer.armed,
      .monitoring = track.mixer.monitoring,
      .kind = TrackInputSettings::Kind::None,
      .channel = 0,
      .stereo = false,
      .device = 0,
  };
  if (const auto *audio = std::get_if<model::AudioInput>(&track.mixer.input)) {
    settings.kind = TrackInputSettings::Kind::Audio;
    settings.channel = audio->channel;
    settings.stereo = audio->stereo;
  } else if (std::holds_alternative<model::AllMidiInputs>(track.mixer.input)) {
    settings.kind = TrackInputSettings::Kind::AllMidi;
  } else if (const auto *device =
                 std::get_if<model::MidiDeviceInput>(&track.mixer.input)) {
    settings.kind = TrackInputSettings::Kind::MidiDevice;
    settings.device = live_->midiDevice(device->device);
  }
  // The rings first: a track the audio thread sees armed has them.
  entry.armed = settings.armed;
  if (settings.armed && entry.recorder == nullptr) {
    makeRecorder(model::TrackId{track.id}, entry);
  } else if (entry.recorder != nullptr) {
    writer_->watch(entry.recorder, settings.armed);
  }
  if (entry.sequencer != nullptr) {
    entry.sequencer->setInputSettings(settings);
  } else {
    entry.cues->setInputSettings(settings);
  }
}

void Projection::makeRecorder(model::TrackId id, TrackEntry &entry) {
  if (entry.recorder != nullptr) {
    // What the old rings still hold is written; they are let go after.
    writer_->forget(entry.recorder.get());
  }
  entry.recorder =
      std::make_shared<TakeRecorder>(id, entry.player != nullptr, sampleRate_);
  if (entry.sequencer != nullptr) {
    entry.sequencer->setRecorder(entry.recorder);
  } else {
    entry.trackInput->setRecorder(entry.recorder);
  }
  writer_->watch(entry.recorder, entry.armed);
}

bool Projection::anyArmed() const {
  return std::ranges::any_of(
      tracks_, [](const auto &item) { return item.second.armed; });
}

void Projection::forgetRecorder(const TrackEntry &entry) {
  if (entry.recorder != nullptr) {
    writer_->forget(entry.recorder.get());
  }
}

void Projection::publish() {
  for (const model::TrackId id : std::exchange(unpublished_, {})) {
    const auto track = tracks_.find(id);
    // A track that is gone has nothing to play.
    if (track == tracks_.end()) {
      continue;
    }
    // Only audio and MIDI tracks are listed.
    if (track->second.player != nullptr) {
      track->second.player->publish(planTrack(track->second));
      track->second.cues->publish(cueContent(track->second));
      continue;
    }
    std::vector<SequencedClip> clips;
    clips.reserve(track->second.midiClips.size());
    for (const model::ClipId clip : track->second.midiClips) {
      clips.push_back({.clip = clip, .playback = clips_.at(clip).playback});
    }
    auto session = std::make_shared<SessionContent>(
        SessionContent{.time = timeMap(), .timings = {}, .patterns = {}});
    // A set is in order of identity, as the scheduler looks clips up.
    for (const model::ClipId clip : track->second.slotClips) {
      const auto &pattern = slotClips_.at(clip).pattern;
      session->timings.push_back({
          .clip = clip,
          .timing = pattern->timing(),
          .slot = slotClips_.at(clip).slot,
      });
      session->patterns.push_back(pattern);
    }
    track->second.sequencer->publish(std::move(clips), sampleRate_,
                                     std::move(session));
  }
}

std::shared_ptr<const CueContent>
Projection::cueContent(const TrackEntry &entry) const {
  auto content = std::make_shared<CueContent>(
      CueContent{.time = timeMap(), .timings = {}});
  // A set is in order of identity, as the scheduler looks clips up.
  for (const model::ClipId clip : entry.audioClips) {
    const ClipEntry &found = clips_.at(clip);
    if (found.inSlot) {
      const auto &audio = std::get<AudioClipContent>(found.content);
      content->timings.push_back({
          .clip = clip,
          .timing = clipTiming(audio.extent, audio.loop),
          .slot = found.slot,
      });
    }
  }
  return content;
}

void Projection::playbackStarting() {
  for (const auto &[id, entry] : tracks_) {
    if (entry.sequencer != nullptr) {
      entry.sequencer->requestStart();
    }
    if (entry.player != nullptr) {
      entry.player->requestStart();
      entry.cues->requestStart();
    }
  }
}

} // namespace lina::engine::internal
