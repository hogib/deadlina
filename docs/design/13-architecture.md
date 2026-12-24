# 13 Architecture

Status: **draft**. This doc is stack-dependent. Decided by the project owner on 2026-11-13: C++23,
CMake, Tracktion Engine on JUCE as a runtime playback engine, Qt 6 Quick for the interface, and
LINA owning its own document. Everything else here is *proposed* unless marked decided.

Evidence referred to below comes from throwaway spikes and a source-level fit check of docs 03 to
10 against Tracktion Engine v3.2.0. The spikes were deleted once their measurements were recorded;
the sources of the two C++ spikes remain in git history at commit `389c082` under `spike/`.

Engine version, decided 2026-11-13: Tracktion Engine release tag v3.2.0, which pins JUCE 8.0.6.
This is what every spike and the fit check used. Its `develop` branch (JUCE 9, unreleased) is not
used; LINA moves when a new release is tagged.

## The central idea

LINA's document is its own data structure. The playback engine is given a projection of it and is
never the source of truth.

```
gesture ──► command ──► document model ──► change set ──┬──► interface (redraw what changed)
                         (exact, undoable)              └──► projection ──► Tracktion edit ──► audio
                                                                               │
engine state (playhead, slot states, meters) ◄─────────────────────────────────┘
        read by the interface every frame; never written into the document
```

Why (decided 2026-11-13): the engine stores positions as floating-point seconds and beats, has
its own file format with user names and timestamps, and gives notes no stored identity. Docs 04
and 10 require the opposite.

## Libraries and their dependencies

Each is a separate CMake target. An arrow means "may include headers of".

```
lina_app ──► lina_ui ──► lina_bridge ──► lina_engine ──► lina_model
                │             │                              ▲
                ├─────────────┴──────────────► lina_format ──┤
                └────────────► lina_media ──► lina_format ───┘
```

