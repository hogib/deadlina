// SPDX-License-Identifier: GPL-3.0-or-later
//
// The session on audio tracks (docs/design/05-session-workflow.md): audio
// clips in slots launched, stopped and taken over through the track's
// scheduler, which cues LINA's audio player (session_cues.hpp,
// audio_player.hpp). What is heard is checked against the files, frame by
// frame, and against the same clip played from the arrangement. Boundaries
// are worked out here from the definitions; the manual device runs every
// block on this thread.

#include <catch2/catch_test_macros.hpp>

#include "audio_checks.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/testing/fake_sound_system.hpp"
#include "projection_fixture.hpp"
#include "reference_signal.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeAudioClip;
using lina::model::testing::makeMedia;
using lina::model::testing::makeMidiClip;
using lina::model::testing::makeNote;

namespace {

constexpr double sampleRate = 48'000.0;
/// 120 beats per minute at 48 kHz.
constexpr std::int64_t quarter = 24'000;
constexpr std::int64_t bar = 4 * quarter;
constexpr std::int64_t barTicks = 4 * ticksPerQuarter;
/// The automatic fade at an audio clip's edges, in frames (2 ms).
constexpr std::int64_t fade = 96;
/// How far a launched clip may be from the same clip in the arrangement:
/// they play the same samples through the same code, so not at all.
constexpr float sameClipTolerance = 0.0F;

void append(AudioBuffer &audio, const AudioBuffer &more) {
  for (std::size_t channel = 0; channel < audio.channels.size(); ++channel) {
    auto &samples = audio.channels.at(channel);
    const auto &added = more.channels.at(channel);
    samples.insert(samples.end(), added.begin(), added.end());
  }
}

/// Audio tracks with two files of two seconds of noise at 48 kHz, whose warp
/// markers say four beats: at 120 beats per minute each plays at its own
/// speed, sample for sample.
struct AudioSession : ProjectionFixture {
  explicit AudioSession(std::string_view name)
      : ProjectionFixture(name), first(noise(2, 96'000, sampleRate, 21)),
        second(noise(2, 96'000, sampleRate, 22)) {
    writeWav(scratch / "media" / "first.wav", first);
    writeWav(scratch / "media" / "second.wav", second);
    firstMedia = add<ObjectKind::Media>(AddMedia{makeMedia("media/first.wav")});
    secondMedia =
        add<ObjectKind::Media>(AddMedia{makeMedia("media/second.wav")});
  }

  SceneId addScene() {
    return add<ObjectKind::Scene>(
        AddScene{.name = "scene", .index = project().scenes.size()});
  }

  SlotId slotOf(TrackId track, SceneId scene) {
    const Track *found = findTrack(project(), track);
    REQUIRE(found != nullptr);
    const auto slot = std::ranges::find(found->slots, scene, &Slot::scene);
    REQUIRE(slot != found->slots.end());
    return slot->id;
  }

  /// The second file in a slot, `length` long, looped over its first
  /// `loop` when set.
  ClipId addSlotClip(TrackId track, SceneId scene, TickDuration length,
                     std::optional<TickDuration> loop = std::nullopt) {
    Clip clip = makeAudioClip(secondMedia, beat(0), length);
    if (loop) {
      clip.loop = {.enabled = true, .start = TickPosition(), .length = *loop};
    }
    return add<ObjectKind::Clip>(
        AddClip{.container = slotOf(track, scene), .clip = clip});
  }

  [[nodiscard]] TrackSession stateOf(TrackId track) const {
    for (const TrackSession &state : engine.sessionState()) {
      if (state.track == track) {
        return state;
      }
    }
    FAIL("no session state for the track");
    return {};
  }

  [[nodiscard]] internal::AudioPlayerPlugin &player(TrackId track) {
    return *internal::TracktionAccess::projection(engine)
                .tracks()
                .at(track)
                .player;
  }

  void start(int blockSize = 512) {
    engine.openManualDevice({.sampleRate = sampleRate, .blockSize = blockSize});
    engine.play(0);
  }

  AudioBuffer first;
  AudioBuffer second;
  MediaId firstMedia;
  MediaId secondMedia;
};

} // namespace

TEST_CASE("an audio slot clip launched on a boundary starts on that frame and "
          "plays what the same clip plays in the arrangement there",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-launch");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  const ClipId clip = session.addSlotClip(track, scene, beats(2));
  session.edit(
      SetProjectProperty{DefaultLaunchValue{LaunchQuantisation::Bar1}});
  constexpr std::int64_t total = 3 * bar;

  for (const int blockSize : {512, 441, 7}) {
    CAPTURE(blockSize);
    session.start(blockSize);
    session.engine.backToArrangement(session.project(), std::nullopt);
    AudioBuffer launched = session.engine.process(30'001);
    session.engine.launchClip(session.project(), clip);
    append(launched, session.engine.process(total - 30'001));
    session.engine.stop();
    const auto &played = launched.channels.at(0);
    // Silent until the bar line, then the file from its start, past the
    // fade-in, for its two beats.
    CHECK(silent(played, 0, bar));
    CHECK(playsFile(played, bar + fade, session.second.channels.at(0), fade,
                    (2 * quarter) - (2 * fade)));
    CHECK(silent(played, bar + (2 * quarter), total));
    // Played once and ended: the track is still taken over.
    const TrackSession state = session.stateOf(track);
    CHECK(!state.playing.has_value());
    CHECK(state.suspended);
  }

  // The same clip in the arrangement at the launch, rendered.
  AudioBuffer once = session.engine.renderOffline({
      .format = {.sampleRate = sampleRate, .blockSize = 512},
      .startFrame = 0,
      .frameCount = total,
  });
  session.start();
  AudioBuffer launched = session.engine.process(30'001);
  session.engine.launchClip(session.project(), clip);
  append(launched, session.engine.process(total - 30'001));
  session.engine.stop();
  session.engine.backToArrangement(session.project(), std::nullopt);
  session.edit(MoveClip{
      .clip = clip,
      .container = track,
      .position = TickPosition{barTicks},
  });
  const AudioBuffer arranged = session.engine.renderOffline({
      .format = {.sampleRate = sampleRate, .blockSize = 512},
      .startFrame = 0,
      .frameCount = total,
  });
  // Tolerance: sameClipTolerance, none.
  CHECK(maxDifference(launched.channels.at(0), arranged.channels.at(0)) <=
        sameClipTolerance);
  CHECK(maxDifference(launched.channels.at(1), arranged.channels.at(1)) <=
        sameClipTolerance);
  // Renders ignore the session: before the move, the slot was silent.
  CHECK(silent(once.channels.at(0), 0, total));
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("a scene launches MIDI and audio tracks together and stops an "
          "audio track whose slot in it is empty",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-scene");
  const SceneId first = session.addScene();
  const SceneId second = session.addScene();
  // A MIDI track heard through its probe alone: it makes no sound.
  const TrackId midi = session.addTrack(TrackKind::Midi);
  const DeviceId probe = session.addDevice(midi, midiProbeDevice());
  const TrackId audio = session.addTrack(TrackKind::Audio);
  const TrackId other = session.addTrack(TrackKind::Audio);
  const ClipId notes = session.add<ObjectKind::Clip>(AddClip{
      .container = session.slotOf(midi, first),
      .clip = makeMidiClip(beat(0), beats(4),
                           {makeNote(60, beat(0), beats(1), 100)}),
  });
  const ClipId sound = session.addSlotClip(audio, first, beats(4), beats(4));
  const ClipId elsewhere =
      session.addSlotClip(other, second, beats(4), beats(4));
  session.edit(
      SetProjectProperty{DefaultLaunchValue{LaunchQuantisation::Bar1}});

  session.start();
  session.engine.launchClip(session.project(), elsewhere);
  AudioBuffer heard = session.engine.process(1'000);
  CHECK(session.stateOf(other).playing == elsewhere);
  session.engine.launchScene(session.project(), first);
  append(heard, session.engine.process(512));
  CHECK(session.stateOf(audio).queuedLaunch == sound);
  CHECK(session.stateOf(audio).boundary == TickPosition{barTicks});
  CHECK(session.stateOf(other).queuedStop);
  append(heard, session.engine.process((2 * bar) - 1'512));

  const TrackSession audioState = session.stateOf(audio);
  CHECK(audioState.playing == sound);
  CHECK(audioState.launchedAt == TickPosition{barTicks});
  CHECK(session.stateOf(midi).playing == notes);
  CHECK(!session.stateOf(other).playing.has_value());
  CHECK(session.stateOf(other).suspended);
  // The MIDI clip's note on the same frame as the audio clip's start.
  const auto heardNotes =
      dynamic_cast<MidiProbe &>(
          *internal::TracktionAccess::projection(session.engine)
               .devices()
               .at(probe)
               .plugin)
          .take();
  // Besides the engine's own "end all notes" when playback starts.
  const auto firstOn =
      std::ranges::find_if(heardNotes, [](const MidiProbe::Note &note) {
        return note.velocity > 0;
      });
  REQUIRE(firstOn != heardNotes.end());
  CHECK(firstOn->frame == bar);
  // Until the bar line the other track's clip; from it this track's, alone.
  const auto &played = heard.channels.at(0);
  CHECK(playsFile(played, fade, session.second.channels.at(0), fade,
                  bar - (2 * fade)));
  CHECK(playsFile(played, bar + fade, session.second.channels.at(0), fade,
                  quarter));
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("stopping an audio track's clip leaves it silent, and back to "
          "arrangement takes its arrangement up where the playhead is",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-stop");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  // The arrangement: the first file, looped, for eight beats.
  Clip looped = makeAudioClip(session.firstMedia, beat(0), beats(8));
  looped.loop = {.enabled = true, .start = TickPosition(), .length = beats(4)};
  session.addClip(track, looped);
  const ClipId clip = session.addSlotClip(track, scene, beats(4), beats(4));
  session.edit(
      SetProjectProperty{DefaultLaunchValue{LaunchQuantisation::Half}});

  session.start();
  AudioBuffer heard = session.engine.process(10'000);
  // Launched on beat 2, stopped on beat 4.
  session.engine.launchClip(session.project(), clip);
  append(heard, session.engine.process(40'000));
  CHECK(session.stateOf(track).playing == clip);
  session.engine.stopTrack(session.project(), track);
  append(heard, session.engine.process(50'000));
  CHECK(!session.stateOf(track).playing.has_value());
  CHECK(session.stateOf(track).suspended);
  session.engine.backToArrangement(session.project(), track);
  append(heard, session.engine.process(20'000));
  CHECK(!session.stateOf(track).suspended);

  const auto &played = heard.channels.at(0);
  const auto &arrangement = session.first.channels.at(0);
  const auto &slot = session.second.channels.at(0);
  // The arrangement until beat 2, the slot from there to beat 4, silence,
  // and the arrangement again from frame 100000, where its loop is then.
  CHECK(playsFile(played, fade, arrangement, fade, (2 * quarter) - (2 * fade)));
  CHECK(playsFile(played, (2 * quarter) + fade, slot, fade,
                  (2 * quarter) - (2 * fade)));
  CHECK(silent(played, bar + fade, 100'000));
  CHECK(playsFile(played, 100'000 + fade, arrangement, 4'000 + fade, 10'000));

  // Stopped, the clip that played is remembered and nothing is queued.
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(50'000);
  session.engine.stop();
  std::ignore = session.engine.process(512);
  const TrackSession stopped = session.stateOf(track);
  CHECK(!stopped.playing.has_value());
  CHECK(stopped.remembered == clip);
  CHECK(!stopped.queuedLaunch.has_value());
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("renders and exports ignore the session on audio tracks too",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-render");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  session.addClip(track, makeAudioClip(session.firstMedia, beat(0), beats(4)));
  const ClipId clip = session.addSlotClip(track, scene, beats(4), beats(4));
  const RenderRequest request{
      .format = {.sampleRate = sampleRate, .blockSize = 512},
      .startFrame = 0,
      .frameCount = bar,
  };
  const AudioBuffer arrangement = session.engine.renderOffline(request);
  REQUIRE(firstSoundingFrame(arrangement.channels.at(0)) >= 0);

  session.start();
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(1'000);
  const std::vector<TrackSession> live = session.engine.sessionState();
  REQUIRE(session.stateOf(track).playing == clip);
  CHECK(identical(session.engine.renderOffline(request), arrangement));
  const auto file = session.scratch / "render.wav";
  REQUIRE(session.engine.renderToWavFile(request, file).has_value());
  CHECK(maxDifference(readWav(file).channels.at(0),
                      arrangement.channels.at(0)) == 0.0F);
  CHECK(session.engine.sessionState() == live);
  CHECK(session.assertions.count() == 0);
}

namespace {

/// The track's scheduler on one playing block, as in a block that began
/// before the last change and runs the graph made for it: on the requests
/// that block took (SessionControl::beginBlock()), none of which may be
/// taken by a lane made since.
internal::LaneState blockBeganBefore(AudioSession &session, TrackId track) {
  internal::SessionCuePlugin &cues =
      *internal::TracktionAccess::projection(session.engine)
           .tracks()
           .at(track)
           .cues;
  const auto content = cues.published();
  REQUIRE(content != nullptr);
  std::ignore = cues.lane().advance(
      {
          .start = 0,
          .length = 512,
          .playing = true,
          .starting = false,
          .armed = false,
          .arrangementRecord = false,
          .startTick = std::nullopt,
      },
      content->time.atRate(sampleRate), content->timings);
  return cues.lane().state();
}

} // namespace

TEST_CASE("requests made for an audio track before a project was set anew "
          "are not taken",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-reset");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  const ClipId clip = session.addSlotClip(track, scene, beats(4), beats(4));
  session.start();
  std::ignore = session.engine.process(10'000);
  // Taken by the block that runs next, which the project set anew finds
  // under way.
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(512);
  REQUIRE(session.stateOf(track).queuedLaunch == clip);
  session.engine.setProject(session.project(), session.scratch);
  const internal::LaneState taken = blockBeganBefore(session, track);
  CHECK(taken.queued == internal::LaneState::Queued::None);
  CHECK(!taken.playing.has_value());
  session.engine.play(0);
  const AudioBuffer heard = session.engine.process(20'000);
  CHECK(silent(heard.channels.at(0), 0, 20'000));
  CHECK(!session.stateOf(track).playing.has_value());
}

namespace {

/// The frame of a tick at 120 beats per minute and 48 kHz, the later one on
/// a tie: a tick is 100/63 of a frame.
std::int64_t frameOf(std::int64_t ticks) { return ((ticks * 200) + 63) / 126; }

/// `plan` without its slot clips, or at another rate, numbered anew: what
/// the player has while an edit, or a change of device, is on its way.
std::shared_ptr<const internal::TrackPlan>
changedPlan(const internal::TrackPlan &plan, bool withSlots, double rate) {
  return std::make_shared<const internal::TrackPlan>(
      plan.number() + 1'000, rate, plan.arrangement(),
      withSlots ? plan.slots() : std::vector<internal::ClipPlan>{},
      plan.files(), std::vector<std::shared_ptr<const internal::MediaFile>>{},
      plan.stretchers());
}

} // namespace

TEST_CASE("a launch whose clip the player's plan does not hold yet starts "
          "where it would be once the plan comes",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-waiting");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  const ClipId clip = session.addSlotClip(track, scene, beats(4), beats(4));
  session.edit(
      SetProjectProperty{DefaultLaunchValue{LaunchQuantisation::None}});
  auto &player = session.player(track);
  const auto plan = player.published();
  REQUIRE(plan != nullptr);
  REQUIRE(plan->slots().size() == 1);

  session.start();
  AudioBuffer heard = session.engine.process(1'024);
  player.publish(changedPlan(*plan, false, sampleRate));
  session.engine.launchClip(session.project(), clip);
  append(heard, session.engine.process(9'216));
  CHECK(player.waitingSlotClip() == clip);
  CHECK(session.stateOf(track).playing == clip);
  const std::int64_t launch = frameOf(session.stateOf(track).launchedAt.ticks);
  CHECK(silent(heard.channels.at(0), 0, 10'240));
  // The plan that holds it: the clip goes on from where it would be.
  player.publish(plan);
  append(heard, session.engine.process(20'000));
  CHECK(!player.waitingSlotClip().assigned());
  CHECK(playsFile(heard.channels.at(0), 10'240 + fade,
                  session.second.channels.at(0), 10'240 - launch + fade,
                  10'000));
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("while the player takes no cues, the newest cue replaces those "
          "waiting once its queue is full",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-overflow");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  const ClipId clip = session.addSlotClip(track, scene, beats(4), beats(4));
  session.edit(
      SetProjectProperty{DefaultLaunchValue{LaunchQuantisation::None}});
  auto &player = session.player(track);
  const auto &cues = *internal::TracktionAccess::projection(session.engine)
                          .tracks()
                          .at(track)
                          .cues;
  const auto plan = player.published();
  REQUIRE(plan != nullptr);

  session.start();
  std::ignore = session.engine.process(512);
  // A plan for another rate: the player plays nothing and takes no cue.
  player.publish(changedPlan(*plan, true, 44'100.0));
  for (int count = 0; count < 12; ++count) {
    session.engine.launchClip(session.project(), clip);
    std::ignore = session.engine.process(512);
    session.engine.stopTrack(session.project(), track);
    std::ignore = session.engine.process(512);
  }
  CHECK(cues.cuesReplaced() > 0);
  // The scheduler's state is the session's own, whatever the player did:
  // the last word was a stop.
  CHECK(!session.stateOf(track).playing.has_value());
  CHECK(session.stateOf(track).suspended);
  // The player plays again: the cues waiting are all past, taken in order
  // at once, and the last was a stop. The player agrees with the session
  // and stays silent.
  player.publish(plan);
  const AudioBuffer resumed = session.engine.process(48'000);
  CHECK(player.activeVoices() == 0);
  CHECK(silent(resumed.channels.at(0), 0, 48'000));
  // A launch now plays at once (no launch quantisation), and is heard.
  session.engine.launchClip(session.project(), clip);
  const AudioBuffer launched = session.engine.process(4'096);
  CHECK(session.stateOf(track).playing == clip);
  CHECK(player.activeVoices() == 1);
  CHECK(!silent(launched.channels.at(0), 512, 4'096));
  // It loops on until told otherwise: nothing left over from the time the
  // player took no cues stops it later.
  const AudioBuffer later = session.engine.process(400'000);
  CHECK(session.stateOf(track).playing == clip);
  CHECK(player.activeVoices() == 1);
  CHECK(!silent(later.channels.at(0), 396'000, 400'000));
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("an audio track taken away and put back by an undo takes no "
          "request made before it came back",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-undo");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  const ClipId clip = session.addSlotClip(track, scene, beats(4), beats(4));
  session.start();
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(10'000);
  REQUIRE(session.stateOf(track).playing == clip);
  // Taken by the block that runs next, which the track's removal and the
  // undo that puts it back find under way.
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(512);
  REQUIRE(session.stateOf(track).queuedLaunch == clip);
  session.edit(RemoveTrack{.track = track});
  const auto undone = session.document.undo();
  REQUIRE(undone.has_value());
  session.engine.applyChanges(session.project(), undone.value_or(ChangeSet{}));
  const internal::LaneState taken = blockBeganBefore(session, track);
  CHECK(taken.queued == internal::LaneState::Queued::None);
  CHECK(!taken.playing.has_value());
  session.engine.stop();
  std::ignore = session.engine.process(512);
  session.engine.play(0);
  const AudioBuffer heard = session.engine.process(20'000);
  CHECK(silent(heard.channels.at(0), 0, 20'000));
  const TrackSession state = session.stateOf(track);
  CHECK(!state.playing.has_value());
  CHECK(!state.remembered.has_value());
}

TEST_CASE("a session cue plugin takes no request before it is prepared for a "
          "device and has its track's clips; it keeps two contents at most",
          "[projection][session][session-audio]") {
  namespace te = tracktion;
  AudioSession session("projection-session-audio-bare");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  const ClipId clip = session.addSlotClip(track, scene, beats(4), beats(4));
  auto &cues = *internal::TracktionAccess::projection(session.engine)
                    .tracks()
                    .at(track)
                    .cues;
  CHECK(cues.getName() == internal::SessionCuePlugin::getPluginName());
  CHECK(cues.getPluginType() == internal::SessionCuePlugin::xmlTypeName);
  CHECK(cues.getSelectableDescription() == cues.getName());
  const auto content = cues.published();
  REQUIRE(content != nullptr);
  REQUIRE(content->timings.size() == 1);
  CHECK(content->timings.front().clip == clip);
  for (int count = 0; count < 20; ++count) {
    cues.publish(content);
    cues.publish(std::make_shared<const internal::CueContent>(*content));
  }
  CHECK(cues.contentsKept() <= 2);
  cues.publish(content);

  // A playing block of 512 frames from frame 0.
  const auto block = [](internal::SessionCuePlugin &plugin) {
    juce::AudioBuffer<float> audio(2, 512);
    audio.clear();
    const te::PluginRenderContext context(
        &audio, juce::AudioChannelSet::stereo(), 0, 512, nullptr, 0.0,
        {te::TimePosition::fromSamples(0, sampleRate),
         te::TimePosition::fromSamples(512, sampleRate)},
        true, false, false, false);
    plugin.applyToBuffer(context);
  };
  const auto untouched = [](internal::SessionCuePlugin &plugin) {
    return plugin.lane().state() == internal::LaneState{};
  };

  // Made by hand and given requests of its own, for the track's player.
  internal::SessionControl control;
  auto &list =
      internal::TracktionAccess::edit(session.engine).getMasterPluginList();
  const auto plugin =
      list.insertPlugin(internal::SessionCuePlugin::create(), 0);
  auto *bare = dynamic_cast<internal::SessionCuePlugin *>(plugin.get());
  REQUIRE(bare != nullptr);
  CHECK(bare->published() == nullptr);
  bare->attach(control, track, session.player(track));
  const std::array posts{
      internal::SessionControl::Post{
          .track = track,
          .intent =
              {
                  .serial = 0,
                  .action = internal::LaneAction::Launch,
                  .clip = clip,
                  .gridTicks = 1,
                  .forNextStart = false,
              },
      },
  };
  REQUIRE(control.post(posts) == 1);
  control.beginBlock();
  // Never prepared: no rate to place its clips at.
  bare->publish(content);
  block(*bare);
  CHECK(untouched(*bare));
  // Prepared, but with no clips yet: a plugin made anew.
  plugin->deleteFromParent();
  const auto again = list.insertPlugin(internal::SessionCuePlugin::create(), 0);
  bare = dynamic_cast<internal::SessionCuePlugin *>(again.get());
  REQUIRE(bare != nullptr);
  bare->attach(control, track, session.player(track));
  // Posted anew: one made before it was attached is old to it.
  REQUIRE(control.post(posts) == 2);
  control.beginBlock();
  bare->initialise({
      .startTime = te::TimePosition(),
      .sampleRate = sampleRate,
      .blockSizeSamples = 512,
  });
  block(*bare);
  CHECK(untouched(*bare));
  // Given them, it takes the launch on this block and cues the player.
  bare->publish(content);
  block(*bare);
  CHECK(bare->lane().state().playing == clip);
  CHECK(bare->lane().state().seen == 2);
  CHECK(bare->cuesReplaced() == 0);
  again->deleteFromParent();
}

TEST_CASE("a slot clip whose loop is shorter than a sample loops as the "
          "session says, sounding the shortest loop the file has",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-tiny-loop");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  // The second file's first 6000 samples pinned to four beats: a sixteenth
  // of its own speed, played as repitch. A loop of five ticks from the
  // second beat covers half a sample, which rounds to none.
  Clip tiny = makeAudioClip(session.secondMedia, beat(0), beats(4));
  auto &audio = std::get<AudioContent>(tiny.content);
  audio.stretchMode = StretchMode::Repitch;
  audio.region = {.start = 0, .end = 6'000};
  audio.warp.markers = {
      {.sample = 0, .tick = beat(0)},
      {.sample = 6'000, .tick = beat(4)},
  };
  tiny.loop = {.enabled = true, .start = beat(1), .length = TickDuration{5}};
  const ClipId clip = session.add<ObjectKind::Clip>(
      AddClip{.container = session.slotOf(track, scene), .clip = tiny});
  session.edit(
      SetProjectProperty{DefaultLaunchValue{LaunchQuantisation::None}});
  session.start();
  session.engine.launchClip(session.project(), clip);
  // A beat of intro up to the loop, then the loop over and over, past
  // where the region would have run out (four beats): the session says the
  // clip plays, and the player goes on sounding it.
  const AudioBuffer heard = session.engine.process(6 * quarter);
  CHECK(session.stateOf(track).playing == clip);
  CHECK(session.player(track).activeVoices() == 1);
  CHECK(!silent(heard.channels.at(0), 5 * quarter, 6 * quarter));
  CHECK(session.assertions.count() == 0);
}

namespace {

/// A slot clip of `media`, looped over its four beats (the whole file).
ClipId loopedSlotClip(AudioSession &session, TrackId track, SceneId scene,
                      MediaId media, bool followTempo = true) {
  Clip clip = makeAudioClip(media, beat(0), beats(4));
  clip.loop = {.enabled = true, .start = TickPosition(), .length = beats(4)};
  std::get<AudioContent>(clip.content).followTempo = followTempo;
  return session.add<ObjectKind::Clip>(
      AddClip{.container = session.slotOf(track, scene), .clip = clip});
}

} // namespace

TEST_CASE("an audio clip launched while another plays replaces it on the "
          "boundary, and one launched while it plays starts again",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-replace");
  const SceneId first = session.addScene();
  const SceneId second = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  const ClipId a = loopedSlotClip(session, track, first, session.firstMedia);
  const ClipId b = loopedSlotClip(session, track, second, session.secondMedia);
  session.edit(
      SetProjectProperty{DefaultLaunchValue{LaunchQuantisation::Half}});
  session.start();
  session.engine.launchClip(session.project(), a);
  AudioBuffer heard = session.engine.process(30'000);
  session.engine.launchClip(session.project(), b);
  append(heard, session.engine.process(30'000));
  session.engine.launchClip(session.project(), b);
  append(heard, session.engine.process(40'000));
  CHECK(session.stateOf(track).launchedAt == TickPosition{4 * ticksPerQuarter});
  const auto &played = heard.channels.at(0);
  // A from frame 0; B from beat 2; B again from its start on beat 4.
  CHECK(playsFile(played, fade, session.first.channels.at(0), fade,
                  (2 * quarter) - (2 * fade)));
  CHECK(playsFile(played, (2 * quarter) + fade, session.second.channels.at(0),
                  fade, (2 * quarter) - (2 * fade)));
  CHECK(playsFile(played, bar + fade, session.second.channels.at(0), fade,
                  3'000));
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("starting the transport again starts the audio clip that played "
          "from its start",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-restart");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  const ClipId clip =
      loopedSlotClip(session, track, scene, session.secondMedia);
  session.start();
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(60'000);
  session.engine.stop();
  std::ignore = session.engine.process(512);
  REQUIRE(session.stateOf(track).remembered == clip);
  // Frame 50000 is tick 31500 exactly.
  session.engine.play(50'000);
  const AudioBuffer heard = session.engine.process(20'000);
  CHECK(playsFile(heard.channels.at(0), fade, session.second.channels.at(0),
                  fade, 10'000));
  CHECK(session.stateOf(track).launchedAt == TickPosition{31'500});
}

TEST_CASE("a change of tempo moves a queued audio launch with the music, and "
          "an audio clip that plays goes on through it",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-tempo");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  // At its own speed whatever the tempo: what is heard is the file, sample
  // for sample, wherever the playhead's frames go.
  const ClipId clip =
      loopedSlotClip(session, track, scene, session.secondMedia, false);
  session.edit(
      SetProjectProperty{DefaultLaunchValue{LaunchQuantisation::Bar1}});
  session.start();
  AudioBuffer heard = session.engine.process(30'000);
  session.engine.launchClip(session.project(), clip);
  append(heard, session.engine.process(30'000));
  // 150 beats per minute before the bar line: the playhead keeps its
  // musical place, and the launch its bar line, now on frame 76800.
  const auto faster = Tempo::fromHundredths(15'000);
  REQUIRE(faster.has_value());
  session.edit(SetProjectProperty{TempoValue{faster.value_or(Tempo{})}});
  append(heard, session.engine.process(1));
  const std::int64_t jumpedTo = session.engine.playhead().frame - 1;
  const std::int64_t launched = 60'000 + (76'800 - jumpedTo);
  append(heard, session.engine.process(40'000));
  // 100 beats per minute while it plays: it goes on.
  const auto slower = Tempo::fromHundredths(10'000);
  REQUIRE(slower.has_value());
  session.edit(SetProjectProperty{TempoValue{slower.value_or(Tempo{})}});
  append(heard, session.engine.process(20'000));
  const auto &played = heard.channels.at(0);
  const auto total = static_cast<std::int64_t>(played.size());
  CHECK(silent(played, 0, launched));
  CHECK(!silent(played, launched, launched + fade));
  CHECK(playsFile(played, launched + fade, session.second.channels.at(0), fade,
                  total - launched - fade));
  CHECK(session.stateOf(track).playing == clip);
  CHECK(session.stateOf(track).launchedAt == TickPosition{barTicks});
}

TEST_CASE("an audio clip that plays stops at once when it is deleted, or "
          "moved to another slot",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-delete");
  const SceneId first = session.addScene();
  const SceneId second = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  const ClipId clip =
      loopedSlotClip(session, track, first, session.secondMedia);
  session.edit(
      SetProjectProperty{DefaultLaunchValue{LaunchQuantisation::None}});
  session.start();
  session.engine.launchClip(session.project(), clip);
  AudioBuffer heard = session.engine.process(20'000);
  session.edit(RemoveClip{clip});
  append(heard, session.engine.process(10'000));
  CHECK(silent(heard.channels.at(0), 20'000 + fade, 30'000));
  CHECK(!session.stateOf(track).playing.has_value());

  // Put back, launched again, and moved to the other scene's slot.
  const auto undone = session.document.undo();
  REQUIRE(undone.has_value());
  session.engine.applyChanges(session.project(), undone.value_or(ChangeSet{}));
  session.engine.launchClip(session.project(), clip);
  heard = session.engine.process(20'000);
  REQUIRE(session.stateOf(track).playing == clip);
  REQUIRE(!silent(heard.channels.at(0), 10'000, 20'000));
  session.edit(MoveClip{
      .clip = clip,
      .container = session.slotOf(track, second),
      .position = TickPosition(),
  });
  append(heard, session.engine.process(10'000));
  CHECK(silent(heard.channels.at(0), 20'000 + fade, 30'000));
  CHECK(!session.stateOf(track).playing.has_value());
}

TEST_CASE("an audio clip that played, or is remembered, starts again at a "
          "new sample rate",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-rate");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  const ClipId clip =
      loopedSlotClip(session, track, scene, session.secondMedia);
  session.start();
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(20'000);
  // Playing when the device changes: it starts again with the transport.
  session.engine.openManualDevice({.sampleRate = 44'100.0, .blockSize = 512});
  session.engine.play(0);
  AudioBuffer heard = session.engine.process(10'000);
  CHECK(session.stateOf(track).playing == clip);
  CHECK(session.stateOf(track).launchedAt == TickPosition());
  CHECK(!silent(heard.channels.at(0), fade, 10'000));
  // Remembered when it changes back: the same, and at 48 kHz the file's
  // own samples.
  session.engine.stop();
  std::ignore = session.engine.process(512);
  REQUIRE(session.stateOf(track).remembered == clip);
  session.engine.openManualDevice({.sampleRate = sampleRate, .blockSize = 512});
  session.engine.play(0);
  heard = session.engine.process(10'000);
  CHECK(playsFile(heard.channels.at(0), fade, session.second.channels.at(0),
                  fade, 5'000));
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("a render started while a system device plays leaves the session "
          "playing on the device until the device is detached",
          "[projection][session][session-audio]") {
  AudioSession session("projection-session-audio-render-live");
  const SceneId scene = session.addScene();
  const TrackId track = session.addTrack(TrackKind::Audio);
  session.addClip(track, makeAudioClip(session.firstMedia, beat(0), beats(4)));
  const ClipId clip =
      loopedSlotClip(session, track, scene, session.secondMedia);
  session.edit(
      SetProjectProperty{DefaultLaunchValue{LaunchQuantisation::None}});
  // The device runs one more block when it is told to stop, as one whose
  // thread is in a block then does.
  FakeSoundSystem sound(
      {{.name = "Speakers", .id = "default", .blockOnStop = 512}});
  sound.install(session.engine);
  REQUIRE(session.engine
              .openSystemDevice({
                  .name = {},
                  .format =
                      {
                          .sampleRate = sampleRate,
                          .blockSize = 512,
                      },
              })
              .has_value());
  session.engine.play(0);
  session.engine.launchClip(session.project(), clip);
  const AudioBuffer before = sound.run(std::int64_t{40} * 512);
  REQUIRE(session.stateOf(track).launchedAt == TickPosition());
  REQUIRE(playsFile(before.channels.at(0), fade, session.second.channels.at(0),
                    fade, (std::int64_t{40} * 512) - fade));

  std::ignore = session.engine.renderOffline({
      .format = {.sampleRate = sampleRate, .blockSize = 512},
      .startFrame = 0,
      .frameCount = 1'000,
  });
  // The block the device ran while the render took it away is the slot
  // clip's, not the arrangement's.
  const AudioBuffer last = sound.lastBlockBeforeStop();
  REQUIRE(last.channels.size() == 2);
  CHECK(playsFile(last.channels.at(0), 0, session.second.channels.at(0),
                  std::int64_t{40} * 512, 512));

  // Back on the device, the session is the device's again: started anew,
  // the clip that played plays from its start.
  std::ignore = sound.run(512);
  session.engine.play(0);
  const AudioBuffer after = sound.run(std::int64_t{10} * 512);
  CHECK(playsFile(after.channels.at(0), fade, session.second.channels.at(0),
                  fade, (std::int64_t{10} * 512) - fade));
  CHECK(session.assertions.count() == 0);
}
