# 17 Built-in devices: the GRAVE suite

Status: **draft**. Stack-independent. Terms from doc 03, device rules from doc 09, source tags
from doc 01. **(R1)** marks what the first release needs; *proposed* marks a suggestion not yet
adopted. Statements are `[own design]` unless tagged otherwise.

## What the suite is for

LINA ships its own instruments and effects, so that a new project makes sound without the user
first finding and installing plugins, and so that the devices a clip-launching workflow relies on
are always there. The suite is called **GRAVE** ("GRAVE Renders Audio Via Effects").

## How the suite is delivered

1. **(R1)** Every GRAVE device runs inside LINA as a built-in device: it needs no scanning, is
   always available, and its controls are shown in the track's device chain, inside LINA's own
   window.
2. The same devices are also published as standalone plugins in the LV2, VST3 and CLAP formats,
   so that other hosts can use them. A GRAVE plugin produces the same output in another host as
   the built-in device does in LINA, for the same parameters, sample rate and input.
3. One implementation of each device's sound serves both deliveries; they differ only in how
   they are hosted.
4. In other hosts a GRAVE plugin first shows the host's generic parameter controls. Its own
   editor there comes later.
5. As built: what all devices have in common (this doc calls it the framework) and one device, the
   utility device SWAG ("The utility device as built"), inside LINA. Its controls are the generic
   parameter panel of the device chain (doc 09), and its parameters can be automated in lanes
   (doc 06). Not built: every other device, panels of the
   devices' own, the standalone plugins and presets.

## Rules every device follows

1. **(R1)** A device's parameters have stable identities that never change once released, and
   all of them can be automated (doc 06).
   - The device has a stable identity too. It does not follow the shown name, which can change. A
     project shows a device under the name it was added with.
   - A project stores a parameter's value as its place in the parameter's range. So the range, the
     scale and the number of steps belong to the identity, and never change once released.
   - A list of choices that is to grow says from its first release how many choices it can ever
     have, and that number never changes. New choices go at the end. What was stored keeps its
     meaning.
   - A later version may add parameters, and never takes one away. A new parameter's default
     leaves the device sounding as it did before: an older project does not store the parameter
     and gets the default.
   - A checked-in list of all identities guards this rule (doc 14).
2. **(R1)** A device's complete state is saved in the project and restored on load (doc 10). A
   project saved with a newer version of a device loads in an older LINA only if the older one
   knows every parameter, every choice and the state that the project stores; otherwise the device
   is shown as missing and its state kept, as for a missing plugin (doc 09).
   - Versions are not compared. The stored version only says which one was added, and settings of a
     later version may have been made since. What is stored decides.
   - State that cannot be read at all, because its file is missing or damaged, does not make the
     device missing: it plays without the state, and the device chain says so.
3. **(R1)** Changing a parameter, including by automation, never clicks or crackles.
   - A parameter reaches a new value within 10 ms, unless its device has a reason for another time.
   - What a device plays from besides its parameters, such as a wavetable, can change while it
     sounds. The change is a straight fade from the old to the new over 5 ms. The framework times
     it and keeps both in place; the device plays both and mixes them. A further change waits
     until the fade is over.
   - Doc 14 states how clicks are measured, and the limit.
4. **(R1)** A device sounds the same at every supported sample rate, within a stated tolerance,
   and its output is reproducible: the same input and parameters give the same output on every
   run. Anything random uses a fixed seed stored in the device's state.
   - The tolerance is 0.1 dB of level against 48 kHz. For noise, whose level varies by chance over
     a short time, the test allows for that chance (doc 14).
   - Random phases and random sequences come from the stored seed and are the same at every sample
     rate.
   - The output does not depend on the buffer size, but for rounding.
5. **(R1)** A device that delays its signal reports by how much, and LINA compensates (doc 09).
   The delay depends on the sample rate alone. A device whose delay would vary with its settings
   reports the longest one and always keeps to it.
6. **(R1)** A device stays within a stated processing budget on the reference machine (doc 11),
   and produces no denormal slowdowns or invalid values for any parameter setting or input,
   silence included.
   - The budgets are under "Processing budgets".
   - The framework takes invalid input for silence and holds input to at most 120 dB above full
     scale, so a device never sees either.
   - As built, denormal numbers are kept out on x86 processors only.
7. **(R1)** Each device has factory presets. Every preset is LINA's own: no preset content,
   parameter layout or factory sound is carried over from another product (doc 01). Not built; the
   format is in doc 16 ("Not built yet").
8. Each device gets a silly name under doc 01's rules, proposed with candidates and picked by the
   maintainer. The suite name is GRAVE; the flagship synthesiser is Toxins (doc 18); the gain
   and stereo tool is SWAG; the other device names are open.
9. **(R1)** The framework bypasses every device in the same way, and no device does it itself. The
   sound fades between the device and its input over 10 ms. The input is held back by the device's
   delay, so nothing moves in time, and then passes through unchanged. A device that is faded out
   stands still and costs next to nothing.
   - Notes that sound when an instrument is bypassed end there and do not start again. Notes that
     begin while it is bypassed are not heard later either. It plays the next note that starts.
   - Parameters, pitch bend, pressure and controllers that move while it is bypassed are
     remembered, and the device starts from them.
