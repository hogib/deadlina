# 18 Toxins: the flagship wavetable synthesiser

Status: **draft**. Stack-independent. Terms from doc 03, device rules from doc 17, source tags
and the rules for reference products from doc 01. **(R1)** marks what the first release needs;
*proposed* marks a suggestion not yet adopted.

## What Toxins is

Toxins is GRAVE's flagship instrument (doc 17): a wavetable synthesiser meant to stand with the
best commercial ones. Its reference product is Xfer Records' Serum 2: Toxins is a functional
counterpart, offering the same kinds of sound-design tools, with LINA's own design, interface,
sound engine and content. LINA is not affiliated with Xfer Records, and Toxins is not a copy of
Serum 2: nothing of the reference product's code, presets, wavetables, interface graphics or text
is used (doc 01, "Other reference products"). The name is an antidote joke and contains no part of
the reference product's name.

Toxins is built in phases. Phase A ships in the first release as GRAVE's tier-1 synthesiser, so no
separate simpler synthesiser is built; later phases grow the same instrument.

For orientation, the reference product offers three main oscillators that can each be a
wavetable, sample, multisample, granular or spectral oscillator, plus a sub and a noise oscillator
`[manual: UG p.39]` `[manual: WN p.4]`; two filters `[manual: UG p.133]`; four envelopes and up to
ten LFOs `[manual: UG pp.183, 188]`; eight macros `[manual: UG p.206]`; a 64-slot modulation
matrix `[manual: UG p.209]`; thirteen effects in three racks `[manual: UG pp.152-153]`; an
arpeggiator and a clip sequencer `[manual: UG pp.219, 244]`. Independent reviews describe the
same structure `[public: Truss 2025]` `[public: Kirn 2025]`.

## How this spec is written

1. The detailed spec is written from permitted sources only: the reference product's public
   manual and marketing for facts about what it offers (restated in our own words), independent
   public material, and DSP literature for how to build it.
2. Every statement carries a source tag. The feature lists below were first drafted from an AI
   assistant's recall and tagged `[public: unverified]`. Stage 0 checked them
   against the sources listed under "Sources" at the end of this doc; a statement that could not
   be checked keeps the `[public: unverified]` tag (doc 01, "Use of AI assistants").
3. Where Toxins deliberately does something differently, the statement says so and is tagged
   `[own design]`. Every range, default and parameter name of Toxins is `[own design]` unless a
   tag says otherwise: the reference product's parameter layout is not carried over (doc 01).
4. Presets of the reference product are not read or imported: their format has no independent
   public description, and reading it would mean taking the product apart.
5. Tags use short keys. `[manual: UG p.N]` is page N of the reference product's user guide and
   `[manual: WN p.N]` page N of its "what's new" guide; `[public: <key>]` and
   `[literature: <key>]` name an entry under "Sources", which gives author, title and URL.
6. A `[literature]` tag names only a work read in full while writing this spec. Where a method
   needs a reference that was not read, the tag is `[literature: to find]`.

## Rules

Toxins follows every rule of doc 17 ("Rules every device follows"), and also:

1. **(R1)** No audible aliasing. At 48 kHz, for any note up to the top of
   the 88-key range, any frame, any wavetable position and any shaping warp (sync, pinch, lean,
   squeeze, mirror, flip), every aliased component of an oscillator's output that lands between
   20 Hz and 20 kHz stays at least 90 dB below the output's strongest component. With a
   cross-modulation warp the limit is 60 dB, for FM and PM at an index of 2 radians or less and
   for AM and RM at any amount. Aliases outside 20 Hz to 20 kHz are not counted. It is measured
   on one held note by offline render: one unison voice, steady parameters, filter and effects
   off, the spectrum taken over at least one second.
2. **(R1)** Modulation is applied smoothly at audio rate: a modulated parameter never steps
   audibly, however fast the source.
