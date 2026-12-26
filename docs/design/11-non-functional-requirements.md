# 11 Non-functional requirements

Status: **draft**. Stack-independent. Every number in this doc is *proposed*: a starting point to
argue with, not a measurement and not a promise the stack has been shown to keep. Figures marked
"as measured" are the exception. **(R1)** marks what the first release needs. All statements are
`[own design]`.

## Reference points

Targets need something to be measured on.

- **Reference machine** (the maintainer's development machine): AMD Ryzen 5 5600, 6 cores and
  12 threads, 32 GB of memory, Arch Linux. Audio hardware present: onboard HD-Audio and a USB
  audio interface (Burr-Brown USB Audio CODEC). The audio targets are measured on the USB
  interface.
- This machine is faster than what many first-release users will have. Targets met here say
  nothing about a four-core laptop with 8 GB; a second, weaker reference machine should be added
  once one is available to test on.
- **Reference project:** 32 tracks, 8 scenes, 500 arrangement clips, 16 of the tracks playing
  audio clips that follow the tempo, 16 playing MIDI through a lightweight instrument plugin,
  two effects per track, two return tracks. *Proposed.*
- **Large project:** 256 tracks, 10,000 arrangement clips, MIDI clips of up to 10,000 notes.

## Audio

1. **(R1)** The reference project plays on the reference machine at 48 kHz with a 256-sample
   buffer without dropouts.
2. **(R1)** A dropout is never hidden. LINA counts them and shows that one happened.
3. **(R1)** When the machine cannot keep up, audio degrades by dropping out and recovers by
   itself. It never freezes the interface, loses edits or stops the transport.
4. **(R1)** Nothing the user does in the interface causes a dropout: not opening a menu, loading
   a file, saving, resizing the window or opening a plugin's editor.
5. **(R1)** LINA adds no delay of its own between input and output beyond the audio device's
   buffers and what devices in the chain report (doc 09).
6. **(R1)** Recorded audio and notes are placed within one millisecond of where they were played
   relative to what was heard, using the delays the audio system reports, with a user-adjustable
   correction for interfaces that report wrongly.
   - Audio is placed by the output delay plus the input delay plus the delay being compensated
     (doc 09) plus the correction, which may be negative.
   - Notes are placed by the output delay plus the delay being compensated. The delay of a MIDI
     message on its way in is not known, and the correction moves audio only.
   - A recording keeps the delays it began with. A change of the compensated delay during a
     recording applies from the next one.
   - The delays an audio device reports cover its own buffers only, not the buffering of the
     sound server in front of it. On a current desktop a correction is therefore needed to meet
     this target until LINA can measure the round trip itself (calibration, not built). The
     correction is not kept between sessions.
7. **(R1)** Sample rates from 44.1 kHz to 192 kHz; buffer sizes from 32 to 4096 samples.
8. **(R1)** Processing uses several processor cores when tracks can be computed independently.
9. **(R1)** Clip launches, loop points, automation and notes are placed to the exact sample
   (docs 04, 05, 06 and 08), whatever the buffer size.
   - Between its points, a volume, pan or send follows its envelope on every sample, and a
     parameter of a device takes a new value every 64 samples.

## Working with the Linux audio system

1. **(R1)** On a current Linux desktop LINA produces sound on first start without the user
   configuring anything, and coexists with other applications that are playing audio.
2. **(R1)** Losing the audio device (unplugged interface, suspended laptop) does not crash LINA
   or lose work. LINA says what happened and resumes when a device is available.
3. **(R1)** MIDI devices can be connected and disconnected while LINA runs.

## Interface responsiveness

1. **(R1)** With the reference project playing, the interface draws at the display's refresh
   rate, at least 60 frames per second.
2. **(R1)** A click or key press shows its effect within 50 milliseconds.
3. **(R1)** With the large project, scrolling, zooming and editing stay interactive: at least 30
   frames per second with everything visible, and the display's full rate at ordinary zoom
   levels.
4. **(R1)** No operation blocks the interface for more than 100 milliseconds without showing
   progress and offering a way to cancel.
5. **(R1)** When stopped and untouched, LINA uses close to no processor time, so it does not
   drain a laptop battery in the background.
6. As measured on the reference machine, with other work running: the time to take one input step
   and draw the frame that shows it, median and worst, in a window of 1920 by 1080 pixels. The
   work of the graphics card and of the audio engine is not included.

   | Scenario | Reference project | Large project |
   |---|---|---|
   | Arrangement, scrolling sideways | 0.45 ms, 1.24 ms | 0.72 ms, 2.05 ms |
   | Arrangement, zooming around the pointer | 1.13 ms, 2.74 ms | 2.05 ms, 3.54 ms |
   | Arrangement, playing | 0.13 ms, 0.28 ms | 0.17 ms, 0.40 ms |
   | Arrangement, dragging a clip | 0.63 ms, 1.09 ms | 1.20 ms, 1.37 ms |
   | Whole length in sight, tracks at 4 pixels, zooming | 0.39 ms, 0.50 ms | 6.67 ms, 10.86 ms |
   | Session, every MIDI track playing a clip | 0.15 ms, 0.22 ms | 0.18 ms, 0.25 ms |
   | Both views, playing | 0.14 ms, 1.06 ms | not measured |
   | Note editor, zooming with 10,000 notes in sight | no such clip | 0.74 ms, 1.40 ms |
   | Note editor, changing 10,000 velocities at once | no such clip | 10.79 ms, 11.77 ms |

   Every frame stays within the 16.7 ms of 60 frames per second, so the interface's own share of
   rules 1 to 3 is met. At 4 pixels a track, the large project's 256 tracks do not all fit in the
   window's height.
7. As measured in the same way, for the large project with a volume lane of 1,000 points shown under
   each of its MIDI tracks (doc 06, "Automation"): medians from 0.14 to 0.63 ms a frame and 3.97 ms
   at worst, over scrolling, zooming, playing, dragging a point and showing the whole length.

## Starting and loading

1. **(R1)** From launch to a usable empty project in under 3 seconds on the reference machine.
2. **(R1)** Looking for installed plugins happens in the background. A broken plugin cannot
   prevent LINA from starting, and each plugin is examined in a way that survives its crashing.
3. **(R1)** The reference project opens in under 5 seconds, not counting the time its plugins
   take to load. Audio files are not read completely before the project is usable.

## Reliability

1. **(R1)** Losing or corrupting the user's work is the most severe class of defect, ahead of
   any audio or display problem.
2. **(R1)** Guarantees on saving, crash recovery and plugin failure are in docs 09 and 10.
3. **(R1)** Exporting the same project twice gives identical files (doc 06).
4. **(R1)** An export that fails or is cancelled leaves the file it was to replace as it was, and an
   export cannot replace the project's own files (doc 06, "Export", rules 7 and 8).

## Accessibility and display

1. **(R1)** Every command can be reached from the keyboard (doc 12).
2. **(R1)** No information is carried by colour alone (doc 05, slot states).
3. **(R1)** The interface scales cleanly on high-density displays, including fractional scale
   factors, and the user can make everything larger or smaller.
4. **(R1)** Light and dark appearance, following the desktop's setting by default.
5. **(R1)** Controls carry names and values that assistive technology can read. Full use with a
   screen reader is a goal for later, but the first release must not build in obstacles to it.
6. **(R1)** Animation is modest and respects the desktop's reduced-motion setting.

## Language

1. **(R1)** All interface text is translatable from the first release. English is the only
   language required at first.
2. **(R1)** Names of projects, tracks, clips and files can use any script.
3. **(R1)** Behaviour does not depend on the system's language settings: saved files (doc 10),
   sorting of identifiers and letter-case handling are the same everywhere.
4. Later: right-to-left layout.

## Desktop integration

1. **(R1)** Works in both Wayland and X11 sessions.
2. **(R1)** Follows the desktop's conventions for where settings, caches and user data are
   stored, for file dialogs, and for drag and drop from the file manager.
   - The application's own preferences, so far whether the metronome is on and the length of the
     count-in (doc 04), are kept in a file in the desktop's settings folder, never in a project or
     its view state. A missing file, or one holding values that are not allowed, gives the
     defaults: the metronome off and no count-in.

## Privacy

1. **(R1)** No telemetry. LINA makes no network connection that the user did not ask for.

## Open questions

1. When can a second, weaker reference machine be added?
2. Is the reference project the right size for "what a first-release user will actually make"?
3. Are 256 tracks and 10,000 clips the right ceiling to design for, or is that too generous for
   now?
