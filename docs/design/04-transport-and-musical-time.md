# 04 Transport and musical time

Status: **draft**. Stack-independent. Terms from doc 03, source tags from doc 01. Almost
everything here is `[own design]` built on common DAW practice; the few statements about how Live
behaves are tagged separately. **(R1)** marks what the first release needs; everything else may
come later. *Proposed* marks a suggestion not yet adopted.

## Musical time

1. **(R1)** Positions and lengths of clips, notes, automation points, warp markers and loop
   ranges are stored in musical time, not in seconds or samples. `[own design]`
2. **(R1)** Musical time is stored exactly, as whole numbers of a fixed subdivision of a beat.
   The subdivision must divide evenly by the note values users can pick from, including triplets
   and quintuplets down to 1/64 notes. No stored position is a floating-point number.
   `[own design]`
3. **(R1)** A "beat" in stored time is always a quarter note, whatever the time signature. Bars
   and beats as shown to the user are derived from the time signature map. `[own design]`
4. **(R1)** Exactness is a property of the document: what is stored, edited, saved and compared
   is exact. Playback positions are derived from the document through the tempo map and the
   sample rate and are placed to the nearest sample. The same build of LINA gives the same sample
   positions for the same project on every run; identical positions across different builds are
   a goal, not a guarantee. This follows from LINA owning the document while the playback engine
   works from a projection of it. `[own design]`
5. **(R1)** The playback engine never writes positions back into the document. No stored value
   has ever been through a conversion to seconds and back. `[own design]`
6. Sample-accurate items that are naturally in audio time (a position inside an audio file) are
   stored in samples of that file, with the file's sample rate. `[own design]`

## Tempo and time signature

1. **(R1)** A project has one tempo at any moment. The first release needs only a single
   project-wide tempo that the user can change while playing. `[own design]`
2. **(R1)** Tempo range: 20 to 300 beats per minute, with a resolution of 0.01. The upper limit
   is the one the playback engine supports without modification.
   `[own design]`
3. **(R1)** A project has one time signature at any moment; the first release needs only a single
   project-wide signature. Numerator 1 to 99, denominator 1, 2, 4, 8 or 16. *Proposed.*
   `[own design]`
4. Later: a tempo map (tempo changes placed on the arrangement) and a time signature map (changes
   at bar lines only). `[own design]`
5. Later: a scene may carry a tempo and a time signature that are applied when the scene is
   launched. `[public: unverified]` that Live offers this; the behaviour here would be specified
   in doc 05.
6. **(R1)** Tap tempo: the user taps a key or button and the tempo follows the average interval
   of the last taps. `[own design]`

## Transport states

1. **(R1)** The transport is either stopped or playing. Recording is not a third state: it is a
   property that can be on while playing (see docs 05 and 06). `[own design]`
2. **(R1)** Play starts from the start marker, a position the user sets by clicking in the
   arrangement. Stop halts playback and leaves the playhead where it stopped; a second stop returns
   the playhead to the start marker. The start marker belongs to the project's view state, not to
   its content: moving it is not an edit and adds no undo step (doc 12, principle 3).
   `[own design]`
3. **(R1)** "Continue" starts from where the playhead stopped. `[own design]`
4. **(R1)** While playing, the playhead position is reported to the interface often enough for
   smooth motion, and that reporting never delays audio. `[own design]`
5. **(R1)** Launching a clip or scene while stopped starts the transport. `[own design]`

## Loop range

1. **(R1)** The arrangement has one loop range with a start and a length in musical time, and a
   switch. When the switch is on and the playhead reaches the end of the range, it jumps to the
   start without a gap or a click. `[own design]`
2. **(R1)** Clips in the session are not affected by the arrangement loop range; they loop by their
   own settings (doc 05). `[own design]`
3. Later: punch-in and punch-out points for recording into a range. `[own design]`

## Metronome

1. **(R1)** A metronome that can be switched on and off while playing, with an accent on the
   first beat of each bar. It is routed so that it is heard but never ends up in an export.
   `[own design]`
