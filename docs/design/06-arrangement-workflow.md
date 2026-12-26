# 06 Arrangement workflow

Status: **draft**. Stack-independent. Terms from doc 03, timing rules from doc 04, source tags
from doc 01. **(R1)** marks what the first release needs; *proposed* marks a suggestion not yet
adopted. Unless tagged otherwise, statements are `[own design]` and describe timeline editing as
it is commonly done across DAWs.

## What the arrangement is for

The arrangement is where a piece gets its final order. Clips sit at fixed positions on tracks and
play from left to right. It is also what gets exported.

## Structure and navigation

1. **(R1)** Tracks are rows, time runs left to right, with a ruler showing bars and beats.
2. **(R1)** Zoom horizontally around the pointer; scroll in both directions; resize track height.
   - All tracks have the same height. Commands make them taller or shorter, down to an overview
     in which a track is 4 pixels high at the usual size.
   - As built, tracks cannot be given heights of their own yet.
   - Automation lanes ("Automation", rule 1) are as high as the tracks, but never lower than a track
     at its usual height.
3. **(R1)** An option makes the view follow the playhead during playback. Any manual scroll
   pauses following until playback restarts or the user re-enables it. The option is off at
   first. As built, only scrolling sideways pauses it; scrolling up and down does not.
4. **(R1)** Clicking in the arrangement sets the start marker (doc 04). A click in the ruler or on
   an empty part of a lane puts it on the nearest snap line; in a lane the click also clears the
   selection. Setting it is not an edit (doc 04, "Transport states", rule 2).
5. Later: named markers the user can jump between.

## Tracks

1. **(R1)** Add, delete, duplicate, reorder, rename and colour tracks. These are the same tracks
   as the session's columns; a change in one view is a change in both.
2. Later: group tracks (doc 03, open question 2).

## Clips in the arrangement

1. **(R1)** Clips on one track do not overlap (doc 03, rule 3). Placing or moving a clip so that
   it covers part of another removes the covered part of the other clip. The underlying audio
   file or notes outside the covered part are not affected.
   - A clip inside the covered stretch is removed, and a clip that reaches into it from either
     side is trimmed to its edge. A clip that spans the whole stretch is cut in two: the part
     before stays where it is, and the part after plays on from where it would have been.
   - Clearing the stretch and placing the new clip are one undo step.
   - Moving, copying, duplicating, trimming and creating clips all follow this rule.
2. **(R1)** Operations on one or several selected clips: move (also across tracks of the same
   kind), trim the start or end, split at a position, duplicate, copy and paste, delete, rename,
   colour.
   - Duplicates of the selected clips are placed directly after the end of the last one, with the
     distances between them kept.
   - As built, trimming acts on the clip whose end is dragged only. Splitting, copy and paste,
     renaming and giving a colour are not built yet.
3. **(R1)** Trimming an audio clip only changes which part of the file is heard; it can be
   trimmed back out again. Nothing in the arrangement modifies audio files on disk.
   - The end of an audio clip that does not loop goes no further than the end of its region: there
     is nothing to play past it.
   - Trimming the start leaves what is still heard where it was in time, and goes back no further
     than the start of the clip's content. It changes the clip's position, length and content
     start in one step, so a clip that follows closely does not stand in the way.
4. **(R1)** Extending the end of a clip whose loop switch is on repeats its loop range to fill
   the new length. *Proposed.*
5. **(R1)** Every audio clip edge gets a very short automatic fade so that cuts do not click.
   As built: 2 ms in and out. An edit that changes a clip while it plays crossfades
   from the old clip to the new over the same 2 ms.
6. **(R1)** Dropping an audio file on an audio track creates a clip at the drop position. Not
   built yet.
7. **(R1)** An empty MIDI clip can be created over a selected time range on a MIDI track. As built,
   double-clicking an empty part of a MIDI track's lane creates a looping clip of one bar at the
   snap line before the pointer; creating one over a time range waits for time ranges
   ("Selection", rule 2).
8. **(R1)** Edit snapping (doc 04) applies to all of the above and can be bypassed while
   dragging with a modifier key.
9. Later: user-adjustable fades and crossfades between adjacent audio clips.
10. Later: operations on time itself across all tracks (insert silence, delete time, duplicate
    time).

## Selection

1. **(R1)** Clips can be selected individually, by rubber band, and by extending with a modifier.
2. **(R1)** A time range can be selected on one or several tracks. Operations then apply to the
   part of each clip inside the range, splitting at the range edges where needed. Not built yet.
