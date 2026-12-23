# 17 Built-in devices: the GRAVE suite

Status: **draft**. Terms are from doc 03, device rules from doc 09, source tags from doc 01.
**(R1)** marks what the first release needs. Items marked *proposed* are suggestions waiting for a
yes or no. Statements are `[own design]` unless tagged otherwise. Decisions recorded here were made
by the project owner on 2026-12-23.

## What the suite is for

LINA ships its own instruments and effects, so that a new project makes sound without the user
first finding and installing plugins, and so that the devices a clip-launching workflow relies on
are always there. The suite is called **GRAVE** ("GRAVE Renders Audio Via Effects"). This replaces
the decision of 2026-11-13 that the first release has no built-in devices (doc 02).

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

## Rules every device follows

1. **(R1)** A device's parameters have stable identities that never change once released, and
   all of them can be automated (doc 06).
2. **(R1)** A device's complete state is saved in the project and restored on load (doc 10). A
   project saved with a newer version of a device loads in an older LINA only if the older one
   knows every parameter; otherwise the device is shown as missing and its state kept, as for a
   missing plugin (doc 09).
3. **(R1)** Changing a parameter, including by automation, never clicks or crackles.
4. **(R1)** A device sounds the same at every supported sample rate, within a stated tolerance,
   and its output is reproducible: the same input and parameters give the same output on every
   run. Anything random uses a fixed seed stored in the device's state.
5. **(R1)** A device that delays its signal reports by how much, and LINA compensates (doc 09).
6. **(R1)** A device stays within a stated processing budget on the reference machine (doc 11),
   and produces no denormal slowdowns or invalid values for any parameter setting or input,
   silence included.
7. **(R1)** Each device has factory presets. Every preset is LINA's own: no preset content,
   parameter layout or factory sound is carried over from another product (doc 01).
8. Each device gets a silly name under doc 01's rules, proposed with candidates and picked by the
   project owner. The suite name is GRAVE; the flagship synthesiser is Toxins (doc 18); the other
   device names are open.

## The devices

Tier 1 ships in the first release. Tiers 2 and 3 follow it, in that order *proposed*.

### Tier 1 (R1)

1. **Toxins, phase A**: the first stage of GRAVE's flagship wavetable synthesiser (doc 18), which
   also covers classic subtractive sounds. It is the instrument a new MIDI track starts with
   *proposed*. Decided 2026-12-23: no separate subtractive synthesiser is built.
2. **A sample instrument and drum pads**: plays one sample across the keyboard, or one sample per
   pad for drums, with per-pad volume, pan, pitch and choke groups.
3. **An equaliser**: eight bands, each a shelf, peak or cut filter.
4. **A compressor**: threshold, ratio, attack, release, knee, makeup gain and a mix control.
5. **A reverb**: algorithmic, with size, decay, damping, pre-delay and mix.
6. **A delay**: free or tempo-synced times, feedback with filtering, ping-pong, and mix.
7. **A gain and stereo tool**: gain, pan, width, mono, phase invert and channel swap.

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

## Open questions

1. The device names (rule 8).
2. Whether Toxins is the default instrument of a new MIDI track (tier 1 item 1).
3. When the devices' own editors in other hosts are built (delivery rule 4).