| Library | Contains | May use | Must not use |
|---|---|---|---|
| `lina_model` | Document types, exact musical time, identities, commands, undo, change sets | C++23 standard library | Qt, JUCE, Tracktion |
| `lina_format` | Reading and writing the project document, migrations (doc 16) | `lina_model`, a JSON parser | Qt, JUCE, Tracktion |
| `lina_media` | Importing audio files (decoding, sample-rate conversion), waveform overviews and tempo estimates, run on a worker; adding an imported file to the document by command | `lina_model`, `lina_format`, Tracktion and JUCE linked privately (their decoders, the bundled libsamplerate and SoundTouch's tempo detector) | Qt; Tracktion or JUCE types in its public headers |
| `lina_engine` | Projection into a Tracktion edit, transport and launch control, recording, rendering, plugin hosting, engine-state snapshots | `lina_model`, Tracktion, JUCE | Qt |
| `lina_bridge` | Event-loop integration; the interface's view of the engine (`Playback`, `EnginePlayback`) | `lina_model`, `lina_engine`'s public headers, Qt | Tracktion or JUCE types in any header QML can see |
| `lina_ui` | QObject controllers and list models over the document (commands, the document and its files, transport, workspace, appearance), QML and custom scene-graph items | `lina_bridge`, `lina_model`, `lina_format`, Qt Quick | Tracktion, JUCE |
| `lina_app` | `main`, command line, start-up | all | |

- The build enforces the "must not use" column: `lina_model` and `lina_format` have no Qt or
  JUCE include paths, so a stray include is a compile error. The Qt Quick spike built its model
  this way without friction.
- `lina_engine`'s public headers expose LINA types only. Tracktion and JUCE types stay in its
  source files.
- The one place where Qt and JUCE meet in a single file is the event-loop integration in
  `lina_bridge`.

## Processes

1. **The application.** One process holds the document, the engine and the interface.
2. **Plugin scanner.** The same executable started with `--lina-plugin-scan`, one VST3 bundle or
   one LV2 plugin per child, so that a plugin crashing or hanging while examined is recorded as
   failed (doc 09). The scanner is LINA's own, built on JUCE's plugin formats; Tracktion's
   mechanism has no time limit and scans LV2 in process (doc 15, "Scanning").
3. Later: plugin host processes, for isolation of running plugins (doc 15).

## Threads

| Thread | Does | Rules |
|---|---|---|
| Main | Qt event loop, which also serves as JUCE's message thread. All document mutation, all Tracktion edit mutation, QML | Nothing here may block for more than a few milliseconds |
| Qt render | Scene-graph rendering. Reads item state during the sync phase while the main thread is blocked | Never touches the engine |
| Audio (several) | The sound device's own thread, which runs Tracktion's node graph, and Tracktion's helper threads: playback, plugins, launch timing | No allocation, locks, I/O or logging (`CLAUDE.md`); never touches the document |
| Workers | Imports, waveform overviews, tempo detection, file copying and hashing, writing saves and recovery copies; loading the pages of mapped audio files before playback reads them | Deliver results to the main thread; never mutate the document themselves |
| Recording writer | Writes incoming audio to disk | Tracktion's own |

- **One event loop.** Qt owns it. JUCE's file descriptors are watched with Qt socket notifiers,
  as the first spike did (154 lines, microsecond overhead) and as Zrythm does. This relies on a
  JUCE header marked internal and must be re-checked on every JUCE upgrade.
- **The document is main-thread only.** Custom items read it during the scene-graph sync phase,
  when the main thread is blocked, so no lock is needed. The engine never reads the document; it
  sees only its projection.
- **Known hazard:** code in JUCE or a plugin that runs its own nested event loop (a blocking
  dialog) starves Qt for as long as it is up. Not yet exercised.

## The document model (`lina_model`)

1. **Musical time** is a 64-bit integer count of ticks, 15,120 per quarter note. That number
   divides evenly by 16, 20, 24 and 28, which covers straight, quintuplet, triplet and septuplet
   subdivisions down to 1/64 notes (doc 04). Decided 2026-11-13.
2. **Identities** are 64-bit integers taken from a counter stored in the document, never reused
   and never random, so tests and saves are deterministic (doc 10).
3. **Commands** are plain values (`MoveClip`, `SetProjectProperty` with a tempo, ...). `apply` is the only way to change
   the document. Each command yields its inverse; undo applies inverses. One user gesture is one
   transaction of one or more commands (doc 12). Decided 2026-11-13: undo by inverse commands,
   not by keeping earlier versions of the document. Tests check, for generated command
   sequences, that applying a command and then its inverse restores the document exactly.
4. **Rules of the model are enforced in `apply`:** clips on a track never overlap, same-pitch
   notes never overlap, every track has one slot per scene (docs 03, 06, 08). The engine is
   never relied on for these.
5. **Change sets.** Applying a command returns a description of what changed (which objects,
   which properties). Both the interface and the projection consume it. The Qt Quick spike used
   a single coarse "document changed" signal and rebuilt everything visible; that is the thing
   to do better. The contract a consumer must follow (what a merged change set does and does
   not list) is written out in the header that defines it.
6. **Restoring is internal.** The commands that put a removed object back under its old
   identity exist only as inverses inside the document. No caller can issue one, so an identity
   can never come back as a different kind of object.
7. **A document always passes validation.** The same rule functions serve the commands and the
   whole-document check that the file loader uses, including range checks on every enumeration
   and the rule that every position plus length stays within 2^53 ticks, so that every stored
   time converts to floating point exactly.
8. A refused command leaves the document unchanged and names the object the caller addressed.
   An inverse that is refused is a defect in the library, and the process aborts.

## The projection (`lina_engine`)

1. Holds a map from LINA identities to Tracktion objects and updates the edit incrementally from
   change sets.
2. Converts ticks to the engine's beats and seconds on the way in. Nothing is converted back
   (doc 04).
3. **Test oracle:** an edit built incrementally through any sequence of commands must equal an
   edit built from scratch from the resulting document. This is checked in tests for randomly
   generated command sequences.
4. Tracktion's own undo manager and file saving are not used.
5. Policies the engine leaves to the application live here. LINA plays and launches every clip
   itself, MIDI and audio (decided 2026-12-06; "The projection as built", 3, 6 and 10), and
   Tracktion's launch handles are not used: one clip per track, scene launch with empty slots
   stopping, "stop all", the relaunch set, launch boundaries computed in ticks, rounding record
   length to quantisation, return-track and send bookkeeping, exclusive solo.
6. **What flows back, and how:**
   - *Engine state* (playhead, slot states, meters, dropout count, total compensated delay) is
     published as snapshots and atomics that the interface polls once per frame.
   - *Engine-produced data* (plugin state, finished recordings, detected tempos) reaches the
     document only as commands issued on the main thread.

## Engine bring-up (`lina_engine`, `lina_bridge`)

Built 2026-11-19, ahead of the projection.

1. **No device, driven by hand.** Tests open a manual device and ask for a number of frames.
   The engine runs Tracktion's playback graph on the calling thread and returns the audio. The
   output is bit-identical across block sizes, across one and several audio threads, and
   between two engines in one process.
2. **An offline render is playback.** A render of a range is defined as exactly what playback
   started at the first frame of that range produces, with plugins freshly initialised and no
   pre-roll; both run the same code. Tracktion's own renderer is not used: it sleeps on the wall
   clock, and its pre-roll makes a partial render differ from playback. A render started in the
   middle of a project is therefore not a slice of a render of the whole. A sound device of the
   system that is open during a render is detached for its length, playing silence, and
   attached again afterwards, stopped; the render's samples do not depend on what was open.
3. **Files are replaced safely.** A render to a file is written under a temporary name next to
   the target, checked, and renamed over it. A failure leaves an existing file untouched.
4. **Changing the edit while playing.** After the edit is changed, one call rebuilds the
   playback graph at once and playback continues; sounding notes and plugin state carry across.
   Tracktion's own route for this runs off a timer and is not used. Edits of notes, of clips
   (MIDI or audio, in the arrangement or in slots), of scenes and of the mixer, and launching,
   rebuild nothing ("The projection as built", 1, 3, 6 and 10).
5. **Errors.** Mistakes by the caller (wrong thread, no device, bad format or range) throw.
   Failures of the outside world (files, a sound device that cannot be opened) are returned as
   values.
6. **Event loop.** The bridge registers JUCE's file descriptors with Qt's event loop, so one
   loop serves both. File descriptors registered from other threads are tolerated, not
   supported.
7. **Known departures from the docs.** The own render path and the wait below were accepted
   on 2026-11-21.
   - Creating Tracktion's playback context waits about 0.2 seconds of wall-clock time when the
     device is driven by hand. It is created once per engine, so each engine test pays it once.
     With a sound device of the system the context is made, and the wait paid, at the first
     open, before the device runs (item 8).
     Tracktion has a similar wait of up to 0.1 seconds when launched clips are stopped and when
     a recording is prepared.
   - Edits built by hand in tests, without the projection, still get Tracktion's own note
     timing: every note ends 0.0001 seconds early.
8. **A sound device of the system.** Built 2026-12-06. The engine lists the machine's output
   devices, opens one at the nearest sample rate and block size it offers (a tie goes to the
   larger) and reports what it obtained. At most one device is open: opening the system
   device or the manual one closes the other. Tracktion sees the same hosted device for both
   kinds; the system device hands each block to it exactly as `process()` does, so for the
   same edit and the same blocks the two produce the same samples, bit for bit. The device
   choice is never written to Tracktion's settings file.
   - **Which device is the default.** On Linux the devices are JUCE's ALSA PCM devices. The
     default is ALSA's `default` PCM, failing that `pipewire`, then `pulse`: each goes through
     the sound server and shares the card with other applications (doc 11). No other device is
     taken for the default, so a machine may have none, and opening the default then fails.
     JUCE's own default is not used: its list shows descriptions only, falls back to the first
     entry when `default` is missing, and on the reference machine `sysdefault`, which goes
     straight to the card, is described as "Default Audio Device". LINA therefore reads ALSA's
     name hints itself (libasound, approved 2026-12-06) to find the description of `default`.
   - **Order of opening.** The playback context is made before the device's thread is
     attached. Tracktion v3.2.0 has a race in its hosted MIDI input: the device thread walks
     the list of input instances under one lock while making a playback context adds to it
     under another (doc 14, "Known third-party issues").
   - **Failure.** A device that reports an error, or stops by itself, is marked failed: its
     blocks go on, it plays silence and `isPlaying()` is false. JUCE's ALSA device never
     reports either; when a read or write fails its thread just ends, so a device that stops
     delivering blocks is what the bridge watches for (interface item 4). Recovery is not built
     (doc 11, "Working with the Linux audio system", rule 2).
   - **Blocking.** JUCE's ALSA `open()` waits up to about 5 seconds for the first callback of
     a device that does not start, on the main thread.
9. **Playhead.** After every block the device's thread reads Tracktion's own play head and
   publishes the frame, the frames processed since the run started and a block count through
   a sequence lock of LINA's own. The message thread reads it as often as once per interface
   frame; the device's thread reads the run that `play()` requests with a single try and takes
   a torn read as "not yet", so it never waits for the message thread. Two positions are
   given: the frame processed, and the frame heard, which is that less the output latency the
   device reports (never earlier than the start of the run). The device reports only its own
   buffers, not what PipeWire adds. After a tempo change the position is Tracktion's, which
   keeps its musical place.

## The projection as built

Built 2026-11-22; audio clips by LINA's own player and the session added 2026-12-07. Scope so far:
tempo, tracks, clips in the arrangement and in session slots (MIDI clips played by LINA's own
sequencer, audio clips by its own audio player), launching, scenes, stop and back to arrangement,
volume, pan, mute, solo, sends and returns, and devices: hosted VST3 and LV2 plugins since
2026-12-24 (item 11). The time signature is not projected: nothing in the engine needs it, so
Tracktion's stays at 4/4 and hosted plugins that read the host's bar position see 4/4. Not projected
yet: automation, controller data, the loop range and start marker, arm, monitoring and inputs.
Change sets that touch those are ignored safely.

1. **One entry point.** The application hands the engine a whole project once, and after that
   each change set together with the document after the change. While a device is open the
   engine rebuilds its playback graph itself, at most once per call, and only when the change
   touches what Tracktion plays (tracks, devices, sends, tempo); nothing is left
   for Tracktion's timer, also after `play()`. Tracktion asks for one more rebuild whenever a
   new graph registers its live-MIDI node on a track with no listeners; the projection keeps a
   listener of its own that does nothing on every track, so that request never comes. This
   relies on Tracktion's `AudioTrack::addListener` and must be rechecked on any upgrade.
2. **Time.** Ticks become beats, seconds and frames in one place, with 128-bit integer
   arithmetic and rounding to the nearest frame. A beat is always a quarter note.
3. **LINA plays MIDI clips itself.** MIDI clips do not become Tracktion clips. A sequencer
   plugin of LINA's own sits first on every MIDI track. On the main thread each edit builds an
   immutable sequence of the track's note events, computed from the document's ticks, and
   publishes it through one atomic pointer; the audio thread picks it up at the start of its
   next block and marks the one it uses, and the main thread frees every older sequence except
   the marked one, so at most two are kept. Every buffer is owned on the main thread. The audio
   thread does not allocate, lock or free. Notes start and end on the
   exact frame. A note-off is handed over 1/8 of a frame into its frame and a note-on 3/8, so
   that where one clip ends and the next begins on the same pitch the off always sorts before
   the on.
4. **What sounds across starts and edits.** The sequencer keeps its own record of the notes it
   started. When playback starts inside a note, the note starts on the first frame played
   (doc 08, rule 3). After an edit, a jump or a tempo change it ends the notes the new content
   no longer holds under the playhead and starts none (doc 08, rule 9); held notes run on to
   their new end. A block whose messages would not fit the room reserved for it is not sent:
   the instrument gets "all notes off" instead and the block is counted; tests and benches
   check that this never happens. Tracktion's MIDI arrays cannot be reserved in advance, so the
   sequencer swaps buffers of its own, made on the main thread, into them. Memory: about 147 KB
   per MIDI track while it is in a playback graph. It does not yet tell clip notes from live
   notes (no live input exists before recording is built).
5. **Mixer.** Gain is 10^(dB/20), exactly zero at silence. Pan is a constant-power balance with
   unity gain at centre (+3.01 dB hard to one side). Both are applied by a plugin of LINA's
   own with a 5 millisecond ramp counted in frames; Tracktion's volume and pan plugin is not
   used. Sends are after the fader.
6. **LINA plays audio clips itself.** Decided 2026-12-06: Tracktion's clip launcher plays the
   arrangement and the slot together for up to about 100 ms when a slot clip takes over, adds
   fades of its own, keeps its own timing and cannot repitch. Audio clips do not become
   Tracktion clips. An audio player plugin of LINA's own sits on every audio track, first but
   for the session's cue plugin (item 10). On
   the main thread each edit makes an immutable plan of every clip the track holds, in the
   arrangement and in its slots, worked out from the document's ticks, and publishes it as the
   sequencer publishes its sequences (item 3). The audio thread plays each clip with a voice of
   its own, at most six at once from a fixed array.
   - Speed: a clip that follows the tempo is read at a constant rate worked out from its warp
     map and the project tempo. At a rate of exactly one with no transposition the file's
     samples are played bit for bit. Repitch, and files at another rate than the device, go
     through LINA's own windowed-sinc resampler, which keeps no state, so the output does not
     depend on the block size. Stretch mode goes through SoundTouch's time-domain stretcher,
     called directly; transposition moves the pitch with LINA's resampler after it (doc 07).
     Each track whose plan stretches gets two stretchers, made on the main thread with
     buffers large enough for any speed from 1/8 to 8 (0.27 MB each at 48 kHz), in
     microseconds.
   - Edges and joins: 2 ms fades at every clip edge, a 4 ms equal-power crossfade at loop
     joins that are not clean (docs 06 and 07). An edit of a playing clip crossfades over the
     edge fade; a change of tempo or gain does not restart it.
   - Files: uncompressed WAV and AIFF, mapped into memory on the main thread when a clip first
     uses them, so a render never holds silence for a file that is not ready; import converts
     every other format (doc 07). A worker then reads one frame on every page so the system has
     loaded them before playback reads them. A file's own sample rate wins over the one the
     document states. The engine reports missing, unreadable, unsupported and mismatched files,
     and clips cut short by the limit of 250,000 notes after loop unrolling.
7. **Failure.** If an update fails part-way, the edit is rebuilt from the project and the
   error is raised again. If the rebuild fails too, no project is loaded.
8. **Limits of the engine.**
   - Tracktion's timeline ends at 48 hours. Clips that start at or behind 47.5 hours do not
     play. The document allows far more.
   - Every edit that changes Tracktion's graph makes it rebuild the whole graph. Measured in an
     optimised build on doc 11's large project (256 tracks, about 519,000 notes, 2,508 audio
     clips), main thread, medians: a note or MIDI clip edit 0.03 to 0.15 ms (worst 0.18 ms),
     an audio clip move 0.03 ms, a fader or mute 0.01 ms, the time signature nothing, all
     without a rebuild; a tempo change 55 ms (worst 72 ms) with one rebuild. With every audio
     clip stretched, the tempo change that makes the stretchers costs 62 ms and `play()` after
     a run 31 ms. A scene launch that switches 192 tracks costs 0.01 ms on the main thread and
     rebuilds nothing; a block of 512 frames then takes 3.1 ms (median) on one thread, against
     2.1 ms for the arrangement. Before LINA played MIDI itself every note edit cost about
     340 ms, and before it played audio an audio clip move cost 66 ms.
   - With a real device, Tracktion can hand a rebuilt graph to the audio thread a block before
     the new MIDI sequences are published. After a tempo change one block can then play new
     audio against old MIDI; the sequencer reconciles on the next block and no note sticks.
   - Stretching swings the material around its place: within about ±15 ms from 0.75 times
     the source speed upward, up to about 60 ms either way at half speed (doc 07, "How the
     speed change is done", 4).
   - An audio file the system has paged out under memory pressure is read back on the audio
     thread, as with any player that maps its files.
9. **Test oracle.** Four kinds of generated sequences: structure compared as text after every
   step; rendered audio compared bit for bit; one case with mismatched sample rates; and edits
   applied while playing. Both sides of the oracle share the projection's code, so it cannot
   see a wrong idea they share; sweeps against formulas written in the tests cover that.
10. **The session.** A MIDI clip in a slot is worked out on the main thread as a pattern in
    ticks from its launch and handed to the track's sequencer with its sequence; an audio clip
    in a slot is in the audio player's plan (item 6). Each track's scheduler runs on the audio
    thread: in the sequencer on a MIDI track, and in a cue plugin of LINA's own just before the
    audio player on an audio track, which tells the player what to play by cueing it. Requests
    (launch, scene, stop, stop all, back to arrangement) are posted by the main thread as one
    immutable table of every track's latest request, published through an atomic pointer and
    taken by the device's thread at the start of each block, so a scene lands on the same
    boundary on every track. Boundaries are kept in ticks and placed on frames anew every block,
    so a tempo change moves them with the music. Each track's slot states come back through a
    sequence lock the main thread reads as often as once per interface frame. Renders and
    exports ignore the session (doc 06, "Export", 2). A track made after a request was posted
    (an undo, a project set anew) never takes it. While stopped, the silent output runs one
    block after a stop so that the slot states show it; otherwise nothing runs while stopped.
11. **Hosted plugins.** Built 2026-12-24 (doc 15). The application hands the engine the plugin
    catalog from the scan cache, and later from each scan, and a state loader that reads state
    files from the project folder. One device binding in the registry makes every hosted device:
    a LINA subclass of Tracktion's external plugin that hands the device's parameter values over
    again after every initialisation. A device whose plugin is not in the catalog is a
    placeholder that passes audio through and keeps its stored state; when a catalog arrives
    that has its plugin, it is rebuilt in place and the edit's undo history is cleared. Stored
    state is handed to a plugin only when its bytes differ from what the plugin last gave or was
    given. Each instance carries a change watch: an atomic count the plugin raises from any
    thread, compared with the counts LINA caused, so the main thread can tell the plugin's own
    changes from LINA's. The engine reports per device whether its plugin is missing, did not
    load, or did not take its stored state, and gives the parameter list for a generic panel.
    Editor windows are JUCE windows behind a seam the tests replace. The engine's property
    storage refuses Tracktion's known-plugin list, so no second, stale copy of the catalog is
    kept. The application polls for plugin state changes every 100 ms (doc 15, "Plugin state").

## The interface (`lina_ui`, `lina_bridge`)

1. Heavy views are custom scene-graph items that hold retained geometry and move it with
   transforms. Measured in the Qt Quick spike with 10,000 clips on screen: 0.14 ms per frame
   when only the playhead moves, about 7.6 ms on the worst frames (zooming with everything
   visible).
2. Content is built in tiles per track and time range. The spike built one large block and
   measured a 24.7 ms hitch when scrolling out of it.
3. One QML item per document object is forbidden. The spike measured over 100 ms per zoom frame
   that way.
4. Waveforms are built from cached peak data and their geometry is kept between frames.
5. Meters and the playhead are drawn from polled engine state, never through item models or
   per-buffer signals.
6. List models for chrome (track headers, device chains, browser) are thin adapters over the
   document and its change sets.

### The shell as built

Built 2026-11-23: main window, session and arrangement panes (placeholders until their views
are built), focus, the command registry and command list, undo and redo naming, the transport
bar, the help area, notices and questions, light and dark.

1. **One owner of the document.** A document controller owns it; every edit is a command or a
   gesture (a drag that becomes one undo step). Each change set goes to the engine first and
   then to the interface's models. If the engine throws, the notice says so and the edit
   stands.
2. **Commands.** Every user action is registered once, with an identifier, a translated name, a
   one-sentence description, shortcuts and an action. Menus, buttons, the command list and the
   help area all read the registry. Shortcuts are dispatched through it; text fields keep the
   keys they type and edit with. Commands pause while a question is open.
3. **The engine through an interface.** The interface sees the engine only through `Playback`
   in `lina_bridge`, so tests replace it with a fake. Output goes to a sound device of the
   system. Only when none can be opened does the fallback run: the engine's own device driven
   by hand, in real time from a timer on the main thread, with its audio discarded.
4. **Playhead.** The bridge reads the engine's playhead (engine bring-up, item 9) and converts
   the frame heard to ticks at the current tempo; the interface polls it once per frame, only
   while playing.
5. **Losing the output.** While playing, the bridge stops the engine itself when the device
   reports a failure or has run no block for one second, and the interface shows one notice,
   "Playback stopped because …", per loss.
6. **Leaving or saving during a drag** first ends the drag as it stands. Escape cancels it.

## Start-up and shutdown

1. Start the Qt application, create JUCE on the main thread, install the event-loop bridge,
   create the engine, then load QML with the window hidden. Open the audio output (skipped with
   `--no-audio`): the system's default device at 48 kHz with blocks of 256 frames (doc 11's
   reference figures), or, if that fails, the silent fallback with a notice that says why. Open
   the project named on the command line, then show the window. The plugin catalog is read from
   the scan cache before the project opens; a scan then runs on a thread of its own and hands
   its result to the main thread.