2. **(R1)** Count-in before recording: none, 1 bar, 2 bars or 4 bars. `[own design]`
3. **(R1)** The metronome clicks on every beat of the time signature, a beat being the note value
   of its denominator (a quarter note in 4/4, an eighth note in 6/8). The first beat of each bar
   has a higher and louder click than the other beats. A click is a short tone that dies away
   within a few hundredths of a second. Clicks fall on the exact samples of their beats, whatever
   the buffer size, and sound only while the transport plays. `[own design]`
4. **(R1)** The clicks are added to the output after the master track, past every device and
   volume control of the project. They are held back by the delay being compensated (doc 09,
   "Delay compensation", rule 2), so that they are heard with the beats they mark. They are never
   part of an export or any other render. `[own design]`
5. **(R1)** The count-in plays when playback starts with the arrangement record switch on and at
   least one track armed (doc 06), or with a recording into a slot waiting for the start (doc 05).
   Otherwise playback starts at once. `[own design]`
6. **(R1)** During the count-in the clicks play whether the metronome is switched on or not.
   Input is heard as each track's monitoring says, including what is played live on MIDI tracks
   (doc 09); clips wait. Playback and recording then start exactly on the start position, and the
   last click rings on into the music. `[own design]`
7. **(R1)** The count-in's clicks count from the bar the start position lies in: a count-in for a
   start one beat into a bar begins one beat into its own first bar, so the accents stay on the
   bar lines and the last click leads straight into the start. `[own design]`
8. **(R1)** Stopping the transport during the count-in ends it, and no click sounds after the
   stop. A recording into a slot that was waiting for that start waits for the next one.
   `[own design]`
9. **(R1)** Whether the metronome is on, and the length of the count-in, are preferences of the
   application, the same for every project. They are kept between sessions in the desktop's
   settings folder (doc 11, "Desktop integration") and never stored in a project or its view
   state. The arrangement record switch is not kept: it is off whenever LINA starts.
   `[own design]`

## Quantisation grids

Two different things are called quantisation. This doc names them apart.

1. **(R1) Launch quantisation** decides when a launched clip or scene actually starts. Values:
   none, 8 bars, 4 bars, 2 bars, 1 bar, 1/2, 1/4, 1/8, 1/16, 1/32. The project has a default; a
   clip may override it. *Proposed* value list. `[own design]`
2. **(R1)** Launch boundaries are counted from the start of the arrangement, on the bar grid given
   by the time signature. With launch quantisation of 1 bar, a launch requested during bar 7
   takes effect at the start of bar 8. `[own design]`
3. **(R1)** A launch requested exactly on a boundary takes effect on that boundary, not the
   next. `[own design]`
4. **(R1) Edit snapping** decides where dragged or drawn items land in an editor. It is a
   property of each editor view, follows the zoom level by default, and can be fixed to a value
   or switched off. It never changes what launch quantisation does. `[own design]`
   - Following the zoom, the snap is the finest step at least 12 pixels wide. The steps are the
     1/64, 1/32, 1/16 and 1/8 notes that are shorter than the beat, the beat of the time
     signature, one bar, and 2, 4, 8 and so on up to 1024 bars.
   - Commands fix the snap at the next finer or coarser step than the one in use, switch it off,
     and make it follow the zoom again. Each editor shows its current snap. Holding Alt during a
     drag or a double-click bypasses it (doc 12, principle 6).
   - As built, the arrangement and the note editor each have a snap of their own, which is not
     saved. Triplet and quintuplet steps are not built yet.
5. **(R1) Note quantisation**: a command that moves the start of each selected note to the
   nearest line of a chosen grid. The first release has it in this basic form (doc 08).
   `[own design]`
6. Later: quantising by a chosen strength, quantising note ends and warp markers, and
   swing/groove templates. `[own design]`

## Tempo changes while playing

1. **(R1)** Changing the tempo while playing takes effect immediately and without a gap. MIDI
   clips follow because their content is in musical time. The playhead keeps its musical
   position; a note sounding at the change runs on to its end at the new tempo, and no note
   restarts (doc 08, rule 9). `[own design]`
2. **(R1)** Audio clips set to follow the tempo are time-stretched to stay in musical time; audio
   clips not set to follow it keep their original speed and drift against the grid (doc 07).
   `[own design]`

## Open questions

1. Should gradual tempo changes (ramps) exist when the tempo map arrives, or only steps?
2. Should launch quantisation "none" be offered at all in the first release? It is the setting
   most likely to confuse someone new to clip launching.
