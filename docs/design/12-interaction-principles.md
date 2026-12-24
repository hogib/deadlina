# 12 Interaction principles

Status: **draft**. Stack-independent. These are the rules every part of the interface follows.
They say nothing about what LINA looks like; the visual design is original work done separately
(doc 01). The audience is Linux musicians who have not used Live (doc 02), so nothing here
assumes habits from it. **(R1)** marks what the first release needs; *proposed* marks a
suggestion not yet adopted. All statements are `[own design]`.

## Principles

### 1. Show state; do not make the user remember it

- **(R1)** Anything that changes what the user will hear is visible where they are looking: a
  clip waiting to launch, a track suspended by the session (doc 05), an automated parameter that
  has been overridden by hand (doc 06), an armed track, a muted or soloed track, a missing file
  or plugin.
- **(R1)** When the user hears silence, the interface can always answer "why?".

### 2. Nothing stops the music

- **(R1)** Every edit can be made while playing, and playing never has to stop for the interface.
- **(R1)** No routine action opens a dialog that blocks the rest of the window.

### 3. Everything can be undone

- **(R1)** Every change to the project is undoable, including mixer moves and device changes.
  Changes made inside a third-party plugin's own window are captured once the plugin goes quiet
  and become one undo step per gesture, named after the device (doc 15). An explicit save that
  finds a plugin's state changed without the plugin saying so adds one undo step, "Plugin
  state".
- **(R1)** One gesture is one undo step. Dragging a fader or a clip is a single step, however far
  it moved.
- **(R1)** Undo does not touch things that are not part of the project's content: selection,
  zoom, scroll position, the start marker, transport position, which clips are playing.
- **(R1)** Undo and redo name what they will do ("Undo move clip").
- **(R1)** Because edits are undoable, LINA does not ask "are you sure?" for them. Confirmation
  is reserved for what cannot be undone, such as deleting files from disk.

### 4. The keyboard reaches everything

- **(R1)** Every command has a name and can be run from a searchable command list opened with one
  key. Each entry shows its shortcut, so the list is also how shortcuts are learned. *Proposed.*
- **(R1)** Shortcuts follow Linux desktop conventions where one exists (undo, redo, save, copy,
  paste, select all, quit) and the Space bar starts and stops the transport.
- **(R1)** Shortcuts are chosen for LINA on their own merits; matching another DAW's shortcut map
  is not a goal.
- Later: user-defined shortcuts.
- **(R1)** Command names are in title case ("Undo Add Track").
- **(R1)** The shortcuts:

  | Keys | Command |
  |---|---|
  | Space | Play from the start marker, or stop |
  | Shift+Space | Continue from the playhead |
  | Ctrl+K | Show the command list |
  | Ctrl+N, Ctrl+O, Ctrl+S, Ctrl+Shift+S, Ctrl+Q | New, open, save, save as, quit |
  | Ctrl+Z; Ctrl+Shift+Z or Ctrl+Y | Undo; redo |
  | Escape | Cancel the drag |
  | Delete or Backspace | Delete the selection |
  | Ctrl+D | Duplicate the selection |
  | Ctrl+A | Select all |
  | Left, Right | Move the selected clips or notes earlier or later by one snap step; in the session, select the slot to the left or right |
  | Up, Down | Transpose the selected notes by a semitone; in the session, select the slot above or below |
  | Shift+Up, Shift+Down | Transpose the selected notes by an octave |
  | Enter or Return | In the session, launch the selected scene or clip (doc 05, "Scenes", rule 5) |
  | = or +, - | Zoom the time axis in, out |
  | F6, Shift+F6 | Go to the next, previous pane |
  | Ctrl+1, Ctrl+2, Ctrl+3 | Go to the session, the arrangement, the clip editor |
  | Ctrl+T, Ctrl+Shift+T | Add an audio track, a MIDI track |
  | Ctrl+= or Ctrl++, Ctrl+-, Ctrl+0 | Make everything larger, smaller, the usual size |

  The stop button names what it will do, since a second stop returns to the start marker. With
  snapping off, clips move by one beat and notes by a 1/16 note.

### 5. One place has the keys

- **(R1)** Exactly one pane has keyboard focus, and it is visibly marked. Keys such as Delete,
  arrows and select-all act on that pane.
- **(R1)** Transport keys work whichever pane has focus, except while typing into a text field.
- **(R1)** Finishing or cancelling a text entry returns focus to where it was.
- **(R1)** The pane with the keys has a thicker frame as well as the focus colour, so focus is not
  shown by colour alone. Clicking a button does not take the keys from the pane.
- **(R1)** In the session, the arrow keys move the slot selection by one slot. It stops at the
  edges of the grid, and the grid scrolls to show it. From a selected scene, an arrow key selects
  the scene's first slot.
- **(R1)** Holding a key down repeats the commands that move, transpose, zoom or select step by
  step. Every other command runs once per key press.

