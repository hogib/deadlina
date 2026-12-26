# 13 Architecture

Status: **draft**. Stack-dependent. Adopted: C++23, CMake, Tracktion Engine on JUCE as a runtime
playback engine, Qt 6 Quick for the interface, and LINA owning its own document. Everything else
here is *proposed* unless marked adopted.

Evidence referred to below comes from throwaway spikes and a source-level fit check of docs 03 to
10 against Tracktion Engine v3.2.0. The spikes were deleted once their measurements were recorded;
the sources of the two C++ spikes remain in git history at commit `389c082` under `spike/`.

Engine version (adopted): Tracktion Engine release tag v3.2.0, which pins JUCE 8.0.6.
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

Why (adopted): the engine stores positions as floating-point seconds and beats, has
its own file format with user names and timestamps, and gives notes no stored identity. Docs 04
and 10 require the opposite.

## Libraries and their dependencies

Each is a separate CMake target. An arrow means "may include headers of".

```
lina_app ──► lina_ui ──► lina_bridge ──► lina_engine ──► lina_model
                │             │                              ▲
                ├─────────────┴──────────────► lina_format ──┤
                └────────────► lina_media ──► lina_format ───┘

lina_engine ──► lina_dsp
```

| Library | Contains | May use | Must not use |
|---|---|---|---|
| `lina_model` | Document types, exact musical time, identities, commands, undo, change sets, commands composed for callers (`clearRange`) | C++23 standard library | Qt, JUCE, Tracktion |
| `lina_format` | Reading and writing the project document, migrations (doc 16) | `lina_model`, a JSON parser | Qt, JUCE, Tracktion |
| `lina_dsp` | The sound of LINA's own devices (doc 17): what a device is, its parameters with their ranges and text, the runner that every device is hosted by, the level and pan laws | C++23 standard library | Qt, JUCE, Tracktion, every other library of LINA |
| `lina_media` | Importing audio files (decoding, sample-rate conversion), waveform overviews and tempo estimates, run on a worker; adding an imported file or a finished recording to the document by command; writing the audio file of an export (`ExportFile`) | `lina_model`, `lina_format`, Tracktion and JUCE linked privately (their decoders and encoders, the bundled libsamplerate and SoundTouch's tempo detector) | Qt; Tracktion or JUCE types in its public headers |
| `lina_engine` | Projection into a Tracktion edit, transport and launch control, recording, rendering, plugin hosting, running LINA's own devices, engine-state snapshots | `lina_model`, `lina_dsp` (linked privately), Tracktion, JUCE | Qt |
| `lina_bridge` | Event-loop integration; the interface's view of the engine (`Playback`, `EnginePlayback`) | `lina_model`, `lina_engine`'s public headers, Qt | Tracktion or JUCE types in any header QML can see |
| `lina_ui` | QObject controllers and list models over the document (commands, the document and its files, transport, workspace, appearance, automation, export), the application's preferences, QML and custom scene-graph items; the commands that keep clips and notes from overlapping when an edit places them | `lina_bridge`, `lina_model`, `lina_format`, `lina_media`'s public headers (waveform overviews, export files), Qt Quick | Tracktion, JUCE |
| `lina_app` | `main`, command line, start-up, running plugin scans | all | |

- The build enforces the "must not use" column: `lina_model`, `lina_format` and `lina_dsp` have no
  Qt or JUCE include paths, so a stray include is a compile error. The Qt Quick spike built its
  model this way without friction.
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
| Main | Qt event loop, which also serves as JUCE's message thread. All document mutation, all Tracktion edit mutation, QML, rendering an export in slices | Nothing here may block for more than a few milliseconds; a slice of an export takes about 10 ms ("The views as built", 17) |
| Qt render | Scene-graph rendering. Reads item state during the sync phase while the main thread is blocked | Never touches the engine |
| Audio (several) | The sound device's own thread, which runs Tracktion's node graph, and Tracktion's helper threads: playback, plugins, launch timing | No allocation, locks, I/O or logging (`CLAUDE.md`); never touches the document |
| Workers | Imports, waveform overviews, tempo detection, file copying and hashing, writing saves and recovery copies, making an exported file safe on the disk; loading the pages of mapped audio files before playback reads them | Deliver results to the main thread; never mutate the document themselves |
| Plugin scan | Runs one scan at a time: starts the child processes and waits for them (doc 15, "Scanning") | Reports progress and the result to the main thread through Qt's event loop. Cancelling, or closing LINA, kills the child under way |
| Recording writer | Empties the recording rings of armed tracks every 20 ms; writes audio takes to disk and turns MIDI takes into notes | LINA's own (adopted), made with the first armed track and asleep while nothing is armed or under way. A short lock guards its bookkeeping and another its disk work, so the main thread never waits for the disk; the audio thread takes neither ("The projection as built", 12) |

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
   subdivisions down to 1/64 notes (doc 04). Adopted.
2. **Identities** are 64-bit integers taken from a counter stored in the document, never reused
   and never random, so tests and saves are deterministic (doc 10).
3. **Commands** are plain values (`MoveClip`, `SetProjectProperty` with a tempo, ...). `apply` is
   the only way to change the document. Each command yields its inverse; undo applies inverses. One
   user gesture is one transaction of one or more commands (doc 12). Adopted: undo by inverse
   commands, not by keeping earlier versions of the document. Tests check, for generated command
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
   itself, MIDI and audio (adopted; "The projection as built", 3, 6 and 10), and Tracktion's launch
   handles are not used: one clip per track, scene launch with empty slots stopping, "stop all", the
   relaunch set, launch boundaries computed in ticks, rounding record length to quantisation,
   return-track and send bookkeeping, what solo silences.
6. **What flows back, and how:**
   - *Engine state* (playhead, slot states, meters, dropout count, total compensated delay) is
     published as snapshots and atomics that the interface polls once per frame.
   - *Engine-produced data* (plugin state, finished recordings, detected tempos) reaches the
     document only as commands issued on the main thread.

## Engine bring-up (`lina_engine`, `lina_bridge`)

Built ahead of the projection.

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
   - *In pieces.* `Engine::startRender()` gives an object that renders the next frames on every
     call, for an export that returns to the event loop in between. It plays what a render of the
     range plays, but leaves out what the graph delays everything by, so its first frame is the
     sound of the start frame. While it lives, opening or closing a device, playing, `process()`
     and other renders throw.
   - *No search for MIDI devices.* Tracktion looks for them by a timer and stops the transport for
     what it finds, which would silence such a render. The engine switches the search off through
     Tracktion's public setting. A render whose transport has stopped all the same throws, so that
     no file has a hole in it.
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
7. **Known departures from the docs.** The own render path and the wait below are accepted.
   - Creating Tracktion's playback context waits about 0.2 seconds of wall-clock time when the
     device is driven by hand. It is created once per engine, so each engine test pays it once.
     With a sound device of the system the context is made, and the wait paid, at the first
     open, before the device runs (item 8).
     Tracktion has a similar wait of up to 0.1 seconds when launched clips are stopped and when
     a recording is prepared. LINA uses neither path: it launches clips and records itself
     ("The projection as built", 6, 10 and 12).
   - Edits built by hand in tests, without the projection, still get Tracktion's own note
     timing: every note ends 0.0001 seconds early.
8. **A sound device of the system.** The engine lists the machine's output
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
     name hints itself (libasound, an approved dependency) to find the description of `default`.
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
   device reports and the compensated delay (never earlier than the start of the run). The
   device reports only its own buffers, not what PipeWire adds. After a tempo change the
   position is Tracktion's, which keeps its musical place. During a count-in the playhead stays on
   the start frame and also gives the count-in's frames still to play ("The projection as built",
   12).
