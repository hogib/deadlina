# 05 Session workflow

Status: **draft**. Stack-independent. Terms from doc 03, timing rules from doc 04, source tags
from doc 01. **(R1)** marks what the first release needs; *proposed* marks a suggestion not yet
adopted. Unless tagged otherwise, statements are `[own design]`: they describe the clip-launching
workflow common to several DAWs and hardware loopers, written for people who have not used it.

## What the session is for

The session lets a musician try combinations of loops and phrases without committing to an order.
Each track offers a column of clips; the musician picks which one plays on each track, and LINA
keeps them all in time.

## Structure

1. **(R1)** The session is a table. Columns are tracks, rows are scenes, cells are slots.
2. **(R1)** The user can add, delete, duplicate, reorder and rename scenes. Adding a scene adds
   one empty slot to every track.
3. **(R1)** Return tracks and the master track appear as columns for mixing but have no slots.
   They follow the tracks and scroll with them. Each has a header and, when the mixer is shown, a
   strip under it (doc 12, "Layout", rule 6).
4. As built, scenes can be added and deleted; duplicating, reordering and renaming them is not
   built yet.

## Slot and clip states

Every slot shows which of these states it is in, at a glance and without relying on colour alone:

| State | Meaning |
|---|---|
| Empty | No clip. |
| Stopped | Has a clip that is not playing. |
| Queued | Launch requested; waiting for the launch boundary. |
| Playing | The clip is sounding. Shows progress through the clip. |
| Stopping | Stop requested; waiting for the launch boundary. |
| Record queued | Recording requested; waiting for the launch boundary. |
| Recording | Material is being recorded into the slot. |

**(R1)** All seven states.

The states differ by shape as well as colour. A stopped clip shows a triangle, a queued one a
triangle in a box, a playing one a triangle with a progress bar, a stopping one a square with a
progress bar; a queued recording shows a diamond in a box and a running one a diamond. The two
recording states are shown in a slot that has no clip yet.

## Launching and stopping

1. **(R1)** Launching a clip puts it in the queued state. At the next launch boundary (doc 04) it
   starts playing from its start position.
2. **(R1)** A track plays one clip at a time. If another clip on the same track is playing when a
   queued clip reaches its boundary, the playing clip stops at that boundary and the new one
   starts, with no gap and no overlap.
3. **(R1)** Launching a clip that is already queued does nothing. Launching a clip that is
   already playing restarts it at the next boundary.
4. **(R1)** Each track has a stop control that stops whatever clip is playing on it at the next
   boundary. A "stop all clips" control does the same for every track.
5. **(R1)** A queued launch can be cancelled before its boundary by stopping the track.
6. **(R1)** The start of a launched clip is sample-accurate on the boundary. Interface load, disk
   activity or a slow plugin window never move it.
7. **(R1)** If the transport is stopped, launching a clip starts the transport and the clip
   starts immediately at the start marker position.
8. Later: launch modes other than "start and keep playing", such as playing only while held, or
   toggling on repeated launches.
9. Later: starting a newly launched clip at the position the previous clip had reached, instead
   of from its start, so that switching clips mid-phrase keeps the phrase position.
10. **(R1)** The controls are part of the grid. A slot that holds a clip has its launch control at
    its left. The scenes form a column at the left of the grid, each with a launch control. A row
    along the bottom holds a stop control for every track, and "stop all clips" under the scenes.

## Clip playback settings

1. **(R1)** A clip has a start position, a loop switch, and a loop start and loop length.
2. **(R1)** With the loop switch on, the clip repeats its loop range until stopped or replaced.
3. **(R1)** With the loop switch off, the clip plays once to its end and the track then falls
   silent; the slot returns to the stopped state.
4. **(R1)** A clip may override the project's launch quantisation with its own value.
5. **(R1)** Changing a playing clip's loop range takes effect without stopping the clip. The clip
   keeps the boundary it was launched on, and its position is worked out again from there, so
   what is heard may jump to the place the new loop range gives.

## Scenes

1. **(R1)** Launching a scene launches every clip in its row at the same launch boundary, using
   the project's launch quantisation. Per-clip overrides are ignored for scene launches so that
   the row starts together. *Proposed.*
2. **(R1)** For tracks whose slot in that scene is empty, launching the scene stops the clip
   currently playing on that track. A scene means "exactly this row".
3. **(R1)** After a scene is launched, the next scene becomes selected, so that repeatedly
   pressing one key walks down the rows.
4. Later: a scene may carry a tempo and time signature (doc 04).
5. **(R1)** The launch key (doc 12, principle 4) launches the selected scene, and rule 3 then
   selects the next one. With a slot selected instead, it launches the clip in that slot.

## Session and arrangement on the same track

1. **(R1)** A track plays from the session or from the arrangement, never both (doc 03, rule 4).
2. **(R1)** When a session clip starts on a track, that track's arrangement playback is
   suspended. Other tracks are unaffected.
3. **(R1)** Stopping the track's session clip leaves the track silent; it does not hand the track
   back to the arrangement by itself. `[public: unverified]` that Live behaves this way; kept
   here because it prevents arrangement material from appearing unexpectedly mid-performance.
4. **(R1)** A clearly visible "back to arrangement" control appears whenever any track is
   suspended. It exists per track and for all tracks at once. Using it resumes arrangement
   playback at the current playhead position. It takes effect at once, not at a launch
   boundary, and notes of the arrangement already under the playhead sound from that moment, as
   when playback starts inside a note (doc 08, "Playback", rule 3).
   - The control for one track is in the track's header in the session, and the control for all
     tracks sits above the grid.
5. **(R1)** The interface always makes it plain which tracks are suspended. A newcomer who hears
   silence where they expect their arrangement must be able to see why.
   - In the session, the header of a suspended track carries a striped band with the words "Back
     to arrangement", which is the track's control of rule 4.
   - As built, the arrangement does not mark suspended tracks yet.