2. Shutdown closes the audio output, closes plugin windows, destroys QML, then the interface's
   controllers, the engine, the event-loop bridge and JUCE, and finally Qt.

## Open questions

1. How a recovery copy is taken without stalling the main thread on a large project.
2. Editing while playing misses doc 11's response targets on a large project, because
   Tracktion rebuilds its whole graph per edit ("The projection as built", 8). Decided
   2026-11-22: LINA plays MIDI clips itself, through a sequencer of its own on every MIDI
   track, and Tracktion keeps audio clips, the mixer and plugins. Built the same day ("The
   projection as built", 3, 4 and 8): a note or MIDI clip edit costs under 0.2 ms and rebuilds
   nothing. Decided 2026-12-06 and built 2026-12-07: LINA plays audio clips too ("The
   projection as built", 6), so an audio clip edit costs about 0.03 ms and rebuilds nothing.
   A tempo change still rebuilds Tracktion's graph (about 55 ms at that size). Every clip is
   launched by LINA, not through Tracktion's launch handles.
3. The model finds objects by scanning and has no index by identity. Its cost on the large
   project of doc 11 is unmeasured.
4. Undo history has no depth limit, and each removal keeps a full copy of what it removed.
5. As built, saving, loading and taking the project lock run on the main thread, where the
   threads table gives them to workers, and the silent output runs Tracktion's graph from a
   10 ms timer on the main thread. Both are to move before a large project is opened in the
   application. (The calls that open a sound device of the system and report the playhead,
   asked for here earlier, were built on 2026-12-06: engine bring-up, items 8 and 9.)