10. **Transport position.** Two behaviours of Tracktion's transport shape recording.
    - Tracktion clamps the transport position at 0.5 seconds before the start of the edit
      (before its own count-in, which LINA leaves at none). A count-in of a bar or more cannot
      be had by starting Tracktion's transport early, so LINA holds its players for the
      count-in instead and sets Tracktion's play head back when it ends.
    - Tracktion's stop leaves its play head at the start of the last block it played, not at
      its end. A recording that ends at a stop therefore ends where the last block that played
      ended, which each track's scheduler and capture record themselves.

## The projection as built

Scope: tempo, tracks, clips in the arrangement and in session slots (MIDI clips played by LINA's
own sequencer, audio clips by its own audio player), launching, scenes, stop and back to
arrangement, volume, pan, mute, solo, sends and returns, automation (item 14), devices: hosted VST3
and LV2 plugins (item 11) and LINA's own (item 13), and arm, monitoring and inputs, with recording,
the count-in and the metronome (item 12). The time signature is not projected into Tracktion:
Tracktion's stays at 4/4, and hosted plugins that read the host's bar position see 4/4. LINA's
metronome reads the document's. Not projected yet: controller data, the loop range. Change sets
that touch those are ignored safely. The start marker is view state and not projected: the bridge
holds it ("The views as built", 8).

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
   per MIDI track while it is in a playback graph. Live notes are kept apart from clip notes
   (item 12).
