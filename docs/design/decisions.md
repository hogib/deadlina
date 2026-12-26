# Decision log

The numbered design docs state LINA's current rules in the present tense. They do not say when a
rule was adopted or what it replaced. This log records that: each decision and approval, with its
date, the docs it affects, and the earlier decision it superseded, if any. A second table records
implementation milestones, the dates on which "as built" sections of the docs became true.

## Decisions

| Date | Decision | Docs | Supersedes |
|---|---|---|---|
| 2026-11-13 | Adopted: the stack. C++23, CMake, Tracktion Engine on JUCE as a runtime playback engine, and Qt 6 Quick (Qt 6.12 LTS) for the interface. | README, 13, 14 | |
| 2026-11-13 | Adopted: LINA owns its document; the playback engine works from a one-way projection of it. Musical time rule 4 is narrowed to match after the engine fit check: exactness is a property of the document, the same build gives the same sample positions, and identical positions across builds are a goal. | 04, 13 | The earlier, unnarrowed form of doc 04 musical time rule 4. |
| 2026-11-13 | Adopted: Tracktion Engine release tag v3.2.0, which pins JUCE 8.0.6, as a git submodule pinned to the tag. | 13, 14 | |
| 2026-11-13 | Adopted: SoundTouch, bundled with Tracktion, as the time-stretch backend for the first release. Rubber Band is reconsidered if the quality is not good enough. | 14 | |
| 2026-11-13 | Approved: nlohmann/json as a dependency, for parsing only. | 14, 16 | |
| 2026-11-13 | Adopted: CI runs on GitHub Actions. | 14 | |
| 2026-11-13 | Adopted: the project keeps the name LINA and the expansion "Lina is not Ableton" in public material, with a statement that LINA is not affiliated with Ableton. | 01 | |
| 2026-11-13 | Deferred: importing Live project files. The format is not studied until the question is reopened. | 01, 02 | |
| 2026-11-13 | Adopted: device parity is a goal. LINA builds functional equivalents of Live's devices under its own names, interface designs and DSP. | 01 | |
| 2026-11-13 | Adopted: devices and tooling get GNU-style silly names. | 01 | |
| 2026-11-13 | Adopted: vision and scope. The audience is Linux musicians who have not used Live; the first release contains the items listed in doc 02, including recording, saving and loading, undo, export, tempo sync, tempo detection, a piano roll with a basic quantise command, and automation; Windows is a non-goal. The first release has no built-in devices. | 02 | |
| 2026-11-13 | Adopted: the concept names "session" and "arrangement". | 03 | |
| 2026-11-13 | Adopted: tempo range 20 to 300 beats per minute with a resolution of 0.01. | 04 | |
| 2026-11-13 | Adopted: play starts from a start marker set by clicking in the arrangement; stop leaves the playhead where it stopped, and a second stop returns it to the start marker. | 04 | |
| 2026-11-13 | Adopted: note quantisation in the first release, in its basic form (starts move to the nearest grid line, lengths are kept). | 04, 08 | |
| 2026-11-13 | Adopted: launching a scene stops the clip on every track whose slot in that scene is empty. | 05 | |
| 2026-11-13 | Adopted: capturing a session performance into the arrangement is not in the first release; dragging clips between the views is the bridge. | 05 | |
| 2026-11-13 | Adopted: moving, splitting or deleting clips does not move automation. | 06 | |
| 2026-11-13 | Adopted: the first release needs tempo sync only; editable warp markers come later. Tempo detection is part of the first release. | 02, 07 | |
| 2026-11-13 | Adopted: when playback begins in the middle of a note, the note sounds for the rest of its length. | 08 | |
| 2026-11-13 | Adopted: in the first release plugins run inside the LINA process. A plugin crash may take LINA down; the recovery copy limits the loss. | 09, 15 | The earlier draft requirement that a plugin crash cost no unsaved work at all. |
| 2026-11-13 | Adopted: imported audio files are copied into the project folder by default; a setting turns copying off. | 10 | |
| 2026-11-13 | Adopted: the project document is text that a person can read and a version control system can compare meaningfully. | 10 | |
| 2026-11-13 | Adopted: the maintainer's development machine (AMD Ryzen 5 5600, 32 GB, Arch Linux) is the reference machine. | 11 | |
| 2026-11-13 | Adopted: changes made inside a plugin's own editor are not undoable, as an exception to "everything can be undone". | 12, 15 | Superseded by the entry of 2026-12-24 on plugin editor changes. |
| 2026-11-13 | Adopted: the session and the arrangement can be visible together, stacked one above the other with a draggable divider. | 12 | |
| 2026-11-13 | Adopted: musical time is a 64-bit count of ticks, 15,120 per quarter note. | 13 | |
| 2026-11-13 | Adopted: undo by inverse commands, not by keeping earlier versions of the document. | 13 | |
| 2026-11-18 | Adopted: under Clang, translation units that include JUCE are compiled with `-fdelayed-template-parsing`. | 14 | |
| 2026-11-18 | Adopted: in the `asan` preset the third-party library is built with UBSan's function-type check off. | 14 | |
| 2026-11-18 | Adopted: tool names `grid`, `flat` and `pawl`. | 14 | |
| 2026-11-21 | Adopted: removing a device or a return track removes the automation that targets it in the same undo step; a device moved to another track takes its automation with it. | 06 | |
| 2026-11-21 | Adopted: value ranges (volume from silence, stored as -96 dB, to +6 dB; pan -1 to 1; send level from silence to 0 dB; plugin parameters normalised 0 to 1); mute and solo are allowed on return tracks. | 09 | |
| 2026-11-21 | Adopted: a track's input is stored without depending on a device being present. | 09 | |
| 2026-11-21 | Adopted: a clip's start and loop positions are always stored in musical time; with "follow tempo" off the interface may show them in seconds. | 07 | |
| 2026-11-21 | Accepted: two departures from the docs in the engine, its own render path and the playback context's wall-clock wait of about 0.2 seconds. | 13 | |
| 2026-11-22 | Adopted: a file at another sample rate is converted once, on import, and the converted copy is what the project uses. | 07 | |
| 2026-11-22 | Adopted: a note chased at the start of playback starts on the exact first frame played. | 08 | |
| 2026-11-22 | Adopted, following Live: a note that starts before the clip's content start does not sound, and splitting a clip does not split the notes that cross the cut. | 08 | |
| 2026-11-22 | Adopted: in the first release every note is sent to the track's instrument on MIDI channel 1. | 08 | |
| 2026-11-22 | Adopted: an edit made while playing does not start a note that already covers the playhead. | 08 | |
| 2026-11-22 | Adopted: pan is a constant-power balance with unity gain at centre. | 09 | |
| 2026-11-22 | Adopted: soloing a return track silences the other returns and the direct output of tracks that are not soloed; soloing a track never silences returns. | 09 | |
| 2026-11-22 | Adopted: LINA plays MIDI clips itself, through a sequencer of its own on every MIDI track; Tracktion keeps audio clips, the mixer and plugins. | 13 | Partly superseded by the entry of 2026-12-06 on audio clips. |
| 2026-11-22 | Confirmed: project format version 1 as built, including plugin state in separate files named by content, the required `written_by` string, the record shapes, no optional or ignored keys, and the lock held through the kernel. | 16 | |
| 2026-11-23 | Deferred: the interface shell's provisional choices (doc 12, open question 4) stay provisional until the session and arrangement views are built. | 12 | |
| 2026-12-06 | Adopted: LINA plays and launches audio clips itself as well as MIDI clips; Tracktion's clip launcher and launch handles are not used. | 07, 13 | The part of the entry of 2026-11-22 that left audio clips to Tracktion. |
| 2026-12-06 | Adopted: restarting the transport relaunches the clips that were playing when it stopped; "stop all clips" clears that memory. This closes doc 05's open question. | 05 | |
| 2026-12-06 | Adopted: transposition for clips in stretch mode is in the first release. | 07 | |
| 2026-12-06 | Adopted: import formats are uncompressed WAV and AIFF, FLAC, MP3 and Ogg Vorbis; Opus comes later. | 07 | |
| 2026-12-06 | Adopted: tempo detection does not find bar one; the clip start is trimmed to the downbeat by hand. | 07 | |
| 2026-12-06 | Approved: direct use of libsamplerate, bundled with Tracktion, for sample-rate conversion of imported files. | 14 | |
| 2026-12-06 | Approved: direct use of the ALSA library (libasound) to read device name hints and find the shared default output. | 13, 14 | |
| 2026-12-07 | Adopted: changing a playing clip's loop range takes effect without stopping the clip, which keeps its launch boundary. | 05 | |
| 2026-12-07 | Adopted: "back to arrangement" takes effect at once, and arrangement notes under the playhead sound from that moment. | 05 | |
| 2026-12-07 | Adopted: transport stop and restart rules 3 to 5 (what is remembered, stopping a track while stopped, exports ignoring the session). | 05 | |
| 2026-12-07 | Adopted: deleting or moving a playing clip stops it at once; a queued one is dropped. | 05 | |
| 2026-12-07 | Adopted: export always renders the arrangement, unaffected by the session and without affecting it. | 06 | |
| 2026-12-23 | Adopted: the policy for other reference products. A LINA device that is a functional counterpart of another vendor's product follows the same rules as for Live and Ableton. | 01 | |
| 2026-12-23 | Adopted: the first release includes tier 1 of the GRAVE suite of built-in devices. | 02, 09, 17 | The 2026-11-13 scope entry's "the first release has no built-in devices". |
| 2026-12-23 | Adopted: the GRAVE suite. Devices run inside LINA as built-in devices and are also published as LV2, VST3 and CLAP plugins from one implementation; the rules every device follows; the devices by tier. | 15, 17 | |
| 2026-12-23 | Adopted: names GRAVE ("GRAVE Renders Audio Via Effects") for the suite and Toxins for its flagship synthesiser. | 17, 18 | |
| 2026-12-23 | Adopted: no separate subtractive synthesiser is built; Toxins phase A covers classic subtractive sounds. | 17, 18 | |
| 2026-12-23 | Approved in principle: CLAP for the standalone GRAVE plugins. The exact library is approved when that work starts. | 15 | |
| 2026-12-23 | Adopted: Toxins, a wavetable synthesiser with Serum 2 as its reference product, built in phases, phase A in the first release. | 18 | |
| 2026-12-23 | Adopted: Toxins imports wavetables in the common WAV layout with a frame-size marker chunk described by public sources, and any WAV file cut into frames. | 18 | |
| 2026-12-23 | Adopted: the searchable command list (Ctrl+K) and the fixed help area are in the first release. This closes doc 12's open questions 2 and 3. | 12 | |
| 2026-12-23 | Adopted: the interface shell's choices as built: the session on top, the shortcuts, command names in title case, and a thicker frame for the pane with the keys. This closes doc 12's open question 4. | 12 | The 2026-11-23 entry that deferred them. |
| 2026-12-24 | Adopted: a vendor's own public description of its file format counts as source type 1 and may be used. Toxins' wavetable import may use the vendor's description of the `clm ` layout. | 01, 18 | Widens the source scope of the 2026-12-23 wavetable import entry. |
| 2026-12-24 | Adopted: changes made inside a plugin's own editor are captured once the plugin goes quiet and are undoable, one step per gesture, named after the device. | 12, 15 | The 2026-11-13 entry making them not undoable. |
| 2026-12-24 | Adopted: plugin state is pulled as built (checked every 100 ms; 0.5 s of quiet makes one undo step "Change <device name>"; pending changes are taken before every edit, undo and redo). | 15 | |
| 2026-12-24 | Adopted: an explicit save still pulls every plugin's state and records a difference as one undo step, "Plugin state". | 12, 15 | |
| 2026-12-24 | Adopted: LV2 hosting in the first release. | 15 | |
| 2026-12-24 | Approved: the JUCE setting `JUCE_DISABLE_CAUTIOUS_PARAMETER_ID_CHECKING=1`. | 14, 15 | |
| 2026-12-24 | Adopted: two hosted-plugin tests that hang under ThreadSanitizer are left out of the `tsan` test preset only. | 14 | |
| 2026-12-24 | Adopted: plugin and parameter identifiers in the project file are the plugin format's own, never a host library's. | 15, 16 | |
| 2026-12-24 | Adopted: Toxins rule 1 (no audible aliasing, with its limits), rule 3 (processing budget) and the benchmark patch. | 18 | |
| 2026-12-24 | Adopted: Toxins phase A has eight LFOs; the reference's ten come in phase B. | 18 | |
| 2026-12-24 | Adopted: Toxins phase A noise is generated and has no pitch; sample-based noise is phase B. | 18 | |
| 2026-12-24 | Adopted: Toxins phase A has ten warp modes, one at a time on each wavetable oscillator. | 18 | |
| 2026-12-24 | Adopted: Toxins mixes a stereo wavetable file to mono on import. | 18 | |
| 2026-12-24 | Adopted: in phase A, legato applies in mono mode only. | 18 | |
| 2026-12-24 | Adopted: Toxins' pitch bend range is 0 to 48 semitones up and down, default 2. | 18 | |
| 2026-12-24 | Adopted: the envelope follower stays in Toxins phase B. | 18 | |
| 2026-12-24 | Adopted: coverage figures must be the same on every machine; tests do not depend on installed plugins or file-system layout, and worker waits do not branch on timing. | 14 | |
| 2026-12-24 | Adopted: in the `tsan` preset the third-party library is compiled without ThreadSanitizer's checks of plain loads and stores (its atomics stay instrumented), and every test runs under TSan. Every test preset fails a test that runs longer than 600 s. | 14 | 2026-12-24 (hosted-plugin tests left out of `tsan`) |
| 2026-12-24 | Adopted: CI's packages come from the snapshot of 2026-12-20, with clang-tidy 23.1.7 and Qt 6.12.1. | 14 | |
| 2026-12-24 | Adopted: monitoring. Off never hears the input and on always does. Automatic hears it while the track is armed, except that on an audio track it gives way while a clip sounds on the track (an arrangement clip under the playhead, or a slot clip that plays); gaps and an empty arrangement are heard. An armed MIDI track on automatic monitoring always passes live MIDI to its instrument, layered over its clips. Input is heard during the count-in. A render never hears or records input. A system device's inputs open only on request. | 08, 09, 13 | |
| 2026-12-24 | Adopted: the count-in plays clicks, with monitored input and live MIDI heard and clips waiting. It applies when playback starts with the record switch on and at least one track armed, or with a slot record waiting, and its clicks count from the bar of the start position. Stopping during it keeps a slot record waiting for the next start. | 04, 05, 13 | |
| 2026-12-24 | Adopted: the metronome as built: a higher, louder click on the first beat of each bar and a lower one on the other beats, a beat being the time signature's denominator. The clicks are added after the master and are never in an export or render. | 04, 13 | |
| 2026-12-24 | Adopted: metronome on or off and the count-in length (none, 1, 2 or 4 bars) are application preferences, kept between sessions in the desktop's settings folder and never in the project or view file. The record switch and the latency correction are not kept. | 03, 04, 11, 13 | |
| 2026-12-24 | Adopted: recording into slots. The record states; a slot record from a stopped transport starts on the launch grid; starting the transport is the caller's, as for a launch; the ways a recording ends (recording the slot again, stopping the track, a launch, recording another slot, back to arrangement, the transport stopping, disarming); the slot then plays the new clip from its boundary once it arrives; an audio take that holds nothing returns the slot to empty and the track to the arrangement; a take never put in leaves the slot waiting until the next request for the track or a transport stop. | 05, 13 | The *proposed* mark on doc 05's rule for ending a slot recording. |
| 2026-12-24 | Adopted: recording into the arrangement. Arming or switching record on while playing starts recording at once, without a count-in; tracks taken over by the session do not record into the arrangement; a track recording into the arrangement does not play its own arrangement meanwhile; the stretch a take covers is cleared in the same undo step. This closes doc 06 open question 4: the model library composes the commands that clear a stretch (`clearRange`) and the caller applies them in the transaction that adds the clip. | 06, 13 | |
| 2026-12-24 | Adopted: MIDI recording and live MIDI. Notes already held when a take starts are not recorded; a repeated note-on of a sounding pitch ends the earlier note; pitch bend, channel pressure and control changes are recorded as envelopes, other messages are not. Live MIDI goes to the instrument on channel 1, sharing it with clip notes of the same pitch (a stated limit); when live MIDI stops being heard, its held notes end and the pedals, modulation, expression, pitch bend and pressure it changed are put back. Recorded controller data is not yet played back. | 08, 13 | |
| 2026-12-24 | Adopted: placement. Audio is placed by the input delay, the output delay and the correction; MIDI by the output delay only, and the correction moves audio only. Reported device latency leaves out the sound server's quantum, so a correction is needed until calibration exists. | 06, 08, 11, 13 | |
| 2026-12-24 | Adopted: reliability of recording. A take ends, as far as it got and marked cut short, when its track goes, the project is set anew, or the device closes or reopens, a render included. Frames lost when the disk falls behind are written as silence in place. Audio is written as it arrives, with the WAV header brought up to date every second. A take is adopted into `media/` like an import, and its clip is added by one undoable step, "Record". | 05, 06, 10, 13, 16 | |
| 2026-12-24 | Adopted: the recording writer is a thread of LINA's own, with a short lock for its bookkeeping and another for disk work, so the main thread never waits for the disk. The count-in holds LINA's players and sets Tracktion's play head back at its end, because Tracktion clamps the transport position at -0.5 s. | 13 | The proposal in doc 13's threads table to leave the recording writer to Tracktion. |
| 2026-12-24 | Adopted: the window's layout. A strip along the bottom, below both views, is shared by the clip editor and, later, the device chain; the mixer folds out under the session grid's track columns. This closes doc 12's open question 1. | 12 | |
| 2026-12-24 | Adopted: moving the start marker is not undoable. The start marker is view state, kept in `view.lina`. | 04, 06, 12, 13, 16 | |
| 2026-12-24 | Adopted: the gestures shared by the session, the arrangement and the note editor. Shift+click adds to the selection and Ctrl+click toggles, Ctrl at the start of a drag copies, Alt bypasses snapping. Double-click opens a clip, or creates a looping one-bar MIDI clip on an empty MIDI slot or lane. Selecting exactly one clip shows it in the clip editor without opening the editor. | 05, 06, 12 | |
| 2026-12-24 | Adopted: edit snapping follows the zoom with a finest step at least 12 pixels wide, separately for the arrangement and the note editor, with commands to fix it finer or coarser or switch it off. | 04 | |
| 2026-12-24 | Adopted: one height for all arrangement tracks, down to an overview of 4 pixels a track. | 06 | |
| 2026-12-24 | Adopted: the session's controls and commands. Scenes with their launch controls in a column at the left, a stop row along the bottom with "stop all clips" under the scenes, "back to arrangement" in each suspended track's header and above the grid for all tracks. Enter launches the selected scene and selects the next, or launches the selected slot's clip. Duplicating copies into the next empty slot below and adds no scenes. | 05, 12 | |
| 2026-12-24 | Adopted: a drag between the session and the arrangement copies the grabbed clip only, not the whole selection. | 05, 06 | |
| 2026-12-24 | Adopted: the shortcuts for editing, zooming, launching and going to the clip editor, as built. | 12 | |
| 2026-12-24 | Adopted: a waveform shows all channels as one shape, and notes are drawn fainter the lower their velocity. | 07, 08 | |
| 2026-12-24 | Adopted: the Toxins phase A spec as drafted. No copy of the reference product is observed; the spec rests on public sources. | 18 | |
| 2026-12-25 | Adopted: solo as built. A click moves the solo to the track and Ctrl or Shift adds to the soloed set. This closes doc 09's open question 1. | 09 | The *proposed* mark on doc 09's solo rule. |
| 2026-12-25 | Adopted: bypass. A bypassed plugin keeps running; the bypass fades over 5 ms, with the signal passed through delayed to match the plugin. | 09, 15 | |
| 2026-12-25 | Adopted: editing the device chain. Adding an instrument to a track that has one replaces it in one undo step. Copying a device does not copy its automation. | 09 | |
| 2026-12-25 | Adopted: the compensated delay is shown in the transport bar when it is not zero and always in the mixer. | 09 | |
| 2026-12-25 | Adopted: the metronome, the count-in and the playhead are aligned with delay-compensated audio. The count-in's clicks stop with the transport. | 04, 09, 13 | |
| 2026-12-25 | Adopted: takes are also placed by the compensated delay, audio and MIDI alike, and a take keeps the figure it began with. | 06, 08, 11, 13 | The figures in the 2026-12-24 entry on placement. |
| 2026-12-25 | Adopted: the mixer and detail strip as built. One selected track for the whole window; the strip shows the clip editor or the device chain, following the selection; the mixer is hidden at first, with the return tracks and the master as columns that scroll with the others. What is shown is not saved yet. | 05, 12 | |
| 2026-12-25 | Adopted: the shortcuts for the mixer, tracks and devices, and the keys a focused control keeps, as built. | 12 | |
| 2026-12-25 | Adopted: for now a device is dragged within its chain only; other moves go by menu, command, Enter or double-click. | 12 | |
| 2026-12-25 | Adopted: the generic parameter panel shows for every plugin, also those with an editor. Typed text is checked before it counts as a value. | 09, 15 | The rule that only a plugin without an editor gets the panel. |
| 2026-12-26 | Adopted: the framework for GRAVE's devices as built. One library without engine or interface types holds the devices, their runner and the mixer's level and pan laws; one engine plugin runs any device; values and content reach the audio thread as one snapshot. | 13, 15, 17 | The *proposed* mark on doc 15's section on GRAVE. |
| 2026-12-26 | Adopted: the rules for the authors of devices. Ranges, scales and step counts belong to a parameter's identity, and a list that may grow states its room; versions are not compared, and new parameters default to the old sound; the delay is fixed for a sample rate; the framework bypasses over 10 ms, with notes ending there and controllers remembered; a panic silences within 10 ms; a change of content fades over 5 ms; a device that faults is silenced, started again and shown. | 09, 15, 16, 17, 18 | |
| 2026-12-26 | Adopted: the rule tests that every device of LINA's own passes, with their measures and limits. | 14, 17 | |
| 2026-12-26 | Adopted: the gain and stereo tool is shown as SWAG ("SWAG Widens And Gains"), with the identity `gain-stereo` and the parameters, ranges and defaults as built. | 17 | The candidates GIMBAL, WIGGLE and FLIP. |
| 2026-12-26 | Adopted: processing budgets as shares of one core. SWAG 0.05 % at rest and 0.25 % with every parameter changed every 16 frames; every other effect of tier 1 0.5 %. | 17 | |
| 2026-12-26 | Adopted: the format of factory presets. One JSON file for each preset, compiled into the application, with real parameter values by identity; loading one is one undoable command. Not built yet. | 16, 17 | |
| 2026-12-26 | Adopted: automation of a track that the session has taken over holds its values until the track is handed back to the arrangement. | 05, 06, 13 | |
| 2026-12-26 | Adopted: an override of automation is a state of playback. It is not stored, and goes with the undo step of the change that caused it. | 06, 12, 13 | |
| 2026-12-26 | Adopted: automation lanes as built. Level lanes give the top 80 % of their height to -30 dB and up; which lanes are shown is not saved; lanes for return tracks and the master come in a later package. Ctrl+L shows or hides the lanes. | 06, 12, 13, 16 | |
| 2026-12-26 | Adopted: export as built. The dialog blocks the window while it is open, an exception to doc 12's second principle; Ctrl+E opens it; the first choices are WAV, 24-bit, 48 kHz, the whole arrangement and a tail of 2 seconds. | 06, 12, 13 | |
| 2026-12-26 | Adopted: UBSan's `pointer-overflow` check is off for `juce_audio_formats.cpp` in the `asan` preset, for JUCE's bundled FLAC encoder. | 14 | The rule that no test uses that encoder. |