10. **(R1)** On a panic ("all sound off") an instrument is silent within 10 ms, whatever its
    releases and tails are. "All notes off" is not a panic: it lets every key go, and the notes end
    with their release.
11. **(R1)** Should a device give invalid sound all the same, the framework silences that stretch
    and starts the device again. Notes end and controllers are remembered as in rule 9. The device
    is shown as failed until it is next changed (doc 09, "Devices", rule 14).
12. **(R1)** A device states how long, at most, it sounds on after its input or its last note has
    ended, and is silent after that.
13. **(R1)** A device writes its values for people as the mixer does ("+3.0 dB", "-∞ dB", "L 30",
    "C"), and takes every value it shows when it is typed, with or without the unit.

## The devices

Tier 1 ships in the first release. Tiers 2 and 3 follow it, in that order *proposed*.

### Tier 1 (R1)

1. **Toxins, phase A**: the first stage of GRAVE's flagship wavetable synthesiser (doc 18), which
   also covers classic subtractive sounds. It is the instrument a new MIDI track starts with
   *proposed*. No separate subtractive synthesiser is built.
2. **A sample instrument and drum pads**: plays one sample across the keyboard, or one sample per
   pad for drums, with per-pad volume, pan, pitch and choke groups.
3. **An equaliser**: eight bands, each a shelf, peak or cut filter.
4. **A compressor**: threshold, ratio, attack, release, knee, makeup gain and a mix control.
5. **A reverb**: algorithmic, with size, decay, damping, pre-delay and mix.
6. **A delay**: free or tempo-synced times, feedback with filtering, ping-pong, and mix.
7. **A gain and stereo tool**: gain, pan, width, mono, phase invert and channel swap. Built, as
   **SWAG**; this doc also calls it the utility device.

### Tier 2

1. A multisample instrument (samples mapped across keys and velocities).
2. A filter with modulation (LFO and envelope follower).
3. Chorus, flanger and phaser.
4. A limiter and a gate.
5. Saturation.
6. Side-chain input for the compressor and gate (needs side-chain routing, doc 09 "Later").
7. An arpeggiator and other note effects (needs note effects in the model, doc 03 question 3).
8. A tuner and a spectrum analyser.

### Tier 3

1. Convolution reverb.
2. A vocoder.
3. Multiband dynamics.
4. Repeat and glitch effects.

Toxins' later phases (doc 18) run alongside tiers 2 and 3.

## The utility device as built

SWAG ("SWAG Widens And Gains") is an audio effect that sets level and stereo image. The order of
its parts is: invert either channel, swap the channels, width or mono, pan, gain.

| Identity | Shown as | Range | Default |
|---|---|---|---|
| `gain` | Gain | -96 to +24 dB; -96 dB is silence | 0 dB |
| `pan` | Pan | L 100 to R 100 | C |
| `width` | Width | 0 to 200 % | 100 % |
| `mono` | Mono | Off, On | Off |
| `invert-left` | Invert left | Off, On | Off |
| `invert-right` | Invert right | Off, On | Off |
| `swap` | Swap channels | Off, On | Off |

1. The device's identity `gain-stereo`, the identities in the table and their ranges are
   adopted. They can change freely only until the first release (rule 1).
2. Its shown name is SWAG. The identity does not follow the name (rule 1).
3. Gain and pan follow the mixer's laws (doc 09, "The mixer strip"): pan is a constant-power balance
   with unity gain at centre.
4. Width scales the difference of the two channels: 0 % is mono, 100 % changes nothing, 200 %
   doubles the difference. Mono is a width of 0 whatever the width is set to: before pan, both
   sides carry half the sum of the channels.
5. Every change, the switches included, is a straight ramp of 10 ms.
6. At its defaults it changes nothing, sample for sample. It has no delay, no tail and no state
   besides its parameters.
7. All its parameters can be automated. While an envelope moves, a parameter gets a new value every
   64 samples, and each is reached by the ramp of item 5, so a step in an envelope takes 10 ms to
   arrive. Playback that starts inside an envelope starts at its value, without a ramp.

## Processing budgets

The budgets are shares of one core of the reference machine (doc 11), for one
device at 48 kHz with 256-frame blocks.

| What | Budget | As measured |
|---|---|---|
| The utility device at rest | 0.05 % | about 0.01 % |
| The utility device, every parameter changed every 16 frames | 0.25 % | 0.12 to 0.2 % |
| Any other effect of tier 1 | 0.5 % | not built |
| Toxins | its own (doc 18, rule 3) | not built |

- The measured figures are medians, taken with other work running (doc 14, "Test tiers").
- At 0.5 % each, the 64 track effects of doc 11's reference project take about a third of one core.

## Open questions

1. The names of the devices that are not built yet (rule 8). The utility device is SWAG.
2. Whether Toxins is the default instrument of a new MIDI track (tier 1 item 1).
3. When the devices' own editors in other hosts are built (delivery rule 4).
4. Settled: the utility device's identities and ranges ("The utility device as built", 1).
5. Settled: the budgets ("Processing budgets").
6. Settled: the format of factory presets (rule 7).