5. **Mixer.** Gain is 10^(dB/20), exactly zero at silence. Pan is a constant-power balance with
   unity gain at centre (+3.01 dB hard to one side). Both are applied by a plugin of LINA's
   own with a 5 millisecond ramp counted in frames; Tracktion's volume and pan plugin is not
   used. Sends are after the fader. Automated levels are in item 14.
   - *Laws.* Both laws are functions of `lina_dsp`, the only place they are written. Clip gain
     uses the same gain law, and LINA's own devices use both.
   - *Levels.* The same plugin keeps the highest level that left it on each side in an atomic,
     which the audio thread raises and `Engine::takeLevels()` takes back to zero. Neither thread
     waits, and a peak is told once, however seldom the levels are read. A render leaves none.
   - *Compensated delay.* `Engine::compensatedDelay()` is the latency of Tracktion's current
     graph. The engine hands it to the clicks, the playhead and the placement of takes whenever a
     graph is made, also when a plugin changes its delay while it runs.
6. **LINA plays audio clips itself** (adopted). Tracktion's clip launcher plays the arrangement
   and the slot together for up to about 100 ms when a slot clip takes over, adds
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
   - Automation in the same project, with 1,000 points on each of its 192 MIDI tracks: moving a
     point costs 0.38 ms on the main thread (worst 0.49 ms) and adding all the envelopes 6.5 ms,
     without a rebuild. A block of 512 frames then takes 2.8 ms (median, worst 4.8 ms) on one
     thread.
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
11. **Hosted plugins** (doc 15). The application hands the engine the plugin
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
    A hosted plugin's bypass is LINA's own (doc 15, "Running plugins", 5), so Tracktion always
    sees the plugin as enabled. `Engine::parameterFromText()` turns typed text into a parameter
    value (doc 15, "Parameters and automation", 4). Editor windows are JUCE windows behind a seam
    the tests replace. The engine's property storage refuses Tracktion's known-plugin list, so no
    second, stale copy of the catalog is kept. The application polls for plugin state changes
    every 100 ms (doc 15, "Plugin state").