3. **(R1)** A command sets the loop range to the current selection. Not built yet.
4. **(R1)** Clips and automation points are never selected at the same time: selecting one kind lets
   go of the other. Select all takes the points of every lane shown while points are selected, and
   the clips otherwise.

## Automation

1. **(R1)** Any parameter of a mixer strip or device on a track can have one envelope in the
   arrangement, shown in a lane under the track.
   - The parameters are volume, pan, the level of each send, and those of the track's devices. Mute,
     solo and arm have no automation (doc 09, "The mixer strip", rule 8).
   - Showing a track's lanes gives one for each automated parameter, or one for the volume when
     there is none. Further lanes can be added and single ones hidden, and each lane's header
     chooses the parameter it shows. Hiding a lane changes nothing about its automation. A command
     shows or hides the lanes of all tracks.
   - Which lanes are shown is not saved with the project.
   - Return tracks and the master have no rows in the arrangement and so no lanes; those come later.
     An envelope that a project holds for one of them is followed.
2. **(R1)** An envelope is a list of points in musical time joined by straight segments. Points
   can be added, moved and deleted, with edit snapping.
   - A segment is straight in the parameter's own unit, which is decibels for volume and sends.
     Before the first point the first point's value holds, and after the last the last's. Two points
     at one time are a step.
   - A double-click on an empty place of a lane adds a point; the first one makes the envelope, and
     deleting the last one removes it. The first point on a device's parameter also stores the value
     the parameter has without automation, in the same undo step.
   - Points are selected, dragged, copied, duplicated and deleted as clips are (doc 12, principle
     6), across several lanes at once. The arrow keys move them in time only.
   - Besides the grid, a point's own old time and value draw it while it is dragged. The time and
     the value it has now are written beside the pointer.
   - A lane of volume or of a send gives the top 80 % of its height to the levels from -30 dB up,
     and the rest to those below, down to silence.
   - A lane of a stepped parameter takes only the parameter's own values. A list of choices fills
     the lane from the first choice to the last. A point above the last choice is drawn and played
     as the last.
3. **(R1)** During playback the parameter follows its envelope. Stepped parameters (switches,
   choices) change at the point, without interpolation.
   - A step of volume, pan or a send starts at its point and takes 5 ms, so that it does not click.
     A segment shorter than 5 ms is played as such a step, from its first point.
   - While the transport is stopped, parameters stand at the values of its position, and during a
     count-in at those of the position that playback starts from.
4. **(R1)** If the user moves an automated control by hand, that parameter's automation is
   suspended and the control keeps the hand-set value. The interface shows that the parameter is
   overridden and offers a control to re-enable its automation. `[own design]`, following common
   DAW practice.
   - This holds for every control of an automated parameter in the mixer and the device chain, for
     typed values, and for a control moved in a plugin's own window (doc 09). Any edit that changes
     the stored value overrides, whatever the value.
   - An override is a state of playback, like a track suspended by the session: it is not stored in
     the project. It belongs to the undo step of the change that caused it. Undoing that step lets
     the parameter follow its automation again, redoing it overrides again, and other steps leave
     it alone.
   - Setting a control to the value already stored overrides too, without an undo step.
   - One parameter is re-enabled at its control or in the header of its lane, and all of them by a
     command.
   - The lane of an overridden parameter shows the envelope faintly, and the value that holds as a
     level line.
5. **(R1)** Moving, splitting or deleting clips does not move automation. Automation stays with
   the time, not with the clip.
6. Later: recording automation by moving controls during playback.
7. Later: curved segments, and automation inside session clips.
8. **(R1)** Removing a device or a return track removes the automation that targets it in the same
   undo step, and undo brings both back. A device moved to another track takes the automation of its
   parameters with it.
