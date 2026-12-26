# 09 Mixer, routing and devices

Status: **draft**. Stack-independent. Terms from doc 03, source tags from doc 01. **(R1)** marks
what the first release needs; *proposed* marks a suggestion not yet adopted. Statements are
`[own design]` unless tagged otherwise and describe mixing as it is commonly done across DAWs.

## Signal flow of a track

```
input or clip playback → clip gain → device chain → volume and pan → output
                                                          └→ sends → return tracks
```

1. **(R1)** The order above is fixed. Sends are taken after the track's volume and pan.
2. **(R1)** Every signal path is stereo. A mono file or input is played equally on both sides.
3. **(R1)** Signals between devices and tracks have ample headroom: levels above full scale
   inside the mixer do not distort. Distortion from excessive level can happen only at the final
   output, and the master meter shows when it does.
4. **(R1)** With every volume control at its default and pan centred, a clip plays at the level
   of its file. Nothing in the path changes the sound unless the user asks it to.
5. Later: sends taken before the volume control; more than two channels.

## The mixer strip

1. **(R1)** Volume, from silence to +6 dB, with the default at 0 dB.
2. **(R1)** Pan, with a centre detent. Panning keeps perceived loudness steady across the range:
   pan is a constant-power balance with unity gain at centre, so a signal panned hard to one
   side is 3 dB louder on that side and silent on the other.
3. **(R1)** Mute. A muted track keeps processing, so unmuting is instant and reverbs do not
   restart from silence.
4. **(R1)** Solo. Soloing a track silences all tracks that are not soloed. Return tracks stay
   audible so that a soloed track is heard with its send effects. Soloing a return track
   silences the other returns and the direct output of tracks that are not soloed, while their
   sends keep feeding the soloed return; soloing a track never silences returns.
   - Clicking solo on another track moves the solo there, as one undo step. Clicking it on the
     only soloed track ends the solo; on one of several, it leaves that track soloed alone.
   - With Ctrl or Shift held, a click adds the track to the soloed set or takes it out.
5. **(R1)** Arm for recording, with the input chosen on the strip. Not on the strip yet.
6. **(R1)** A level meter showing the peak level of each side as it leaves the strip, after
   volume, pan, mute and solo, with an indicator that latches when the level has exceeded full
   scale until the user clears it. The meter jumps to a new peak and falls at a steady rate. No
   peak is missed while the mixer is hidden. The marks can be cleared one by one or all at once.
   - The meter of an automated strip shows the level the automation makes. An export shows on no
     meter.
7. **(R1)** One send level per return track. Return tracks and the master have no sends.
8. **(R1)** All of these are parameters: they can be automated (doc 06) and every change is
   undoable. Mute, solo and arm are not automated in the first release.
   - The control of an automated parameter shows the value that is played, and says whether the
     parameter is automated or overridden (doc 12, principle 8).
   - A track that is muted, or silenced by solo, stays silent whatever its automation says.

## Return tracks and the master

1. **(R1)** A project can have any number of return tracks. Adding one adds a send to every
   track.
2. **(R1)** A return track has a device chain and a mixer strip but no clips.
3. **(R1)** A return track cannot send to itself. Sends from one return to another are off in the
   first release, which rules out feedback loops.
4. **(R1)** The master track has a device chain, a volume control and a meter. Everything that is
   heard and everything that is exported passes through it, except the metronome, which is heard
   without passing through it (doc 04).

## Inputs, outputs and monitoring

1. **(R1)** An audio track's input is one of the audio interface's inputs, as a mono channel or
   a stereo pair, or none.
2. **(R1)** A MIDI track's input is all connected MIDI devices, or one chosen device.
3. **(R1)** The computer keyboard can act as a MIDI input for playing notes, so that someone with
   only a laptop can play an instrument. *Proposed.*
4. **(R1)** Every track's output goes to the master.
5. **(R1)** Monitoring, per track: off, on, or automatic. Automatic means the input is heard
   while the track is armed, and gives way to clip playback when a clip plays on that track.
   - Off: the input is never heard. On: it is always heard, armed or not.
   - Automatic on an audio track: the input is heard while the track is armed, except while a
     clip sounds on the track, that is an arrangement clip under the playhead or a slot clip that
     plays. Gaps between clips, and an arrangement without clips, let the input through. Where
     hearing the input starts or stops, it fades in or out over a few milliseconds.
   - Automatic on a MIDI track: while the track is armed, what is played live always reaches the
     instrument, layered over the clips' notes (doc 08, "Playback", rules 10 to 12).
   - Input is heard during the count-in (doc 04, "Metronome") as during playback.
   - An export or any other render never hears or records input.
6. Later: routing a track's output into another track; side-chain inputs for devices; recording
   another track's or the master's output; sending tracks to separate hardware outputs; a
   separate cue/headphone output.
7. **(R1)** The audio interface's inputs are opened only when asked for, never as a side effect
   of opening its outputs: an open input may make the desktop show that the microphone is in use.
8. **(R1)** A mono input is recorded as a one-channel file and a stereo pair as a two-channel
   file. An input channel the interface does not have is silence; a stereo pair whose second
   channel the interface does not have is its first channel alone, heard on both sides and
   recorded as one channel.