12. **Recording and monitoring** (adopted; docs 04, 05, 06, 08 and 09). A track's arm,
    monitoring and input reach the audio thread as one atomic word, kept by the plugin that
    runs the track's scheduler; changing them rebuilds nothing. An armed track gets its
    recording rings, made on the main thread for the device's rate and kept while the track
    lives.
    - *Inputs.* Before the graph runs, the block runner hands each block's input (the device's
      input channels, and the MIDI that arrived, timed on frames of the block) to a live
      control shared by the runner and LINA's plugins, with a count of the device's frames that
      never stops or jumps, whether the transport plays or not. A plugin that the engine calls
      twice for one block reads on from where its first call stopped. The manual device is fed
      by `process()`; a system device opens its inputs, every channel of the input device of
      the same name, only when `SystemDeviceRequest::inputs` asks. MIDI from the system's MIDI
      devices is not built (open question 6).
    - *Audio tracks.* A track input plugin of LINA's own sits after the audio player and before
      the devices, where doc 09 puts the input. It records the track's input channels, and adds
      them to what the player played while the track hears its input. A clip sounds where the
      player had a voice in the block; hearing the input fades in or out over 5 ms. While the
      track records, its scheduler cues the player to silence.
    - *MIDI tracks.* The sequencer records the track's MIDI and, while the track hears it,
      passes its channel messages to the instrument on channel 1, at most 256 a block, keeping
      its own record of the notes held live apart from the clips' notes. When the track stops
      hearing it, the sequencer ends the live notes and resets what they latched (doc 08,
      "Playback", 12).
    - *Capture.* The scheduler says where takes start and end, as record events of its block's
      plan, on frames of the timeline. Each track's capture places them on device frames: a
      take that starts on timeline frame f captures from the record delay after f was produced,
      for as many frames as the timeline played up to its end, also after the transport has
      stopped there. MIDI is kept where the moment it stands for lies within the take, stamped
      with that moment's tick. The capture pushes into the track's rings, single-producer
      single-consumer queues of fixed size (about 10 seconds of audio) that never allocate or
      wait. A full ring loses frames; they are kept as silence in place and counted.
    - *Writer.* The recording writer (the threads table) empties the rings every 20 ms. Audio
      goes into a 32-bit floating-point WAV file in the recording folder
      (`Engine::setRecordingFolder()`), whose header is brought up to date once a second; a MIDI
      take becomes notes and controller envelopes when it ends. A finished take waits for the
      main thread, which collects it with `Engine::takeRecordings()` without waiting for the
      disk; `flushRecordings()` drains the rings on the calling thread, for tests and shutdown.
      One lock guards what is watched and what has finished and is held only briefly; another
      is held while the rings are emptied and the files written, by the writer's thread or by
      `flushRecordings()`. The audio thread takes neither.
    - *Into the document.* The engine never touches the document. `lina_media` adopts an audio
      take into `media/` like an import (doc 16, "Media", 5) and adds its clip in one
      transaction named "Record"; an arrangement take first clears the stretch it covers with
      `model::clearRange`, which composes the remove, trim and continue commands in
      `lina_model` for the caller to apply in the same transaction (doc 06, "Clips in the
      arrangement", 1). An audio take of a slot that holds nothing makes the engine post an
      abandon request, so the slot stops waiting for its clip and the arrangement takes the
      track back.
    - *Placement.* `Engine::recordLatency()`: audio by the device's input and output latency
      plus the compensated delay plus the correction (`setRecordLatencyCorrection()`), MIDI by
      the output latency plus the compensated delay. A take keeps the figure it began with, so a
      delay that changes meanwhile leaves no gap or overlap in it. The device's figures leave out
      PipeWire's quantum (engine bring-up, item 9).
    - *Count-in and metronome.* Because Tracktion clamps its transport position (engine
      bring-up, item 10), the count-in runs on Tracktion's timeline from the start frame. For
      its length the block runner runs the graph with every LINA player holding its clips, so
      monitored input and live MIDI are heard, adds the count-in's clicks on top, and splits the
      block where the count-in ends. Tracktion's play head has moved on meanwhile, so the runner
      sets it back once (`tracktion::graph::PlayHead::overridePosition`, a public call, on the
      device's thread between two graph runs) for the next part to play from the start frame.
      The metronome's clicks, two decaying tones made on the main thread for the device's rate,
      are added after the graph on the beats of each block's stretch of the timeline, worked
      out through the same time map as clips. Clicks do not pass through the graph, so both kinds
      are held back by the compensated delay, and none sounds before the first frame of the run
      comes out. They stop with the transport, those of a count-in included. A render gets
      neither. Tracktion's click track and count-in are not used.
    - *Ending on detach.* A take ends, as far as it got and marked as cut short, when no
      playback graph holds its capture any more: its track goes, the project is set anew, or
      the device closes or is opened again, a render included. A render neither hears nor
      records input.
13. **LINA's own devices** (adopted; docs 15 and 17). One engine plugin of LINA's own,
    `BuiltInPlugin`, runs any of them. Each kind of device has a binding in the device registry
    under the format `built-in`. The plugin keeps nothing in the Tracktion edit. It plays through
    `dsp::DeviceRunner`, which holds what all devices have in common and is made to serve the
    standalone plugins too.
    - *One snapshot.* The parameter values, the content (what the device plays from besides its
      parameters, such as tables) and whether the device can play reach the audio thread as one
      immutable snapshot through an atomic pointer. No block plays new values with old content or
      the other way round. The bypass switch is an atomic of its own. None of these edits rebuilds
      the playback graph.
    - *Changes of content.* A change takes 5 ms, during which the device mixes the old and the new
      content. A snapshot that brings yet other content waits until the change is over, its values
      included. The hand-off therefore keeps up to four snapshots: the newest, the one a block is
      taking, and the two held from block to block. The main thread frees old content at the next
      hand-off after the change, so it stays in memory until then.
    - *Making content.* Content is made on the main thread, and only when the stored state, a
      parameter that shapes it, or, for a device that asks for it, the sample rate has changed.
      Making it on a worker is not built; a device whose content takes long to make needs that.
    - *Events.* Notes, pressures, pitch bend and controllers reach an instrument on their exact
      frames, with their channel. Tracktion gives notes no identity. A block has room for 4,096
      events, and besides them for one edit of every parameter, so an edit is never lost. When a
      note message finds no room, all notes end at the next block.
    - *Transport.* The device is told the tempo and the musical position at which the first frame
      of the block's output is heard. During a count-in it is told that nothing plays.
    - *Automation* (item 14). At the start of every block the plugin works out what each parameter
      should be, from its envelope or else from the snapshot, and gives the device what differs from
      what it gave last; further moves follow on their frames within the block. A device starts
      from the values of its first frame, without a ramp. Notes go first: a move that a full block
      has no room for arrives with the next. Automation makes no content anew. For the main thread
      the plugin keeps the value of every parameter as last given, updated in each block also where
      nothing changed, so what is shown is right after a new start too.
14. **Automation** (doc 06, "Automation"). LINA drives every automated parameter itself.
    Tracktion's automation curves are not used: they are read once per block, or per 128 frames of
    it, so what is heard would depend on the block size and lag, and a parameter that becomes
    automated would need a new graph.
    - *Curves.* The main thread places an envelope's points on the device's frames and publishes the
      result as an immutable object, as the sequencer does (item 3). What the audio thread works out
      from it depends on the frame of the timeline alone, not on the blocks. An edit of points, an
      override and a hold rebuild no graph. The first envelope on a send of a track, and the end
      of the last, do, because they change the track's chain.
    - *Alignment.* The frame is that of the audio a plugin takes in, which is behind the playhead by
      the delay of the devices before it (doc 09, "Delay compensation", 2). For devices the plugin's
      own delay, which Tracktion takes off too, is added back.
    - *Levels.* The plugin that applies volume and pan works out the exact gain at every point and
      every 64 frames, and runs straight in between. Steps, and what an edit or a jump leaves over,
      fade over 5 ms. Tracktion's sends read one level a block and are a block late, so on a track
      with an automated send every send gets a gain plugin of LINA's before it, and Tracktion's
      own stays at unity.
    - *Parameters of devices.* `DeviceBinding::automate()` hands a device its envelopes. A
      parameter takes its value at every point and, while its envelope moves, every 64 frames; a
      stepped one keeps the value of the last point. Hosted plugins are in doc 15 ("Parameters and
      automation", 6 to 9), LINA's own devices in item 13.
    - *Overrides and holds.* The interface gives the engine two lists: the envelopes that are not
      followed because of a change by hand (`setAutomationSuspended()`), and those whose parameters
      stand at a given value because the session has taken the track over (`setAutomationHeld()`;
      doc 05, "Session and arrangement on the same track", 6). An override wins over a hold. Setting
      a project forgets both, and a render follows every envelope.
    - *Limits.* With hundreds of automated parameters on one built-in device and a very long block,
      the room for events can run out, and moves in the middle of that block are skipped.

## The interface (`lina_ui`, `lina_bridge`)

1. Heavy views are custom scene-graph items that hold retained geometry and move it with
   transforms. Measured in the Qt Quick spike with 10,000 clips on screen: 0.14 ms per frame
   when only the playhead moves, about 7.6 ms on the worst frames (zooming with everything
   visible).
2. Content is built in tiles, each a few tracks by a stretch of time ("The views as built", 3). The
   spike built one large block and measured a 24.7 ms hitch when scrolling out of it.
3. One QML item per document object is forbidden. The spike measured over 100 ms per zoom frame
   that way.
4. Waveforms are built from cached peak data and their geometry is kept between frames.
5. Meters and the playhead are drawn from polled engine state, never through item models or
   per-buffer signals.
6. List models for chrome (track headers, device chains, browser) are thin adapters over the
   document and its change sets.

### The shell as built

Built: main window, the session and arrangement panes and the clip editor below them ("The views as
built"), focus, the command registry and command list, undo and redo naming, the transport bar,
the help area, notices and questions, light and dark.

1. **One owner of the document.** A document controller owns it; every edit is a command or a
   gesture (a drag that becomes one undo step). Each change set goes to the engine first and
   then to the interface's models. If the engine throws, the notice says so and the edit
   stands.
   - `projectChanged` carries the change set and its source: an edit, state or values taken over
     from a plugin, an undo, a redo or a gesture given up, and the undo step it belongs to.
   - Relative media paths start at the project's folder, for playback and for waveforms. Playback is
     told the new folder after Save As (`setMediaBase()`).
2. **Commands.** Every user action is registered once, with an identifier, a translated name, a
   one-sentence description, shortcuts and an action. Menus, buttons, the command list and the help
   area all read the registry. Shortcuts are dispatched through it; text fields keep the keys they
   type and edit with. Commands pause while a question or the export dialog is open. A held key
   runs its command once, unless the command is registered as repeating (doc 12, principle 5).
   Commands on a selection go to the pane that has the keys, and some change their name with it.
3. **The engine through an interface.** The interface sees the engine only through `Playback`
   in `lina_bridge`, so tests replace it with a fake. Output goes to a sound device of the
   system. Only when none can be opened does the fallback run: the engine's own device driven
   by hand, in real time from a timer on the main thread, with its audio discarded.
   - For the mixer and the device chain the interface polls `takeLevels()`, `compensatedDelay()`
     and `isEditorOpen()`. `parameterFromText()` is called when the user types a value.
   - The application's 100 ms timer (doc 15, "Plugin state") also calls `Shell::pollEngine()`,
     which reads what plugins changed on their own, device problems, open editors, the
     compensated delay and, while no mixer reads them every frame, the levels. It also reads the
     parameters of devices that automation moves, for their text. During an export the timer does
     nothing.
   - `devicesMovedByAutomation()` and `takeTouchedParameters()` tell the document controller what
     automation changed in plugins and what the user moved in their windows (doc 15).
4. **Playhead.** The bridge reads the engine's playhead (engine bring-up, item 9) and converts
   the frame heard to ticks at the current tempo; the interface polls it once per frame, only
   while playing.
5. **Losing the output.** While playing, the bridge stops the engine itself when the device
   reports a failure or has run no block for one second, and the interface shows one notice,
   "Playback stopped because …", per loss.
6. **Leaving or saving during a drag** first ends the drag as it stands, and so does opening the
   export dialog. Escape cancels it.
7. **Preferences.** The application's own preferences (the metronome and the count-in length,
   doc 04) are an INI file, `preferences.ini`, in Qt's application configuration folder
   (`QStandardPaths::AppConfigLocation`), read at start and written on every change. The
   transport controller hands them to the playback. The window has no controls for them yet,
   nor for arming, the record switch or recording into slots; the application does not yet set
   a recording folder or collect finished takes.

### The views as built

Built: the arrangement, the session grid, the note editor with its velocity lane, waveforms, the
mixer, the device chain and the device browser.

1. **Three layers.** Each view has a controller (`ArrangementController`, `SessionController`,
   `ClipEditorController`) that holds zoom, scroll, snapping and selection and turns pointer
   gestures into commands, and a scene-graph item (`ArrangementView`, `SessionGridView`,
   `NoteEditorView`) that draws from it and hands it the pointer. Musical time on the pixel axis,
   the grid and snapping are plain values (`TimeScale`, `Snap`). Controllers and geometry are
   tested without a window.
2. **Polish, then copy.** An item builds its geometry and shapes its text in `updatePolish`, on the
   main thread. `updatePaintNode` only copies what changed into the scene graph and moves
   transforms. All views share one fixed node tree: background, clipped content, a second clipped
   lane, overlay, ruler, side strip and playhead.
3. **Tiles.**
   - *Arrangement:* a band of tracks about 256 pixels high (at least one track) by 1024 pixels of
     time, for what is in sight and one more track and tile of time on each side. An edit
     rebuilds the bands of the tracks it touched. A change of zoom or track height rebuilds the
     tiles in sight. Banding keeps the number of tiles small when tracks are made small to see
     many of them.
   - *Automation lanes:* one lane by 1024 pixels of time, for the lanes in sight. An edit, a change
     of the selected points or an override rebuilds the lanes of the tracks it touches. A tile with
     more than 512 points draws the span of the values in each pixel column instead of the points.
   - *Session:* one tile per track column. Slot states, progress and selection are in the overlay,
     so playing rebuilds no tile.
   - *Note editor:* 1024 pixels of time by all pitches, with the notes and their velocity bars. An
     edit or a change of selection rebuilds the tiles in sight.
4. **Text.** Clip names in the arrangement are drawn in a layer above the bodies of all tiles, so
   the next tile does not cover a name that runs into it. The name of a clip whose start is
   scrolled out of sight is pinned at the left edge. Rows too low for a line of text show no
   names. Each view keeps its shaped text; above 8,192 entries it drops those that no label of
   the view uses.
5. **Waveforms.** A `Waveform` is built from the overview of `lina_media`: all channels merged, at
   the overview's resolution and at every halving of it, so any zoom reads a few peaks per pixel.
   - `WaveformStore` asks for each media file once, when it is first drawn, through the
     `OverviewSource` interface; `MediaOverviewSource` works on a worker thread of its own and
     delivers through Qt's event loop.
   - An edit of the media reference, such as a relink, drops the waveform and the next drawing
     asks again. A late answer to an earlier request is discarded.
   - A project without a folder has no cache: its overviews are computed and kept in memory, and
     nothing is written to disk.
6. **Drags.** `DocumentController::replaceGesture` takes back what the open gesture applied and
   applies commands worked out afresh from the document as the gesture found it, on every pointer
   move, with one change set for both. A refused command leaves the last result that was accepted.
   A drag of clips, notes, points or a control that needs an undo step does not start while another
   gesture has one open.
7. **Overlaps.** The model refuses overlaps; `placement.hpp` composes the commands that resolve
   them for the views' edits: `placeClips` and `placeNewClip` cut what a clip covers out of the
   other clips (doc 06, "Clips in the arrangement", 1), and `placeNotes` shortens or removes notes
   (doc 08, "The note model", 4). A clip that changes its extent within its track gets one
   command, so its new position and length are never checked against a neighbour apart.
8. **View state.** `TransportController` holds the start marker and hands it to the bridge
   (`Playback::setStartMarker`), which starts from it when a launch starts the transport. The
   shell saves it with the arrangement's zoom and scroll and the pane that has the keys, and puts
   them back when a project opens (doc 16, "View state").
9. **Measured** with `lina_ui_frame_bench` (doc 14) on the reference machine: doc 11, "Interface
   responsiveness", 6. The slowest case, a drag that changes 10,000 velocities, takes 10.8 ms a
   frame (median): each pointer move takes the edit back and applies it again.
10. **The mixer.** `MixerController` holds the strips, mute and solo, the meters and the compensated
    delay. Strips are a horizontal QML list that makes items only for the columns in sight and
    scrolls with the session grid. Each meter is a small scene-graph item (`LevelMeter`). The
    levels are read every frame only while the mixer is visible and the transport plays or a
    meter still shows a level.
11. **Selection.** `TrackSelection` holds the one selected track for both views, the mixer and the
    device chain (doc 12, "Layout", rule 3).
12. **Controls.** Volume, pan, sends and device parameters are all shown by one QML control over
    `ParameterControl`; `ControlEditor` turns drags, key steps and typed text into commands. A drag
    is one gesture; a save or a question that ends the gesture ends the drag. `ControlEditor` asks
    the `AutomationController` (item 15) for the value that is played, and takes a parameter over
    when the value wanted is the stored one, so that there is nothing to change.
13. **The device chain and browser.** `DeviceChainController` lists the selected track's devices,
    `DeviceBrowser` what can be added and what failed its scan. Kinds of devices plug in at two
    interfaces:
    - `DeviceOfferSource` gives the browser its entries: `PluginOffers` for plugins,
      `BuiltInOffers` for LINA's own devices, which it takes from `Playback::builtInDevices()`.
    - `ParameterSource` gives a device's parameters and reads typed text; `PluginParameters`
      answers for every device that no source added later handles. It asks the engine, which
      answers for hosted plugins and LINA's own devices alike.
14. **Plugin scans.** The browser starts and cancels scans through the `PluginScans` interface,
    which the application implements with `PluginScanRunner` on a thread of its own (the threads
    table). It offers a scan for new and changed plugins, a retry of the failed ones and a full
    rescan, and shows how far a scan has got. A cancelled scan keeps what it has found.
15. **Automation state.** `AutomationController` knows which parameters are automated or overridden
    and what each is at the playhead. It compares the stored values before and after each change of
    the document, and keeps with each undo step what that step overrode (adopted; doc 06,
    "Automation", rule 4). It holds the envelopes of tracks that the session has taken over, which
    it learns from the session state polled every frame (adopted; doc 05).
16. **Rows and lanes.** Rows differ in height once lanes are shown. `ArrangementRows` is the one
    place that works out where rows and lanes are; the timeline, hit-testing and the headers use
    it. The headers of tracks and lanes are two list models of the rows in sight only
    (`ArrangementHeaders`). `AutomationLanes`, owned by `ArrangementController`, holds which lanes
    are shown, the selected points and the gestures on them. Points have no identity: a selected
    point is known by its envelope, time and value, and is let go of when an edit takes it away.
    The lanes cover the project's tracks only, not returns and the master (adopted; doc 06,
    "Automation", rule 1).
17. **Export.** `ExportController` holds the choices and runs the export (doc 06, "Export").
    - The engine renders on the main thread only, so the event loop runs the export in slices of
      about 10 ms, and of one block of 512 frames at least, whatever the output's block size. A
      project that renders slowly can still make the interface stutter.
    - `Playback::startExport()` stops playback, closes plugin windows and gives an `ExportSource`.
      While it lives the transport shows as stopped, the meters get nothing, and a plugin catalog
      that arrives waits.
    - `ExportFile` in `lina_media` writes through JUCE's WAV and FLAC writers and LINA's file system
      interface to `<name>.lina-partial` beside the target. The render stays in floating point up to
      there; LINA's own dither, triangular noise from a function of frame and channel, comes before
      rounding.
    - Flushing the file and renaming it over the target run on a thread of their own, which the
      controller looks after every 20 ms. Quitting waits for it.
    - `DocumentController::keeps()` refuses targets the project uses. It compares file identities,
      so links and other spellings are recognised.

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
   Tracktion rebuilds its whole graph per edit ("The projection as built", 8). Adopted and
   built: LINA plays MIDI clips itself, through a sequencer of its own on every MIDI track ("The
   projection as built", 3, 4 and 8), so a note or MIDI clip edit costs under 0.2 ms and
   rebuilds nothing. LINA plays audio clips too ("The projection as built", 6), so an audio clip
   edit costs about 0.03 ms and rebuilds nothing. Tracktion keeps the mixer and plugins.
   A tempo change still rebuilds Tracktion's graph (about 55 ms at that size). Every clip is
   launched by LINA, not through Tracktion's launch handles.
3. The model finds objects by scanning and has no index by identity. Its cost on the large
   project of doc 11 is unmeasured.
4. Undo history has no depth limit, and each removal keeps a full copy of what it removed.
5. As built, saving, loading and taking the project lock run on the main thread, where the
   threads table gives them to workers, and the silent output runs Tracktion's graph from a
   10 ms timer on the main thread. Both are to move before a large project is opened in the
   application. (The calls that open a sound device of the system and report the playhead,
   asked for here earlier, are built: engine bring-up, items 8 and 9.)
6. MIDI input from the system's MIDI devices is not built: live MIDI reaches the engine only
   through the manual device (`Engine::process()` with a `ManualInput`). A track's MIDI input
   names a device by the name the system reports; how the engine opens those devices, reads
   them on the audio thread without locks or allocation, and copes with devices that come and
   go while LINA runs (doc 11, "Working with the Linux audio system", rule 3) is still to be
   designed.