9. **(R1)** On a track that the session has taken over, automation is not followed (doc 05, "Session
   and arrangement on the same track", rule 6).

## Recording into the arrangement

1. **(R1)** With the arrangement record switch on and at least one track armed, starting the
   transport records into the armed tracks from the playhead position, after the count-in.
   - Turning the record switch on, or arming a track, while the transport plays starts recording
     at once, without a count-in.
   - A track taken over by the session (playing or recording a slot clip, or suspended) does not
     record into the arrangement. A recording into the arrangement ends where a slot clip or a
     recording into a slot takes the track over.
   - While a track records into the arrangement it does not play its own arrangement clips. On
     automatic monitoring its input is heard instead (doc 09).
2. **(R1)** Audio recording creates a new clip and a new audio file. Where it covers existing
   clips, rule 1 of "Clips in the arrangement" applies; the old audio files stay on disk and the
   operation can be undone. The same holds for MIDI recording: the stretch a recording covers is
   cleared in the undo step that adds its clip.
3. **(R1)** MIDI recording creates a new clip containing the notes played.
4. **(R1)** Recording stops when the transport stops, when the record switch is turned off, when
   the track is disarmed, or where the session takes the track over (rule 1).
5. **(R1)** Recorded audio is placed so that it lines up with what the musician heard while
   playing, compensating for the input and output delays, the delay LINA itself compensates
   (doc 09, "Delay compensation") and the user's correction (doc 11, "Audio", rule 6).
6. Later: recording MIDI into an existing clip without replacing it; loop recording with several
   takes; punch-in and punch-out (doc 04).
7. **(R1)** A finished recording enters the project as one undoable step, "Record" (doc 05,
   "Recording into slots", rule 8). An audio recording whose audio is shorter than its place,
   as when it was cut short (rule 8), makes a clip as long as the audio it holds, never
   stretched over the rest.
8. **(R1)** A recording ends early, as far as it got and marked as cut short, when its track is
   deleted, when the whole project is replaced, or when the audio device is closed or opened
   again; an export, which takes the device for its length, counts as the last. What was
   recorded up to that point is handed over as for any finished recording.

## Relation to the session

1. **(R1)** Tracks suspended by session clips do not play their arrangement content until handed
   back (doc 05).
2. **(R1)** Clips can be dragged between the two views; each drag makes an independent copy of the
   clip that was grabbed, as one undo step named "Copy Clip to Session" or "Copy Clip to
   Arrangement". In the arrangement the copy lands on the nearest snap line and clears what it
   covers ("Clips in the arrangement", rule 1).

## Export

1. **(R1)** Export renders the arrangement to an audio file: either the loop range, or from the
   start to the end of the last clip plus a user-set tail for reverbs and delays to ring out.
   - The loop range is exported as it is, without a tail, whether or not playback loops. Without any
     clip, only the loop range can be exported.
   - The tail is 0 to 600 seconds long. Automation after the last clip does not make the file
     longer.
   - Where devices delay the sound, the file begins with the sound of its first position, not with
     the delay (doc 09, "Delay compensation").
2. **(R1)** Export always renders the arrangement. Session clips, and any tracks currently
   suspended by them, do not change what is exported, and exporting does not change what the
   session plays afterwards.
   - Every envelope is followed, also those overridden by hand or held on a suspended track. The
     dialog says so before the export when controls are overridden, and names how many devices
     do not play and will be missing from the file.
3. **(R1)** Choices: file format (at least uncompressed WAV and lossless FLAC), sample rate, bit
   depth, with dithering applied when reducing bit depth.
   - WAV has 16, 24 or 32 bits, the last as floating point, and FLAC 16 or 24. The sample rates are
     44.1, 48, 88.2, 96, 176.4 and 192 kHz.
   - At first the choices are WAV, 24-bit, 48 kHz, the whole arrangement and a tail of 2 seconds.
     They are kept while the application runs.
   - The dither is noise that depends only on the place in the file, so it does not stand in the way
     of rule 4.
   - Afterwards LINA says how loud the loudest sample is, and when a file without floating point is
     distorted because the mix went over full scale.
4. **(R1)** Export runs offline, as fast as the machine allows, and its result does not depend on
   how fast that is. Exporting the same project twice gives identical files, provided the plugins
   it uses are themselves deterministic.
5. **(R1)** The metronome is never in an export (doc 04).
6. Later: exporting each track to its own file; compressed formats.
7. **(R1)** An export shows how far it is and can be cancelled. Until the new file is complete and
   safe on the disk, a file of that name stays as it was, and an export that is cancelled or fails
   leaves nothing behind.
   - Playback stops and the windows of plugins close when an export begins. An edit that arrives
     while it runs ends it, so that no file holds half of an edit.
   - The last part, making the file safe on the disk, cannot be cancelled. When LINA's window is
     closed during it, the file is still completed; a notice says how it went if LINA stays open.
   - The dialog stays in front while it is open (doc 12, principle 2).
8. **(R1)** An export never replaces what the project uses: its media files, by whatever name or
   link they are reached, the files of the project folder, and anything in the folders LINA keeps
   there.
   - The format's ending is added to a name without it. If a file of the longer name exists, LINA
     asks for the full name instead of replacing it.

## Open questions

1. Is extending a looped clip to repeat it (proposed) wanted, or should clips in the arrangement
   only ever be as long as their content, with repetition done by duplicating?
2. Are group tracks needed in the first release? They are in the glossary but not in the agreed
   first-release list.
3. Settled: what becomes of automation when its device or return track is removed or its device is
   moved ("Automation", rule 8).