### 6. The same gesture means the same thing everywhere

- **(R1)** Selecting, extending a selection, rubber-band selecting, duplicating by dragging with a
  modifier, bypassing snap with a modifier, and cancelling a drag with Escape work identically
  in the session, the arrangement, the note editor and automation lanes.
- **(R1)** Double-click opens or creates; it never deletes.
- **(R1)** The gestures, in the session, the arrangement and the note editor:
  - A click selects one item and lets go of the rest. Shift+click adds an item to the selection;
    Ctrl+click adds it, or takes it out when it is selected.
  - A drag from an empty place draws a rubber band, which selects what it touches. With Shift or
    Ctrl held it adds to the selection.
  - Dragging a selected item moves the whole selection. With Ctrl held when the button is
    pressed, the drag copies instead.
  - Dragging near an end of an arrangement clip or a note moves that end.
  - Holding Alt bypasses snapping.
  - Escape cancels the drag and puts everything back; for a rubber band, the earlier selection.
  - Double-clicking a clip opens it in the clip editor. Double-clicking an empty place creates an
    empty MIDI clip in a slot or lane of a MIDI track (docs 05 and 06), and a note in the note
    editor (doc 08).
  - The wheel scrolls up and down, and with Shift sideways. In the arrangement and the note
    editor, with Ctrl it zooms the time axis around the pointer.

### 7. Things can be dragged to where they belong

- **(R1)** Clips, devices and files can be dragged, and while dragging, the places that accept
  the drop are highlighted and the places that do not are plainly inert.
  - Dragging a clip between the views frames the track or slot under the pointer in the accent
    colour when it takes the clip. A track or slot of the wrong kind is framed in the error
    colour and crossed out, and dropping there changes nothing.
  - Dragging clips inside the session frames the slot the grabbed clip would go to. A slot the
    clips cannot go to is framed in the error colour and crossed out in the same way.
- **(R1)** Files can be dragged in from the desktop's file manager. Not built yet.
- **(R1)** Everything that can be done by dragging can also be done by a command, for keyboard
  users (principle 4). As built, these have no command yet: moving clips to another track, slot or
  view, trimming clips, changing the length or velocity of notes, and setting the start marker.

### 8. Controls take values directly

- **(R1)** Every numeric control can be dragged, adjusted finely with a modifier, set by typing a
  value with its unit, and reset to its default by double-clicking.
- **(R1)** Values are shown in the units musicians use (dB, bars and beats, semitones, Hz,
  milliseconds), never as bare internal numbers.

### 9. The interface explains itself

- **(R1)** An empty area says what it is for and how to fill it: an empty session invites a
  sample to be dropped, a MIDI track without an instrument says it needs one.
- **(R1)** Pointing at any control shows its name and a one-sentence explanation in a fixed help
  area. *Proposed.*
- **(R1)** Interface text uses the terms of doc 03 and no others.
- **(R1)** Error messages say what happened and what the user can do next, in plain language.

### 10. One window

- **(R1)** LINA is one main window. Plugin editors are separate windows that stay associated
  with it.
- Later: a second main window so that two views can be seen on two screens.

## Layout

1. **(R1)** The session and the arrangement can be visible together in the main window, so that
   clips can be dragged directly from one to the other.
2. **(R1)** Either view can also be shown alone, using the whole area, for small screens and for
   focused work. *Proposed.*
3. **(R1)** Both views show the same tracks in the same order, and a track selected in one is
   selected in the other. As built, tracks cannot be selected in either view yet.
4. **(R1)** When both are visible they are stacked, the session on top, with a divider the user
   can drag. The session keeps tracks as columns and the arrangement keeps them as rows.
5. **(R1)** A detail strip runs along the bottom, below both views and as wide as the window. The
   clip editor and the device chain share it.
   - Double-clicking a clip, or going to the clip editor (principle 4), shows the strip and gives
     it the keys. A command hides it. While it shows, it takes two fifths of the height of the
     views.
   - As built, the strip holds the clip editor only, and the clip editor shows the notes of a MIDI
     clip. The details of an audio clip and the device chain are not built yet.
6. **(R1)** The mixer folds out under the session grid's track columns, one strip per track. Not
   built yet.
7. As built, the pane that has the keys is saved with the project's view state (doc 16), the clip
   editor counting as the arrangement. The divider's position and whether the strip shows are not
   saved.

## Open questions

1. Settled: the session is on top, the clip editor and the device chain share a strip below both
   views, and the mixer folds out under the session's track columns ("Layout", rules 4 to 6).
2. Settled: the searchable command list is in the first release (principle 4).
3. Settled: the fixed help area is in the first release (principle 9).
4. Settled: the session on top ("Layout", rule 4), the shortcuts and title case in command names
   (principle 4), and the thicker frame of the pane with the keys (principle 5).