## Devices

1. **(R1)** A device is either a hosted third-party plugin or a built-in device of the GRAVE
   suite (doc 17); the first release has GRAVE's tier 1.
2. **(R1)** A MIDI track's chain is one instrument followed by any number of audio effects. An
   audio track's chain is any number of audio effects.
3. **(R1)** A MIDI track with no instrument makes no sound, and the interface says so on the
   track instead of leaving the user to work it out.
4. **(R1)** Devices can be added, removed, reordered, duplicated, and moved or copied to another
   track, while the project is playing.
   - An added effect goes behind the current device of the chain. Adding an instrument to a
     track that has one replaces it, in one undo step.
   - A device moved or copied to another track goes to the end of its chain, an instrument to the
     start. An instrument goes only to a MIDI track that has none, and is not duplicated within
     its track.
   - Copying or duplicating a device copies its settings but not its automation. Moving a device
     takes its automation along (doc 06).
5. **(R1)** Each device has a bypass switch. A bypassed device passes signal through unchanged
   and without a click: the sound fades between the device and its input over 5 ms for a plugin
   and 10 ms for a built-in device.
   - A bypassed plugin keeps running, so that it is up to date when it is heard again.
   - A bypassed built-in device stands still and starts afresh when it is heard again, with its
     settings as they are by then (doc 17, "Rules every device follows", rule 9).
   - The delay of a bypassed device stays compensated, and the signal passed through is held back
     by the same delay, so bypassing moves nothing in time.
6. **(R1)** A plugin's own editor window can be opened and closed. Every plugin, with or without
   an editor, has a generic panel in the device chain listing its parameters. A built-in device
   has the same panel and no editor window.
7. **(R1)** A plugin's parameters are available for automation (doc 06). So are those of a built-in
   device.
   - Moving an automated parameter in the plugin's own window overrides its automation at once
     (doc 06, "Automation", rule 4), as far as the plugin tells of it.
8. **(R1)** A plugin's complete state is saved with the project and restored on load (doc 10).
   - What automation does to a plugin is no edit: it makes no undo step and does not make the
     project count as changed. The value a parameter has without its automation is stored in the
     project.
9. **(R1)** If a plugin used by a project is not installed, the project still opens. The device
   is shown as missing, passes audio through unchanged, and keeps its saved state so that saving
   the project again loses nothing.
   - The same holds for a built-in device that this version of LINA does not know, or that stores
     settings it does not know (doc 17, "Rules every device follows", rule 2). The device chain
     then says so, and that a newer version of LINA may play it.
10. **(R1)** Looking for and examining installed plugins is isolated from LINA: a plugin that
    crashes while being examined cannot take LINA down, and is listed as failed.
11. **(R1)** A plugin that crashes while running in a project can take LINA down with it. The
    loss is then limited to what the recovery copy does not hold (doc 10). This is the
    first-release position.
12. Later: running plugins isolated from LINA, so that a crashing or hanging plugin costs
    nothing but that plugin.
13. Later: more built-in devices (doc 17); note effects before the instrument; device groups with
    parallel chains; saving and loading device presets.
14. **(R1)** A built-in device that produces sound that cannot be played is silenced for that
    stretch and started again. The device chain says what happened and what to do, until the
    device is next changed.

## Delay compensation

1. **(R1)** Some devices delay the signal that passes through them and report by how much. LINA
   compensates across the whole mixer so that all tracks, including those going through return
   tracks, stay aligned at the master.
2. **(R1)** Automation, the metronome, the count-in and the playhead are aligned with the
   compensated audio, and recordings are placed by it (doc 11, "Audio", rule 6).
   - Automation meets the audio it was drawn against: a device or strip behind a device with a delay
     follows its envelopes that much later.
   - An export leaves out the delay before the first sound (doc 06, "Export", rule 1).
3. **(R1)** When a device's reported delay changes, compensation is updated without the user
   having to do anything.
4. **(R1)** The total delay being compensated is shown, in milliseconds and samples, because it is
   felt as lag when playing an instrument live through a heavily delayed project. The mixer
   always shows it; the transport bar shows it when it is not zero.
5. Later: an option to reduce compensation on the track being played live.

## Open questions

1. Settled: solo is one track at a time by default, and returns stay audible ("The mixer strip",
   rule 4).
2. Computer keyboard as a MIDI input in the first release: yes (proposed) or later?
3. Group tracks (also asked in doc 06): first release or later?
4. Should the first release offer any way to record what the master outputs into a new clip?
   It is the simple way to "bounce" something before track freezing exists.
5. Settled, to be moved into the rules above: value ranges are volume from silence (stored as
   -96 dB) to +6 dB; pan -1 to 1; send level from silence to 0 dB; parameter values of plugins and
   built-in devices normalised 0 to 1. Mute and solo are allowed on return tracks.
6. Settled: a track's input is stored without depending on a device being present: an audio
   input by channel number, mono or stereo; a MIDI input as "all" or one device by the name the
   system reports. A device that is missing is kept as stored.