6. **(R1)** While a track is suspended, its automation is not followed. Every automated parameter of
   the track keeps the value it had when the session took the track over, until the track is handed
   back to the arrangement; it then follows its automation again.
   - The value is taken within one displayed frame of the takeover, not on its exact sample.
   - A parameter overridden by hand (doc 06, "Automation", rule 4) keeps the hand-set value.

## Transport stop and restart

1. **(R1)** Stopping the transport stops all session clips.
2. **(R1)** LINA remembers which clips were playing when the transport stopped. Starting the
   transport again relaunches them from their start positions. "Stop all clips" clears that
   memory.
3. **(R1)** What is remembered is the clip that was sounding. A launch still waiting for its
   boundary is dropped when the transport stops, and a clip whose stop was waiting is not
   remembered.
4. **(R1)** Stopping a track while the transport is stopped forgets the clip remembered for it.
5. **(R1)** Exporting and rendering ignore the session (doc 06, "Export", rule 2): they neither
   relaunch remembered clips nor change what is remembered. They follow the automation of suspended
   tracks too.

## Editing in the session

1. **(R1)** Clips can be moved and copied between slots by dragging, duplicated, deleted,
   renamed and given a colour. Dropping a clip on an occupied slot replaces the clip there.
   - Selected clips are dragged together, by the same number of tracks and scenes, onto tracks of
     their own kind. Where one of them does not fit, they stay at the last place where all did.
   - Duplicating copies each selected clip into the next empty slot below it on its track. It
     adds no scenes; when there is no empty slot below, LINA says so.
   - As built, renaming clips and giving them a colour is not built yet.
2. **(R1)** A clip can be dragged from the session into the arrangement and the other way.
   The result is an independent copy (doc 03, rule 1). Only the clip that was grabbed is copied,
   also when several are selected.
3. **(R1)** Dropping an audio file on a slot of an audio track creates an audio clip there. Not
   built yet.
4. **(R1)** An empty MIDI clip can be created in an empty slot of a MIDI track, by double-clicking
   the slot or with a command for the selected slots. It is one bar long and loops.
5. **(R1)** Selecting a clip shows its contents in the clip editor (docs 07 and 08). This holds in
   both views when exactly one clip is selected; it does not open an editor that is hidden (doc
   12, "Layout", rule 5).
6. **(R1)** Every one of these edits is undoable.
7. **(R1)** Deleting a clip that is playing, or moving it to another slot, stops it at once; one
   that is queued is dropped.

## Recording into slots

1. **(R1)** A track must be armed to record. Arming chooses its input (doc 09).
2. **(R1)** Requesting record on an empty slot of an armed track puts the slot in the record
   queued state; recording starts at the next launch boundary of the project's launch
   quantisation, and the slot is then in the recording state. If the transport is stopped, the
   count-in (doc 04) plays first.
   - A request made while the transport is stopped starts the transport, as a launch does
     (rule 7 of "Launching and stopping"). After the count-in, recording starts on the first
     launch boundary at or after the start position, at once when the start position is one.
     The clip's length is therefore a whole number of launch quantisation units here too.
   - Stopping the transport during the count-in keeps the slot record queued for the next start.
   - A record request replaces a launch or a stop that is waiting on the same track. Requesting
     record on a slot that is already record queued changes nothing.
3. **(R1)** Requesting record on the recording slot again ends the recording at the next launch
   boundary after the one it started on. The new clip's length is therefore a whole number of
   launch quantisation units. The slot plays the new clip, looping, from that boundary: as soon
   as the clip is in the slot, it sounds where it would be had it started on the boundary. The
   recording also ends:
   - at the next launch boundary when the track is stopped; the track is then silent;
   - on the launch's boundary when another clip on the track is launched;
   - on the record's boundary when record is requested on another slot of the track, where the
     new recording starts;
   - at once on "back to arrangement";
   - where playback stopped when the transport stops; the clip is as long as what was played,
     not rounded to launch quantisation units;
   - at once when the track is disarmed. A record still queued on a disarmed track is dropped.
4. **(R1)** With launch quantisation set to none, recording starts and ends at the moment of the
   request, and the clip's length is whatever was played.
5. **(R1)** Recorded audio is written to disk as it arrives. A crash during recording loses at
   most about the last second (doc 10, "Crash recovery", rule 3).
6. Later: overdubbing more notes into a playing MIDI clip.
7. Later: recording into several armed tracks' slots in one scene with one action.
8. **(R1)** A finished recording enters the project as one undoable step, "Record". An audio
   recording becomes a clip that follows the tempo, with the tempo it was recorded at as its
   source tempo (doc 07); a MIDI recording becomes a clip of the notes and controller data played
   (doc 08). A clip recorded into a slot loops over its whole length.
9. **(R1)** An audio recording that holds nothing, because no audio reached the disk, makes no
   clip, and the slot is empty again. A slot that was waiting to play it (rule 3) stops waiting,
   and the track goes back to its arrangement. A MIDI recording always makes a clip, which is
   empty when nothing was played.
10. **(R1)** A slot waiting to play its recorded clip (rule 3) whose clip is never put in (the
    step that adds it is refused, for example because the slot was filled meanwhile) keeps
    waiting until the next request for the track, or until the transport stops.
11. **(R1)** A recording into a slot can end early, as far as it got, in the cases of doc 06,
    "Recording into the arrangement", rule 8.

## Later

- Follow actions (doc 03).
- Capturing a session performance into the arrangement: recording which clips were launched and
  when, as arrangement clips. Not in the first release; dragging clips between the views is the
  bridge until then.
- Launching from hardware controllers.

## Open questions

None open.