3. **(R1)** Processing budget. Playing the benchmark patch ("Phase A in
   detail", "Benchmark patch") on the reference machine at 48 kHz with 256-frame blocks
   (doc 11), Toxins takes at most a quarter of one core with no warp or with shaping warps only,
   and at most half a core with a cross-modulation warp active.
4. **(R1)** Wavetables in the common WAV layout other synthesisers write, with fixed-size frames
   and the frame-size marker chunk that public sources describe (the vendor's own and independent
   ones, doc 01), can be imported, as can any WAV file cut into frames.
5. **(R1)** Every factory wavetable and preset is LINA's own (doc 17 rule 7).

## Phases

The lists say which capabilities each phase brings. A tag on an item records where the reference
product offers that capability; how Toxins provides it is in "Phase A in detail".

### Phase A (R1)

1. Two wavetable oscillators, each with a wavetable position, level, pan, coarse and fine tune,
   and start phase with optional randomisation `[manual: UG pp.29, 41-45, 57]`. The reference
   has three `[manual: UG p.39]`; the third is phase B. Each oscillator can also run
   free, keeping its phase from note to note `[manual: UG p.44]`, and can ignore the played
   note `[manual: UG p.35]`.
2. Smooth or stepped movement through a wavetable's frames `[manual: UG p.45]`.
3. A sub oscillator with simple shapes `[manual: UG pp.124-126]`, and a noise oscillator with
   white, pink and brown noise, a stereo spread and a tone control `[manual: UG pp.129-130]`. The
   reference's noise oscillator is a sample player with its own pitch `[manual: UG pp.128-132]`;
   Toxins' phase A noise is generated, has no pitch, and sample noise is phase B `[own design]`.
4. One warp mode at a time on each wavetable oscillator `[own design]`, ten modes: sync with
   adjustable softness, symmetric and asymmetric bend, pulse-width squeeze, mirror, polarity flip,
   and frequency, phase, amplitude and ring modulation from the other oscillator, the sub or the
   noise `[manual: UG pp.50-56]`. The reference offers two warp slots per oscillator
   `[manual: UG p.48]` `[manual: WN p.7]`.
5. Unison of up to 16 voices per oscillator `[manual: UG p.45]` with detune amount and range,
   a choice of detune spacing, a level balance between centre and side voices, stereo width,
   octave layering, and a spread of wavetable position and warp amount across the voices
   `[manual: UG pp.46-48]`. Loudness stays even as voices are added `[manual: UG p.45]`.
6. Per-source output routing: each oscillator goes to the filter, straight to the effects, past
   the filter and effects, or nowhere while still usable as a modulator `[manual: UG p.31]`
   `[manual: UG p.145]`.
7. One filter per voice `[manual: UG p.133]` with low-pass, high-pass, band-pass, notch, peak
   and comb types `[manual: UG pp.135-137]`: the first four at 12 and 24 dB per octave, and a
   ladder low-pass `[manual: UG p.135]`. Controls are cutoff, resonance, drive, key tracking, a
   left-right cutoff offset and a dry-wet mix `[manual: UG pp.141-143]`. The reference also
   offers 6 and 18 dB slopes and many more types `[manual: UG pp.135-139]`; those are phase B.
8. Four envelopes, the first fixed to amplitude, each with attack, hold, decay, sustain and
   release, curved segments, times in milliseconds or note values, and a per-envelope choice to
   retrigger under legato `[manual: UG pp.183-186]`.
9. Eight LFOs `[own design]` with drawable shapes, tempo-synced or free
   rates with triplet and dotted values, free-running, retriggered and one-shot modes with a
   loop-back point, a choice of per-voice or shared, start phase, delay, fade-in and smoothing
   `[manual: UG pp.188-193]`. The reference has up to ten `[manual: UG p.188]`.
10. Eight macro controls, which can also be modulation destinations `[manual: UG p.206]`.
11. A modulation matrix: any source to any continuous parameter, assigned by dragging or in the
    matrix, with amount, polarity, a response curve, a second source that scales the amount,
    and a lag per assignment `[manual: UG pp.187, 194-196, 209-212]`.
12. Voicing: polyphonic with a voice limit, voice-stealing priority and a one-voice-per-pitch
    option; mono and legato; glide with a curve, optional glide from silence, and glide time
    scaled by interval `[manual: UG pp.215-218]`.
13. Performance sources: velocity and key position through drawable response curves, release
    velocity, modulation wheel, pitch bend, channel and polyphonic aftertouch, two random values
    per note, a value that alternates per note, and a constant `[manual: UG pp.201-205, 210-211]`.
14. An effects rack built from GRAVE tier-1 devices (EQ, compressor, reverb, delay) plus
    distortion and chorus, in an order the user sets `[own design]`. The reference's rack runs
    on the summed output of all voices, in any order and with repeats `[manual: UG pp.152, 159]`.
15. Concert pitch and parameter smoothing settings `[manual: UG pp.319-320]`.
16. Factory wavetables generated by LINA, wavetable import (rule 4), and factory presets
    `[own design]`.

### Phase B

1. A third wavetable oscillator `[manual: UG p.39]`, and two warp modes at once on each
   oscillator `[manual: UG p.48]` `[manual: WN p.7]`.
2. The remaining warp modes: drawn and preset remapping of the cycle, quantise, odd/even
   balance, low- and high-pass filtering, distortion and folding shapes, phase distortion from
   the oscillator itself, and cross-modulation from a filter `[manual: UG pp.51-56]`.
3. A second filter, in series or in parallel with the first `[manual: WN p.2]`
   `[manual: UG pp.31, 149]`, with the reference's further slopes and filter families
   `[manual: UG pp.135-139]`.
4. A wavetable editor: drawing, formulas, harmonic and phase editing, morphing between frames
   by crossfade or spectrally, and turning audio into wavetable frames `[manual: UG pp.274-299]`;
   rendering a warp sweep or a played note into a new wavetable `[manual: UG p.324]`.
5. Ten LFOs, as in the reference `[manual: UG p.188]`, with path, chaotic (two attractor types)
   and sample-and-hold LFO types `[manual: UG p.191]`, and modulation of individual LFO points
   `[manual: UG pp.198-200]`. An envelope follower `[own design]`, though the reference manual
   describes none; it stays in phase B.
6. Oscillators and filters as audio-rate modulation sources `[manual: UG pp.208, 210]`.
7. Per-voice character: a short per-voice step sequence of modulation values and per-voice
   random offsets of pan, detune, cutoff and envelope times `[manual: UG pp.316-318]`; global
   time scaling of envelopes and LFOs `[manual: UG p.318]`.
8. Oscillator tuning by harmonic number or by ratio to another oscillator `[manual: UG p.30]`.
9. Sample-based noise with its own pitch, one-shot or looping `[manual: UG pp.128-132]`.
10. More effects (flanger, phaser, a widening "dimension" effect, frequency shifter, multiband
    compression, convolution) `[manual: UG pp.161-176]`, band and mid/side splitters
    `[manual: UG pp.177-181]`, and two effect buses fed by per-source send levels
    `[manual: UG pp.146, 153]`.
11. Per-note expression (MPE) `[manual: UG pp.313-314, 325-326]`.
12. Toxins' own editor in other hosts (doc 17 delivery rule 4) `[own design]`.

### Phase C

1. Further oscillator types: a sample, a multisample, a granular and a spectral oscillator
   `[manual: UG pp.58, 68, 85, 104]`.
2. An arpeggiator and a clip sequencer inside the instrument `[manual: UG pp.219, 244]`, with
   the key, scale, transpose and swing settings they use `[manual: UG pp.267-269]`.
3. Key and velocity ranges per oscillator, for splits and layers `[manual: UG pp.269-273]`.
4. Oversampling quality settings `[manual: UG p.319]`, including a higher setting used only when
   rendering offline `[manual: UG p.315]`.
5. Microtuning from tuning files and from a shared tuning source `[manual: UG pp.320-321]`.

## Phase A in detail

### Conventions

1. A parameter has a stable identity, a range, a default and a unit; all continuous parameters
   are automatable and modulatable (doc 17 rule 1) `[own design]`.
2. Internally every continuous parameter also has a normalised value from 0 to 1. Modulation
   amounts are fractions of that normalised range, so an amount of 100 % sweeps the whole range
   `[own design]`.
3. Pitch follows twelve-tone equal temperament with A4 (MIDI note 69) at the concert pitch:
   frequency is concert pitch times 2 to the power (note − 69) / 12 `[own design]`.
4. Times are in milliseconds or, where stated, in note values that follow the project tempo;
   switching unit picks the nearest value in the new unit `[manual: UG p.185]`.
5. "Per voice" means one instance for each sounding note; "global" means one instance for the
   whole device. The table at the end of this section lists which is which.

### Signal flow

1. Each voice runs, in order: oscillator A, oscillator B, the sub and the noise; the filter; the
   amplifier shaped by envelope 1 `[own design]`.
2. Each source has an output setting `[manual: UG p.31]`, restated for Toxins `[own design]`:
   - **Filter**: into the voice's filter, then the amplifier and the effects rack.
   - **Rack**: past the filter, into the amplifier and the effects rack.
   - **Direct**: past the filter and the effects rack, through the amplifier, to the output.
   - **Off**: silent, but still available as a cross-modulation source (warp, see below).
3. New patches send oscillator A to the filter and the other sources to the rack, with the
   filter switched off `[manual: UG p.31]`; a switched-off filter passes its input unchanged
   `[own design]`.
4. All voices are summed in stereo. The rack processes the sum of the Filter and Rack paths;
   the Direct path joins after the rack `[manual: UG pp.31, 159]`. Master volume is last
   `[own design]`.

### Wavetable oscillators

1. A wavetable holds 1 to 256 frames, each one cycle of 2048 samples `[manual: UG p.38]`.
2. **Table**: which wavetable the oscillator plays (factory or imported) `[own design]`.
3. **Scan**: position in the table, 0 to 1, shown as a frame number from 1 to the frame count
   `[own design]`. With one frame, scan has no effect `[own design]`.
4. **Scan mode**: *stepped* plays the nearest frame; *smooth* crossfades between the two
   neighbouring frames in proportion to the position `[manual: UG p.45]` `[own design]`. Stepped
   changes of frame are crossfaded over 2 ms so they do not click `[own design]`.
5. **Transpose**: −48 to +48 semitones, whole steps. **Fine**: −100 to +100 cents. **Bend**:
   −48 to +48 semitones, continuous, meant for modulation and wide sweeps. The three add
   `[own design]`. The reference splits pitch into octave, semitone, fine and continuous coarse
   controls `[manual: UG p.29]`.
6. **Key tracking**: on (default) follows the played note, glide and pitch bend; off plays MIDI
   note 0's pitch, so the oscillator can serve as a slow modulator `[manual: UG p.35]`. With key
   tracking off, pitch bend still applies `[manual: UG p.36]`.
7. **Start phase**: 0 to 360 degrees, where the cycle starts on a new note `[manual: UG p.41]`.
   **Phase randomness**: 0 to 100 %; each new note, and each unison voice, adds a random offset
   up to that fraction of a cycle `[manual: UG p.42]`. Random values come from the device's
   seeded generator (doc 17 rule 4) `[own design]`. They follow from the stored seed alone and
   are the same at every sample rate `[own design]`.
8. **Phase mode**: *restart* (default) applies start phase and randomness on every note;
   *free* keeps running from the previous note's phase `[manual: UG p.44]`. In mono legato
   playing the phase never restarts `[own design]`.
9. **Level**: −inf to +6 dB, default 0 dB. **Pan**: full left to full right, equal-power law
   `[own design]`.
10. **Output**: Filter, Rack, Direct or Off (see "Signal flow") `[own design]`.

### Warp

One warp mode and one amount per oscillator in phase A `[own design]`. Shaping modes change how
the oscillator reads its frame within each cycle; cross-modulation modes combine it with another
source `[manual: UG pp.49-56]`. Unless stated, the amount runs 0 to 1 and 0 means no change.

1. **Order**: scan and frame interpolation pick the cycle, then the warp acts on it, then unison
   detune and level apply per unison voice `[own design]`. Warp amount and scan can be spread
   across unison voices (see "Unison").
2. **Sync**: the frame is read by an internal oscillator that restarts with every cycle of the
   main oscillator; the amount raises its pitch from 1 to 16 times the main pitch (0 to 48
   semitones, exponential), so harmonics move while the pitch stays `[manual: UG p.50]`
   `[own design]`. **Softness**, 0 to 1, blends from a hard restart to a reversing (mirrored)
   restart `[manual: UG p.50]` `[literature: Kleimola 2010]` `[literature: Roth 2026]`.
3. **Pinch**, −1 to +1: bends each half of the cycle towards its middle (positive) or towards its
   edges (negative); 0 is unchanged `[manual: UG p.50]`.
4. **Lean**, −1 to +1: bends the whole cycle to the left (negative) or right (positive)
   `[manual: UG p.50]`.
5. **Squeeze**: plays the whole cycle in the first part of the period and holds its end value
   for the rest; the amount shortens the active part from the full period to 5 % of it
   `[manual: UG p.50]` `[own design]`.
6. **Mirror**: plays the cycle forwards in the first half of the period and backwards in the
   second, an octave-like change that is always audible; the amount leans each half as Lean does
   `[manual: UG p.51]`.
7. **Flip**: inverts the polarity of the cycle from a point onwards; the amount sets that point
   from the end of the cycle (0, no change) to its start `[manual: UG p.50]` `[own design]`.
8. **FM**: linear frequency modulation from the chosen source; the carrier keeps oscillating
   correctly when its instantaneous frequency goes below zero (through-zero)
   `[manual: UG pp.54-55]`. The amount sets the index, 0 to 8 radians `[own design]`.
9. **PM**: phase modulation from the chosen source, index 0 to 8 radians
   `[manual: UG p.55]` `[own design]`.
10. **AM**: amplitude modulation, the amount blending from the plain signal to full unipolar
    modulation `[manual: UG p.56]` `[own design]`.
11. **RM**: ring modulation, the amount blending from the plain signal to full bipolar
    multiplication `[manual: UG p.56]` `[own design]`.
12. **Cross-modulation source** (FM, PM, AM, RM): the other wavetable oscillator, the sub or the
    noise of the same voice `[manual: UG pp.54-56]`. The source sounds only if its output is not
    Off and its level is up; as a modulator it is taken before its level and pan, so turning it
    down leaves the modulation unchanged `[manual: UG p.54]` `[own design]`. The modulator is
    the source's centre unison voice, so unison on the modulator does not multiply the cost
    `[own design]`.
13. **Later modes**: phase B adds warp modes, so the list of modes says from its first release how
    many it can ever have (doc 17 rule 1) `[own design]`. How many is set in stage 1, before the
    release.
14. **Changing the mode** changes the warped frames the oscillator plays from ("Methods", "Warp",
    2), not only a value. The change is a fade as in "LFOs and smoothing", 2 `[own design]`.

### Unison

1. **Voices**: 1 to 16 per oscillator `[manual: UG p.45]`. Each counts towards the processing
   budget (rule 3) but not towards the voice limit, which counts notes `[own design]`.
2. **Detune**: 0 to 1, how far the voices spread in pitch. **Detune range**: the pitch distance
   of the outermost voices at full detune, 0 to 48 semitones, default 1 semitone
   `[manual: UG p.48]` `[own design]`. Detune follows a taper that gives fine resolution at
   small settings `[literature: Szabo 2010]` `[own design]`.
3. **Spacing**: how the voices sit between the outermost pair `[manual: UG pp.46-47]`, restated:
   *even* (equal steps in pitch), *dense centre* (unequal steps clustered near the centre),
   *widening* (steps grow towards the edges), *narrowing* (steps shrink towards the edges) and
   *random* (positions drawn per note from the seeded generator) `[own design]`.
4. **Centre balance**: 0 to 1, the level of the centre voice (two centre voices when the count
   is even) against the side voices; 0.75 gives all voices equal level `[manual: UG p.48]`.
   Below that the centre dominates, above it the sides do `[own design]`.
5. **Level compensation**: total loudness stays roughly constant as voices are added
   `[manual: UG p.45]`; Toxins scales the sum by the inverse square root of the summed voice
   power weights `[own design]`.
6. **Width**: 0 to 1, how far the voices spread across the stereo field; voices alternate sides,
   and the most detuned voices sit furthest out `[manual: UG p.47]` `[own design]`. Width acts
   before the oscillator's pan `[own design]`.
7. **Scan spread** and **warp spread**: −1 to +1; each voice's scan position or warp amount is
   offset in proportion to its detune position, so several frames or warp depths sound at once
   `[manual: UG p.48]`.
8. **Octave layering**: off; voices alternately an octave up; up one and two octaves; up an
   octave and a fifth; centre voices an octave down; centre voices two octaves down
   `[manual: UG p.47]`.
9. **Phase**: each unison voice gets its own random start-phase offset when phase randomness is
   above zero, which avoids the sweeping sound of voices that all start together
   `[manual: UG pp.42-43]` `[literature: Szabo 2010]`.

### Sub oscillator

1. **Shape**: sine, rounded square, triangle, saw, square, or 25 % pulse
   `[manual: UG pp.125-126]` `[own design]` (pulse width).
2. **Transpose** −48 to +24 semitones, default −12; **Bend** −48 to +48 semitones, continuous
   `[manual: UG p.124]` `[own design]`.
3. **Start phase**, **phase mode** (restart or free), **level**, **pan** and **output** as for
   the wavetable oscillators `[manual: UG p.127]` `[own design]`.
4. The sub has no unison and no warp `[own design]`.

### Noise oscillator

1. **Colour**: white, pink (−3 dB per octave) or brown (−6 dB per octave) `[manual: UG p.130]`.
2. **Stereo**: 0 to 1, from identical left and right (mono) to fully independent channels
   `[manual: UG p.129]`.
3. **Tone**: −1 to +1; negative values roll off highs, positive values roll off lows, 0 is flat
   `[manual: UG p.129]` `[own design]`.
4. **Level**, **pan** and **output** as for the other sources `[own design]`.
5. Each voice's noise starts from its own seeded state, so a held chord is not the same noise on
   every note `[manual: UG p.131]` `[own design]`.

### Filter

1. One filter per voice, off in a new patch `[manual: UG pp.31, 133]`. The sources whose output
   is Filter feed it.
2. **Type** `[manual: UG pp.135-137]`, Toxins' own set `[own design]`:
   - low-pass, high-pass, band-pass and notch, each at 12 or 24 dB per octave;
   - peak (a resonant boost around the cutoff);
   - ladder low-pass, 24 dB per octave, with built-in saturation;
   - comb, with positive or negative feedback, tuned so its lowest peak sits at the cutoff.
3. **Cutoff**: 20 Hz to 20 kHz, logarithmic, default 20 kHz for low-pass types and 20 Hz for
   high-pass `[own design]`. After modulation and key tracking the effective cutoff is held
   between 5 Hz and 45 % of the sample rate `[own design]`.
4. **Resonance**: 0 to 1. Ladder and comb reach self-oscillation near 1; the other types stay
   just short of it `[own design]`.
5. **Drive**: 0 to 24 dB of gain into the filter, with level compensation after it, adding
   saturation in the ladder type and soft clipping before the others `[manual: UG p.142]`
   `[own design]`.
6. **Key tracking**: 0 to 200 %, default 0. At 100 % the cutoff moves one octave per octave of
   played pitch, following the first key-tracked oscillator's pitch including glide, or the note
   if none tracks `[manual: UG p.141]`; the 0 to 200 % range is `[own design]`.
7. **Stereo offset**: −1 to +1; positive values raise the right channel's cutoff and lower the
   left's, up to one octave each way `[manual: UG p.143]` `[own design]`. This makes the voice
   path stereo from the filter on `[own design]`.
8. **Mix**: 0 (dry) to 1 (filtered), default 1. **Level**: −inf to +12 dB `[manual: UG p.143]`.

### Amplifier

1. Envelope 1 sets each voice's level; a voice ends when envelope 1 finishes its release
   `[manual: UG p.185]` `[own design]`.
2. **Voice level**: −inf to +6 dB, after envelope 1; velocity reaches it only through the matrix
   `[own design]`. The init patch has no velocity routing; the reference offers a one-step way to
   add one `[manual: UG p.214]`, and Toxins offers the same from the matrix `[own design]`.

### Envelopes

1. Four envelopes per voice; envelope 1 is the amplifier envelope and is always active, and all
   four can modulate any destination `[manual: UG pp.183-185]`.
2. Stages: **attack**, **hold**, **decay**, **sustain** level, **release**
   `[manual: UG p.186]`. Attack, hold, decay and release run 0 to 30 s, logarithmic; sustain
   runs 0 to 1 `[own design]`. A zero attack still ramps over 0.5 ms so it does not click
   `[own design]`.
3. **Attack curve**, **decay curve**, **release curve**: −1 to +1 each, from strongly
   exponential through straight (0) to the opposite bend `[manual: UG p.186]` `[own design]`.
4. **Timing**: decay and release last their set time whatever the levels they move between
   (constant time) `[own design]`; this keeps tempo-synced envelopes on the beat.
5. **Retrigger**: a new attack starts from the envelope's current level, not from zero
   `[own design]`.
6. **Legato**: with mono legato on, envelopes do not restart on overlapping notes; a per-envelope
   switch inverts that, so the envelope restarts anyway `[manual: UG p.185]`.
7. **Defaults**: envelope 1 attack 1 ms, hold 0, decay 1 s, sustain 1, release 50 ms; envelopes
   2 to 4 attack 1 ms, hold 0, decay 500 ms, sustain 0, release 50 ms `[own design]`.

### LFOs

1. Eight LFOs `[own design]`; the reference has up to ten `[manual: UG p.188]`. Each outputs a shape
   value from 0 to 1; the matrix decides whether it acts one-sided or around a centre (see
   "Modulation matrix") `[own design]`.
2. **Shape**: a drawn curve of up to 64 points over one cycle, each segment straight, curved or
   held, with a grid for snapping and step drawing `[manual: UG pp.189-192]` `[own design]`.
   Toxins ships its own preset shapes (sine, triangle, ramps, square, steps) `[own design]`.
3. **Rate**: free, 0.01 to 100 Hz; or synced, from 1/64 note to 32 bars, with triplet and
   dotted variants `[manual: UG p.192]` `[own design]`.
4. **Mode**: *free* runs regardless of notes; *retrigger* restarts at each note; *one-shot*
   plays one cycle from each note and stops, or loops back to a chosen point while the note is
   held `[manual: UG p.191]`.
5. **Scope**: *per voice* (default) or *shared*, one LFO for all voices `[manual: UG p.191]`.
6. **Transport lock**: when on, a synced or free LFO takes its phase from the song position, so
   playback repeats exactly; when off, it runs on from where it was `[manual: UG pp.192-193]`.
7. **Start phase** 0 to 360 degrees; **delay** 0 to 10 s before the shape begins; **fade-in**
   0 to 10 s during which the output moves from the shape's first value to the full shape
   `[manual: UG pp.192-193]`.
8. **Smooth**: 0 to 1, rounding off jumps in the drawn shape `[manual: UG p.193]`
   `[own design]` (0 to 50 ms).
9. **Direction**: forward, reverse or ping-pong `[manual: UG p.191]`.

### Macros and performance sources

1. **Macros**: eight global controls, 0 to 1. A macro is a modulation source and also a
   destination, so one macro can scale another `[manual: UG p.206]`.
2. **Velocity** and **key position** each pass through a drawable response curve, a straight
   line by default `[manual: UG pp.202-205]`. Key position follows glide when its glide option
   is on `[manual: UG pp.202, 204]`.
3. Also available `[manual: UG pp.210-211]`: release velocity, modulation wheel, pitch bend
   (centred), channel aftertouch, polyphonic aftertouch, two independent random values per note,
   a value that alternates between 0 and 1 on successive notes, and a constant.
4. **Pitch bend range**: up and down set separately, 0 to 48 semitones, default 2 `[own design]`;
   the reference manual gives no range outside per-note expression.
5. The sustain pedal holds released notes until the pedal is lifted `[own design]`.

### Modulation matrix

1. 64 slots `[manual: UG p.209]`. Each slot has `[manual: UG pp.210-212]`:
   - **source**, any of the sources above, the envelopes and the LFOs;
   - **source curve**, −1 to +1, bending the source's response, 0 straight;
   - **amount**, −100 % to +100 %; a negative amount inverts the source;
   - **polarity**, one-sided (0 to 1) or centred (−1 to +1);
   - **destination**, any continuous parameter of the voice or of the device;
   - **scaling source** (optional), which multiplies the slot's output, with its own curve and
     an invert switch, so that, for example, the mod wheel sets how much an LFO acts;
   - **lag up** and **lag down**, 0 to 2 s, slewing the slot's output;
   - **bypass**.
2. **Summing** `[own design]`: a destination's value is its base value plus the sum of every
   active slot's output, all in normalised units, held between 0 and 1. Slot output is
   amount × curve(source in its polarity range) × curve(scaling source, inverted if set).
3. **Per voice and global** `[own design]`: per-voice sources acting on per-voice destinations
   act separately in each voice. A per-voice source acting on a global destination (an effect,
   the master volume, a macro) uses the value of the most recently started voice; the reference
   behaves comparably, retriggering such modulation with each new note `[manual: UG p.159]`.
4. **Assignment by dragging** creates a slot; a destination whose range is centred (pan, fine
   tune) gets centred polarity, others one-sided `[manual: UG p.196]`. Dragging never creates an
   amount that would push the destination past its range from its current value
   `[manual: UG p.314]` `[own design]` (the reference makes this a preference).
5. Mode switches, wavetable choice and other discrete settings are not modulation destinations
   `[own design]`.

### Voicing

1. **Mode**: poly (default) or mono `[manual: UG p.216]`.
2. **Voice limit**: 1 to 32 notes, default 8 `[own design]`; unison voices do not count
   `[own design]`. The reference counts unison voices in its displayed voice total
   `[manual: UG p.216]`.
3. **Steal priority**, when a new note exceeds the limit `[manual: UG p.217]`: release the
   oldest note (default), the newest, the lowest, the highest, or the quietest. A stolen voice
   fades out over 3 ms rather than stopping `[own design]`.
4. **One voice per pitch**: a repeated pitch reuses its voice instead of stacking a second
   `[manual: UG p.217]`.
5. **Mono**: one note sounds; a new note re-pitches the sounding voice `[manual: UG p.216]`.
   Releasing it returns to the most recent note still held `[own design]`.
6. **Legato** (mono only): overlapping notes do not restart envelopes and LFOs `[manual: UG p.216]`.
   The reference also gives legato an effect in poly mode `[manual: UG p.216]`; Toxins does not in
   phase A `[own design]`.
7. **Glide time**: 0 to 10 s `[manual: UG p.218]` `[own design]`. **Glide curve**: −1 to +1;
   positive leaves the old pitch quickly and slows into the new, negative the reverse
   `[manual: UG p.218]`. **Glide from silence**: when on, a note glides from the last pitch even
   if no note is held `[manual: UG p.218]`. **Scaled glide**: when on, the set time applies to an
   octave and smaller intervals are faster, larger ones slower `[manual: UG p.218]`.
8. Glide applies in poly mode too, each new voice gliding from the last played pitch
   `[manual: UG p.217]` `[own design]`.

### Effects rack

1. One stereo rack, global, after the summed voices `[manual: UG p.159]`.
2. Up to eight slots in the order the user sets, the same device allowed more than once
   `[manual: UG p.152]` `[own design]` (eight). Each slot has a bypass `[manual: UG p.157]`.
3. Devices: GRAVE's tier-1 equaliser, compressor, reverb and delay (doc 17), and a distortion
   and a chorus that Toxins ships until GRAVE's tier-2 saturation and chorus exist `[own design]`.
4. Every continuous effect parameter is a modulation destination `[manual: UG p.159]`.
5. A slot whose device delays its signal reports that delay through Toxins (doc 17 rule 5)
   `[own design]`. The framework does not support this yet: as built, a device's delay does not
   vary with its settings.

### Global settings

1. **Master volume**: −inf to +6 dB, default 0 dB `[own design]`.
2. **Concert pitch**: 415 to 466 Hz for A4, default 440 Hz `[manual: UG p.320]` `[own design]`.
3. **Smoothing**: on by default; off removes the smoothing of automation and control changes for
   exact stepped automation `[manual: UG pp.319-320]`. Modulation smoothing (rule 2) stays on
   `[own design]`.
4. **Random seed**: stored with the device state (doc 17 rule 4) `[own design]`.

### Wavetables and import

1. Toxins plays frames of 2048 samples `[manual: UG p.38]`; a wavetable of other frame size is
   resampled to 2048 on import `[own design]`.
2. **The common WAV layout**. The vendor's own public description may be used (doc 01, "Other
   reference products").
   - The file is an ordinary RIFF WAVE file: a sequence of chunks, each a four-character
     identifier, a four-byte little-endian length, the data, and a pad byte when the length is
     odd; a `fmt ` chunk describes the samples and a `data` chunk holds them
     `[literature: Kabal WAVE]`. Other chunks may come before or after the data
     `[literature: Kabal WAVE]`.
   - The sample data is the frames end to end, mono, every frame the same length
     `[manual: UG pp.38, 285]`; up to 256 frames `[manual: UG p.38]`. The reference's own files
     hold 2048-sample frames `[manual: UG p.285]` `[public: Duda 2018]`.
   - An extra chunk with the identifier `clm ` (the letters c, l, m and a space) marks the file
     as a wavetable `[public: Duda 2018]` `[public: Surge XT manual]`. In files seen it sits
     between the `fmt ` and `data` chunks `[public: Synthstrom 2022]`.
   - The chunk's data is text. Characters 1 to 3 are `<!>`; characters 4 to 7 are the frame
     length as four decimal digits, zero-padded (the vendor names 0064 to 8192 as the intended
     range); character 8 is a space; characters 9 to 16 are eight flag digits; a space and free
     text naming the writing software follow. An example is `<!>2048 01000000` followed by a
     name `[public: Duda 2018]`.
   - Flag 1 (character 9) says how frames between the stored ones should be made: 0 none, 1
     linear crossfades, 2, 3 or 4 a kind of spectral morph `[public: Duda 2018]`; the reference
     computes such frames when it loads the file instead of storing them `[manual: UG p.38]`.
   - Flag 2 (character 10) marks the vendor's own factory tables, and other writers are asked
     to leave it 0. Flags 3 to 8 are unused `[public: Duda 2018]`.
   - The vendor's reader looks only at the first ten characters, the marker, length, space and
     first two flags `[public: Duda 2018]`. The public sources do not say how many in-between
     frames flag 1 asks for.
3. Frame lengths seen in practice include 2048, common in software, and 256, common in modular
   hardware tools `[public: KVR 2018]`.
4. **Import rules** `[own design]`:
   - The importer reads the `clm ` chunk if present, wherever it sits, and takes the run of
     digits after `<!>` as the frame length, so lengths written with fewer or more than four
     digits are also read. It reads flag 1 if present and ignores everything after it.
   - Flag 1 sets the imported table's default scan mode: 0 gives stepped, 1 to 4 give smooth.
     Toxins does not build in-between frames in phase A; spectral morphing comes with the
     wavetable editor in phase B.
   - Frame lengths from 32 to 8192 samples are accepted; others are refused with a message.
   - Without the chunk, the user picks a frame length (default 2048, matching the default other
     readers assume `[public: Synthstrom 2022]`).
   - The frame count is the sample count divided by the frame length; a trailing partial frame is
     dropped, and frames beyond 256 are dropped with a notice.
   - 8-, 16-, 24- and 32-bit integer and 32-bit float data at any sample rate are accepted. A stereo
     file is mixed to mono `[own design]`; the reference splits channels between oscillators instead
     `[manual: UG p.291]`.
   - When Toxins writes wavetables (with the editor, phase B), it writes the `clm ` chunk in
     this layout with its own name in the free text and flag 2 left at 0, as the vendor asks
     `[public: Duda 2018]`.
   - Imported wavetables are saved with the project (doc 10), so the project reopens without the
     original file.
5. **Factory wavetables** are generated by LINA's own tools (rule 5) `[own design]`.

### Per voice or global

| Part | Scope |
|---|---|
| Oscillators, sub, noise, unison, warp | per voice |
| Filter, amplifier, envelopes | per voice |
| LFOs 1 to 8 | per voice or shared, set per LFO |
| Velocity, key, release velocity, per-note random, poly aftertouch | per voice |
| Macros, mod wheel, pitch bend, channel aftertouch, alternating value | global |
| Modulation matrix | evaluated per voice for per-voice destinations, once for global ones |
| Effects rack, master volume, concert pitch, smoothing, seed | global |

All rows `[own design]`; the reference's filters are per voice `[manual: UG p.133]` and its
effects global `[manual: UG p.159]`.

### Benchmark patch

The patch rule 3 is measured with. Every setting is `[own design]`.

1. **Notes**: eight notes held together, C2, G2, C3, E3, G3, B3, D4 and G4, velocity 100,
   all started on the same sample and held for 11 s.
2. **Oscillators A and B**: both on, both with output Filter, playing the same factory
   wavetable of 256 frames, scan mode smooth. Transpose 0 on A and +7 on B, fine 0.
3. **Unison**: 16 voices on each oscillator, detune 0.3, detune range 1 semitone, spacing even,
   centre balance 0.75, width 1, scan spread 0.5, warp spread 0.5, octave layering off, phase
   randomness 100 %.
4. **Sub and noise**: off.
5. **Warp**, in three variants:
   - *none*: no warp on either oscillator;
   - *shaping*: sync on both oscillators, softness 0.5, amount 0.5;
   - *cross-modulation*: oscillator A on FM from oscillator B at an index of 2 radians, and
     oscillator B on sync as in the shaping variant.
6. **Filter**: ladder low-pass, cutoff 1 kHz, resonance 0.5, drive 6 dB (so the doubled
   sample rate runs), key tracking 50 %, stereo offset 0, mix 1.
7. **Envelopes**: envelope 1 attack 1 ms, hold 0, decay 1 s, sustain 1, release 50 ms;
   envelope 2 attack 1 ms, decay 500 ms, sustain 0.2, release 200 ms.
8. **LFOs**: LFO 1 per voice, retrigger, triangle at 0.5 Hz; LFO 2 per voice, free, sine at
   0.25 Hz. LFOs 3 to 8 unused.
9. **Matrix**: LFO 1 to scan of A and of B, amount 100 %, centred; LFO 2 to warp amount of A
   and of B, amount 50 %, centred (in the variants with warp); envelope 2 to cutoff, amount
   50 %; velocity to voice level, amount 50 %.
10. **Effects rack**, in this order: equaliser with four bands active; compressor at ratio 4:1
    with its threshold set so it reduces gain; chorus; delay, ping-pong, 1/8 note at 120 BPM,
    feedback 50 %; reverb, size 0.7, mix 30 %. Distortion not in the rack.
11. **Measurement**: offline, one thread, 256-frame blocks at 48 kHz. Processor time is
    averaged over the 10 s after the first second and divided by the audio time rendered; the
    result is compared with rule 3's limit for the variant.

## Methods

How phase A is built. The method is LINA's choice in every case `[own design]`; the tags name the
literature each method rests on.

### Pitch and phase

1. Each oscillator keeps a phase from 0 to 1 and adds frequency ÷ sample rate to it every sample,
   wrapping at 1; the phase is held in double precision `[literature: Redmon 2012e]`.

### Band-limited wavetable playback

1. A single table read faster for higher notes folds its upper harmonics back below the Nyquist
   frequency `[literature: Redmon 2012a]`. So each frame is stored as a set of versions
   ("levels"), each keeping only the harmonics that stay below the Nyquist frequency over the
   pitch range the level serves. Levels are made by
   transforming the frame to harmonics, removing the upper ones and transforming back
   `[literature: Redmon 2012c]` `[literature: Redmon 2012e]`.
2. The oscillator picks the level for its current pitch. Rule 1 does not allow the common
   compromise of letting the top harmonics of a level alias slightly when the level is played up
   to an octave higher `[literature: Redmon 2012c]`; levels are therefore spaced more closely than
   an octave, and a level keeps only harmonics that stay below Nyquist at the top of its range
   `[own design]`. The spacing is set in stage 1 by measuring against rule 1.
3. Switching level abruptly removes harmonics in one step, which can be heard as a tick; the
   oscillator crossfades between neighbouring levels across each level's range
   `[literature: Redmon 2012d]`.
4. Samples are read with linear interpolation between table entries. Interpolation error falls
   about 20 dB per doubling of table length, so each level is stored oversampled enough that the
   error stays below rule 1's limit `[literature: Redmon 2012e]` `[literature: Redmon 2018]`;
   the factor is set in stage 1 by measurement `[own design]`.
5. Smooth scan reads both neighbouring frames at the same level and crossfades them
   `[own design]`.

### Warp

1. **Shaping modes** (sync, pinch, lean, squeeze, mirror, flip) are functions applied to the
   oscillator's phase before the frame is read, or to the read value, within one cycle
   `[literature: Kleimola 2010]`:
   - sync multiplies the phase by the sync ratio and wraps it at 1; soft sync reverses the
     direction of reading instead of wrapping `[literature: Kleimola 2010]`, and softness blends
     the two `[own design]`;
   - pinch maps each half of the cycle through a power curve that meets the half's ends;
     the exponent is 2 to the power (−4 × amount) `[own design]`;
   - lean maps the whole cycle through one such power curve `[own design]`;
   - squeeze divides the phase by the active fraction and holds at 1 past it `[own design]`;
   - mirror reads the phase forwards to 1 over half the period and back to 0 over the other
     half, a triangular phase signal `[literature: Kleimola 2010]`, then applies lean to each
     half `[own design]`;
   - flip negates the read value from the flip point to the end of the cycle `[own design]`.
2. These functions create discontinuities and sharp corners, which alias if applied to the
   playing signal directly `[literature: Kleimola 2010]` `[literature: Brandt 2001]`. Because each
   one turns a cycle into another cycle of the same pitch, Toxins applies it to the frame itself,
   finely sampled, and band-limits the result into levels like any frame `[own design]`. Warped
   frames are computed on a grid of warp amounts and cached; playback interpolates between the
   two nearest grid amounts `[own design]`. The grid step and cache size are set in stage 1.
3. For sync the band-limited spectrum of the warped cycle can be computed exactly from the
   frame's harmonics, for hard and mirrored restarts, by a linear map between the two sets of
   harmonic coefficients `[literature: Roth 2026]`. Its cost grows with the square of the
   harmonic count `[literature: Roth 2026]`, so it suits the cached grid, not per-sample use.
4. **Cross-modulation modes** depend on another running source, so they cannot be cached. FM and
   PM are computed as phase modulation of the carrier by the modulator, which spreads sidebands
   either side of the carrier `[literature: Puckette 2006]`; FM integrates the modulator into the
   phase increment, PM adds it to the phase directly, and through-zero FM lets the increment go
   negative `[own design]`. AM and RM multiply the outputs `[own design]`. Sidebands pushed past
   the Nyquist frequency alias, and oversampling is the basic remedy for a wavetable oscillator
   `[literature: Redmon 2012d]`, so these modes run at twice the sample rate and are filtered
   back down, with a higher factor if stage 1 measurement shows rule 1's 60 dB limit is missed
   `[own design]`; the down-sampling filter design is `[literature: to find]`.

### Unison

1. Each unison voice is a full oscillator voice with its own phase, detune, pan, scan offset and
   warp offset `[own design]`.
2. A voice's detune position runs from −1 to +1 by the spacing law; its pitch offset is position
   × detune range × taper(detune) `[own design]`. The *dense centre* spacing uses unequal steps
   of the kind measured on a classic seven-voice supersaw, normalised to the outermost voice
   `[literature: Szabo 2010]`.
3. Centre balance follows the shape measured there: the centre voice falls linearly and the
   side voices rise along a parabola as the balance increases `[literature: Szabo 2010]`; the
   curve constants are Toxins' own, set so that 0.75 gives equal levels `[own design]`.
4. Random start phases per voice and per note are drawn from the seeded generator
   `[literature: Szabo 2010]` `[own design]`.

### Sub and noise

1. The sub's shapes are single-frame wavetables played by the band-limited engine
   `[literature: Redmon 2012e]` `[own design]`.
2. White noise comes from a seeded pseudo-random generator `[own design]`. Pink noise filters
   white noise through a fixed low-order filter that approximates a 3 dB per octave fall
   `[literature: Smith SASP pink noise]`. Fixed coefficients give that slope at one sample rate
   only, so the filter is redesigned per rate or run at a fixed internal rate, decided in stage 1
   `[own design]`; the redesign method is `[literature: to find]`. Brown noise integrates white
   noise through a leaky integrator `[own design]`.
3. The tone control is a one-pole low-pass (negative settings) or the input minus a one-pole
   low-pass (positive settings) `[literature: Redmon 2012b]`.

### Filter

1. The 12 dB types are a state-variable filter solved by trapezoidal integration, which gives
   low-pass, band-pass, high-pass, notch and peak outputs from one structure, stays stable under
   audio-rate cutoff modulation, and is tuned by the tangent of π × cutoff ÷ sample rate
   `[literature: Simper 2013]`. Resonance sets the damping term `[literature: Simper 2013]`.
2. The 24 dB types cascade two such stages `[own design]`; the split of resonance between the
   stages is `[literature: to find]`.
3. The ladder is four one-pole low-pass stages in series with negative feedback from the last
   stage to the input; the feedback gain is the resonance, and each stage saturates with a
   hyperbolic-tangent shape `[literature: Levien 2013]`. It runs at twice the sample rate when
   drive is above zero, because the saturation creates harmonics that would alias
   `[literature: Levien 2013]` `[own design]`.
4. The comb is a feedback comb filter: the output delayed by one period of the cutoff frequency,
   scaled by the feedback, is added to the input; feedback stays below 1 in magnitude for
   stability `[literature: Smith PASP comb]`. The fractional part of the delay uses first-order
   allpass interpolation, which keeps the loop gain flat `[literature: Smith PASP interpolation]`.
5. Drive's soft clipping before the non-ladder types also runs at twice the sample rate
   `[own design]`.

### Envelopes

1. Each segment approaches a target just beyond its end level through a one-pole recursion and
   switches stage when it crosses the end level; how far beyond the target lies sets the curve,
   from near-exponential (close) to near-straight (far) `[literature: Redmon 2013b]`. The
   opposite bend mirrors that shape `[own design]`.
2. The stage logic is the usual gate-driven state machine: idle, attack, hold, decay, sustain,
   release `[literature: Redmon 2013a]`; Toxins adds the hold stage `[own design]`.
3. Coefficients are recomputed from the time, the curve and the distance left, so a segment
   lasts its set time from any starting level `[own design]`.

### LFOs and smoothing

1. An LFO is a phase accumulator reading its drawn shape; smoothing passes the output through a
   one-pole low-pass whose time constant the smooth control sets `[literature: Redmon 2012b]`.
2. Parameter changes from the interface and from automation pass through a one-pole smoother of
   about 10 ms `[literature: Redmon 2012b]` `[own design]` (time); discrete changes crossfade over
   5 ms `[own design]`. GRAVE's framework times that crossfade and keeps the old and the new
   wavetables and warped frames in place; Toxins plays both and mixes them (doc 17 rule 3).
3. Modulation is evaluated every 16 samples and interpolated linearly in between; pitch, level
   and cross-modulation depth are evaluated every sample `[own design]`. Stage 1 confirms by
   offline render that no modulated parameter steps audibly (rule 2).

### Glide

1. Glide moves pitch in semitones from the old note to the new over the glide time; the curve
   bends that path; scaled glide multiplies the time by the interval in octaves `[own design]`.

## Interface

1. Inside LINA, Toxins has its own full panel in the device chain: a view of the wavetable and the
   current position, the oscillators, the filter, the modulation sources with their shapes, the
   modulation matrix, and the effects rack. The visual design is LINA's own (doc 01, "Visual and
   interaction design").
2. Assigning modulation by dragging from a source to a control, with the amount shown on the
   control, is the main way to modulate `[own design]`.

## Delivery plan

1. **Stage 0, the spec.** Verify the phase A list against permitted sources, fill in the detail
   (ranges, defaults, curves, warp formulas from DSP literature), and record the result here for
   the maintainer to review. Done; the phase A spec is adopted.
2. **Stage 1, the phase A sound engine**, on GRAVE's framework (doc 17), which is built, tested by
   offline render against the rules above and the rule tests every device passes.
3. **Stage 2, the phase A panel** inside LINA.
4. **Stage 3, factory content**: generated wavetables and the first presets.
5. **Stage 4, export** as LV2, VST3 and CLAP plugins with GRAVE's other devices, first with the
   host's generic controls.
6. Phases B and C follow the first release, each with its own stages.

## Open questions

1. Settled: no licensed copy of the reference product is available, so none is observed. The spec
   rests on public sources, and where they are silent the behaviour is LINA's own design.
2. **Factory presets.** The maintainer is expected to design the preset library, to be confirmed
   before stage 3. Generated patches cover the basics until then.

## Sources

### Reference product (source type 1)

- **UG**: Xfer Records, *Serum 2 User Guide*, plug-in version 2.0.18, manual version 1.0.3,
  27 April 2025. https://xferrecords.com/manual/serum-2 (PDF).
- **WN**: Xfer Records, *What's New in Serum 2*, manual version 1.0.0, 17 March 2025.
  https://static.xferrecords.com/Serum%202%20What's%20New.pdf
- **Duda 2018**: Steve Duda of Xfer Records (forum name "bitcrusher"), posts of 26 and
  31 December 2018 in the KVR thread "Wavetable file format?", describing the `clm ` chunk.
  https://www.kvraudio.com/forum/viewtopic.php?p=7264746

### Independent public material (source type 2)

- **Truss 2025**: Si Truss, review of Serum 2, MusicRadar, 24 May 2025.
  https://www.musicradar.com/music-tech/plugins/a-copy-of-serum-might-be-the-smartest-investment-any-budding-producer-makes-xfer-serum-2-review
- **Kirn 2025**: Peter Kirn, "Serum 2: wavetable champ becomes much more in huge, free update",
  CDM, 17 March 2025. https://cdm.link/serum-2/
- **Surge XT manual**: Surge Synth Team, *Surge XT User Manual*, technical reference,
  "Wavetable". https://surge-synth-team.org/surge-xt/manual/technical-reference/#wavetable
- **Synthstrom 2022**: forum post by user "Door", "Using wavetables for granular synthesis on
  the Deluge", Synthstrom forums, June 2022. https://forums.synthstrom.com/discussion/comment/20279
- **KVR 2018**: forum thread "Wavetable file format?", KVR Audio, December 2018 to March 2019;
  cited under this key only for posts by developers of other products; the vendor's own posts
  are cited as Duda 2018.
  https://www.kvraudio.com/forum/viewtopic.php?p=7264746

### Literature (source type 3), each read in full

- **Redmon 2012a**: Nigel Redmon, "A wavetable oscillator—Part 1", EarLevel Engineering.
  https://www.earlevel.com/main/2012/05/04/a-wavetable-oscillator-part-1/
- **Redmon 2012b**: Nigel Redmon, "A one-pole filter", EarLevel Engineering.
  https://www.earlevel.com/main/2012/12/15/a-one-pole-filter/
- **Redmon 2012c**: Nigel Redmon, "A wavetable oscillator—Part 2", EarLevel Engineering.
  https://www.earlevel.com/main/2012/05/08/a-wavetable-oscillator-part-2/
- **Redmon 2012d**: Nigel Redmon, "A wavetable oscillator—Part 3", EarLevel Engineering.
  https://www.earlevel.com/main/2012/05/09/a-wavetable-oscillator-part-3/
- **Redmon 2012e**: Nigel Redmon, "A wavetable oscillator—end notes", EarLevel Engineering.
  https://www.earlevel.com/main/2012/11/18/a-wavetable-oscillator-end-notes/
- **Redmon 2013a**: Nigel Redmon, "Envelope generators—ADSR Part 1", EarLevel Engineering.
  https://www.earlevel.com/main/2013/06/01/envelope-generators/
- **Redmon 2013b**: Nigel Redmon, "Envelope generators—ADSR Part 2", EarLevel Engineering.
  https://www.earlevel.com/main/2013/06/02/envelope-generators-adsr-part-2/
- **Redmon 2018**: Nigel Redmon, "Wavetable signal to noise ratio", EarLevel Engineering.
  https://www.earlevel.com/main/2018/09/22/wavetable-signal-to-noise-ratio/
- **Brandt 2001**: Eli Brandt, "Hard sync without aliasing", Proc. ICMC 2001.
  https://www.cs.cmu.edu/~eli/papers/icmc01-hardsync.pdf
- **Kleimola 2010**: Jari Kleimola, Victor Lazzarini, Joseph Timoney, Vesa Välimäki,
  "Phaseshaping oscillator algorithms for musical sound synthesis", Proc. SMC 2010.
  https://mural.maynoothuniversity.ie/4100/1/SMC2010.pdf
- **Roth 2026**: Jonas Roth, Domenic Keller, Oscar Castañeda, Christoph Studer, "Alias-free
  oscillator synchronization via additive synthesis", Proc. DAFx26. https://arxiv.org/pdf/2608.27648
- **Szabo 2010**: Adam Szabo, "How to emulate the super saw", BSc thesis, KTH, 2010.
  https://adamszabo.com/internet/adam_szabo_how_to_emulate_the_super_saw.pdf
- **Simper 2013**: Andrew Simper, "Solving the continuous SVF equations using trapezoidal
  integration and equivalent currents", Cytomic, 2013, revised 2016.
  https://cytomic.com/files/dsp/SvfLinearTrapOptimised2.pdf
- **Levien 2013**: Raph Levien, "A matrix approach to the Moog ladder filter", 2013.
  https://levien.com/ladder.pdf
- **Smith PASP comb**: Julius O. Smith III, *Physical Audio Signal Processing*, "Feedback comb
  filters". https://ccrma.stanford.edu/~jos/pasp/Feedback_Comb_Filters.html
- **Smith PASP interpolation**: Julius O. Smith III, *Physical Audio Signal Processing*,
  "Delay-line interpolation", "Linear interpolation" and "First-order allpass interpolation".
  https://ccrma.stanford.edu/~jos/pasp/Delay_Line_Interpolation.html
- **Smith SASP pink noise**: Julius O. Smith III, *Spectral Audio Signal Processing*, "Example:
  synthesis of 1/F noise (pink noise)".
  https://ccrma.stanford.edu/~jos/sasp/Example_Synthesis_1_F_Noise.html
- **Puckette 2006**: Miller Puckette, *The Theory and Technique of Electronic Music*, sections
  "Frequency and phase modulation" and "Phase modulation and FM".
  https://msp.ucsd.edu/techniques/latest/book-html/node79.html
- **Kabal WAVE**: Peter Kabal, "Wave file specifications", Audio File Format Specifications,
  MMSP Lab, McGill University, updated 2022-09-27.
  https://www.mmsp.ece.mcgill.ca/Documents/AudioFormats/WAVE/WAVE.html