## Implementation milestones

| Date | Milestone | Docs |
|---|---|---|
| 2026-11-13 | A VST3 editor opened through Xwayland next to the Wayland main window, responded, and left the main window live (manual test). | 15 |
| 2026-11-18 | The spike sources were removed from the tree; they remain in git history at commit `389c082`. | 14 |
| 2026-11-19 | Engine bring-up built, ahead of the projection. | 13 |
| 2026-11-22 | Projection built, with MIDI clips played by LINA's own sequencer. | 13 |
| 2026-11-23 | Interface shell built. The application offers an existing recovery copy on opening but does not write one. | 12, 13, 16 |
| 2026-12-06 | Sound device of the system and playhead reporting built (engine bring-up, items 8 and 9). LINA's audio-thread functions marked real-time. Known third-party issues of the sound device recorded. | 13, 14 |
| 2026-12-07 | Audio clips played by LINA's own player and the session added to the projection: clip-edge fades, gain ramps, import conversion, the follow-tempo default, tempo read from files, stretch timing, loop-join crossfades. Known third-party issues of SoundTouch recorded. | 06, 07, 13, 14 |
| 2026-12-23 | CI actions pinned by commit to their Node 24 releases (checkout v7.0.1, cache v6.1.0). | 14 |
| 2026-12-24 | Hosted VST3 and LV2 plugins built (WP8), with LINA's own out-of-process scanner. Known third-party issues of plugin hosting recorded. | 13, 14, 15 |
| 2026-12-24 | Toxins stage 0: the phase A list checked against the sources and the spec drafted, awaiting review. | 18 |
| 2026-12-24 | Recording, monitoring and metronome built (WP7) in the engine, with takes put into the document by `lina_media`, `clearRange` in `lina_model`, and the metronome and count-in kept as application preferences. The window has no recording controls yet, and the application neither sets a recording folder nor collects finished takes. | 03, 04, 05, 06, 08, 09, 10, 11, 13, 14, 16 |
| 2026-12-24 | Heavy views built (WP10): the arrangement, the session grid, the note editor and waveforms, with the clip editor in the strip below both views and the start marker moved to the view state. Frame times measured on the reference and large projects. Not built yet: time ranges, splitting, copy and paste, renaming and colouring clips, dropping files, note preview, and editing a clip's start, loop and length in the note editor. | 04, 05, 06, 07, 08, 11, 12, 13, 14, 16 |
| 2026-12-25 | Mixer and device chain UI built (WP11): mixer strips with meters, the device chain with generic parameter panels, the device browser with plugin scans, and one track selection for the window. Not built yet: arm and input choice on the strip, saving what is shown, and dragging devices between tracks or out of the browser. | 04, 05, 06, 08, 09, 11, 12, 13, 14, 15, 16 |
| 2026-12-26 | GRAVE's framework and its first device, SWAG (`gain-stereo`), built (WP14), usable from the browser and the generic parameter panel. Not built yet: the other devices, panels of the devices' own, factory presets, making content on a worker, and the standalone plugins. | 09, 12, 13, 14, 15, 16, 17, 18 |
| 2026-12-26 | Automation and audio export built (WP12): envelopes for volume, pan, sends and the parameters of plugins and of LINA's own devices, played by LINA itself; automation lanes under the arrangement's tracks; overriding by hand and re-enabling; export of the arrangement or the loop range to WAV and FLAC with dither. Relative media paths now start at the project folder. Not built yet: lanes for return tracks and the master, saving which lanes are shown, recording automation, and telling plugins that an export runs offline. | 03, 05, 06, 09, 11, 12, 13, 14, 15, 16, 17 |
