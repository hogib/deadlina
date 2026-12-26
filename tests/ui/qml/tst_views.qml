// SPDX-License-Identifier: GPL-3.0-or-later
//
// The heavy views in the main window, driven by the pointer and the keys
// as a user would: clips dragged in the arrangement, launched and made in
// the session, notes drawn and changed in the clip editor.
import QtQuick
import Lina.Shell
import Lina.Ui
import LinaTest

ShellTestCase {
    name: "Views"

    // A MIDI track with a clip of four beats at beat 0 in the arrangement,
    // with the arrangement alone on screen.
    function arrangementWithClip(): MainView {
        const view = makeView();
        keyClick(Qt.Key_T, Qt.ControlModifier | Qt.ShiftModifier);
        Harness.addMidiClip(view.shell, 0, 0, 4);
        view.shell.run("view.arrangementOnly");
        const timeline = findChild(view, "timeline");
        waitForPolish(timeline);
        return view;
    }

    function lane(view: MainView): real {
        return view.shell.arrangement.rulerHeight + view.shell.arrangement.trackHeight / 2;
    }

    function test_a_clip_is_dragged_deleted_and_brought_back() {
        const view = arrangementWithClip();
        const shell = view.shell;
        const timeline = findChild(view, "timeline");
        const y = lane(view);
        // 24 pixels a beat at first.
        mouseDrag(timeline, 48, y, 48, 0);
        tryCompare(shell.document, "undoText", "Undo Move Clips");
        compare(Harness.clipStarts(shell, 0), [2]);
        verify(findChild(view, "arrangement").activeFocus);
        compare(shell.arrangement.selectedCount, 1);
        keyClick(Qt.Key_Delete);
        compare(Harness.clipStarts(shell, 0), []);
        keyClick(Qt.Key_Z, Qt.ControlModifier);
        compare(Harness.clipStarts(shell, 0), [2]);
        // The arrow keys move it by the snap, once it is selected again.
        mouseClick(timeline, 96, y);
        compare(shell.arrangement.selectedCount, 1);
        keyClick(Qt.Key_Right);
        verify(Harness.clipStarts(shell, 0)[0] > 2);
    }

    function test_escape_cancels_a_clip_drag() {
        const view = arrangementWithClip();
        const shell = view.shell;
        const timeline = findChild(view, "timeline");
        const y = lane(view);
        mousePress(timeline, 48, y);
        for (let step = 1; step <= 6; ++step)
            mouseMove(timeline, 48 + 16 * step, y);
        tryVerify(() => Harness.clipStarts(shell, 0)[0] > 0);
        verify(shell.arrangement.dragging);
        keyClick(Qt.Key_Escape);
        compare(Harness.clipStarts(shell, 0), [0]);
        mouseRelease(timeline, 48 + 96, y);
        compare(Harness.clipStarts(shell, 0), [0]);
        verify(!shell.document.canUndo || shell.document.undoText !== "Undo Move Clips");
    }

    function test_the_wheel_zooms_and_scrolls_the_timeline() {
        const view = arrangementWithClip();
        const shell = view.shell;
        const timeline = findChild(view, "timeline");
        const before = shell.arrangement.snapText;
        for (let step = 0; step < 5; ++step)
            mouseWheel(timeline, 200, lane(view), 0, 120, Qt.NoButton, Qt.ControlModifier);
        tryVerify(() => shell.arrangement.snapText !== before);
        compare(findChild(view, "snapLabel").text, shell.arrangement.snapText);
        // A click on the ruler sets the start marker, which is no undo
        // step: the playhead, at the start, now has a marker to return to.
        verify(!shell.transport.stopReturns);
        mouseClick(timeline, 120, 4);
        tryVerify(() => shell.transport.stopReturns);
        compare(shell.document.undoText, "Undo Add Clip");
    }

    function test_session_slots_launch_and_take_new_clips() {
        const view = makeView();
        const shell = view.shell;
        keyClick(Qt.Key_T, Qt.ControlModifier | Qt.ShiftModifier);
        verify(findChild(view, "sessionHint").visible);
        shell.run("session.addScene");
        shell.run("view.sessionOnly");
        const grid = findChild(view, "sessionGrid");
        tryVerify(() => grid.visible);
        waitForPolish(grid);
        const session = shell.session;
        const slotX = session.sceneWidth + session.columnWidth / 2;
        const slotY = session.headerHeight + session.rowHeight / 2;
        mouseDoubleClickSequence(grid, slotX, slotY);
        tryVerify(() => Harness.slotHasClip(shell, 0, 0));
        // Its launch control at the left of the slot.
        mouseClick(grid, session.sceneWidth + 6, slotY);
        verify(Harness.lastSessionRequest(shell).startsWith("launch clip"));
        // Enter launches the selected scene.
        mouseClick(grid, session.sceneWidth - 20, slotY);
        verify(session.sceneSelected);
        keyClick(Qt.Key_Return);
        verify(Harness.lastSessionRequest(shell).startsWith("launch scene"));

        // While a track is suspended, "back to arrangement" is offered.
        const back = findChild(view, "backToArrangement");
        verify(!back.visible);
        Harness.setSuspended(shell, true);
        tryVerify(() => back.visible);
        mouseClick(back);
        compare(Harness.lastSessionRequest(shell), "back to arrangement all");
    }

    function test_session_clips_are_dragged_between_slots() {
        const view = makeView();
        const shell = view.shell;
        keyClick(Qt.Key_T, Qt.ControlModifier | Qt.ShiftModifier);
        shell.run("session.addScene");
        shell.run("session.addScene");
        shell.run("view.sessionOnly");
        const grid = findChild(view, "sessionGrid");
        waitForPolish(grid);
        const session = shell.session;
        const slotX = session.sceneWidth + session.columnWidth / 2;
        const firstY = session.headerHeight + session.rowHeight / 2;
        mouseDoubleClickSequence(grid, slotX, firstY);
        tryVerify(() => Harness.slotHasClip(shell, 0, 0));
        mouseDrag(grid, slotX, firstY, 0, session.rowHeight);
        tryVerify(() => Harness.slotHasClip(shell, 0, 1));
        verify(!Harness.slotHasClip(shell, 0, 0));
        compare(shell.document.undoText, "Undo Move Clips");
    }

    function test_notes_are_drawn_and_edited_in_the_clip_editor() {
        const view = arrangementWithClip();
        const shell = view.shell;
        const timeline = findChild(view, "timeline");
        // A double-click opens the clip in the editor, which takes the keys.
        mouseDoubleClickSequence(timeline, 48, lane(view));
        const editorPane = findChild(view, "clipEditor");
        tryVerify(() => editorPane.visible && editorPane.activeFocus);
        compare(shell.workspace.focusedPane, Workspace.Clip);
        const notes = findChild(view, "noteEditor");
        tryVerify(() => notes.visible && notes.height > 0);
        waitForPolish(notes);
        const editor = shell.editor;
        compare(Harness.notePitches(shell), [60]);
        // Draw a note on an empty row, three beats in.
        const pitch = editor.pitchAt(notes.height / 3);
        const x = editor.keyboardWidth + 3 * 48 + 4;
        mouseDoubleClickSequence(notes, x, notes.height / 3);
        tryCompare(shell.document, "undoText", "Undo Draw Note");
        compare(Harness.notePitches(shell).length, 2);
        verify(Harness.notePitches(shell).indexOf(pitch) >= 0);
        // The arrow keys transpose it.
        keyClick(Qt.Key_Up);
        verify(Harness.notePitches(shell).indexOf(pitch + 1) >= 0);
        keyClick(Qt.Key_Up, Qt.ShiftModifier);
        verify(Harness.notePitches(shell).indexOf(pitch + 13) >= 0);
        // Its velocity bar, dragged up in the lane, makes it louder.
        const velocityY = notes.height - editor.laneHeight / 2;
        mouseDrag(notes, x + 1, velocityY, 0, -editor.laneHeight / 4);
        tryCompare(shell.document, "undoText", "Undo Change Velocity");
        verify(Harness.noteVelocities(shell).indexOf(100) >= 0);
        verify(Harness.noteVelocities(shell).some(v => v > 100));
        keyClick(Qt.Key_Delete);
        compare(Harness.notePitches(shell), [60]);
        // Ctrl+3 and F6 reach the editor; hiding it gives the keys back.
        shell.run("view.hideClip");
        tryVerify(() => !editorPane.visible);
        keyClick(Qt.Key_3, Qt.ControlModifier);
        tryVerify(() => editorPane.activeFocus);
    }

    function test_clips_are_dragged_between_the_two_views() {
        const view = makeView();
        const shell = view.shell;
        keyClick(Qt.Key_T, Qt.ControlModifier | Qt.ShiftModifier);
        shell.run("session.addScene");
        const grid = findChild(view, "sessionGrid");
        const timeline = findChild(view, "timeline");
        const views = findChild(view, "views");
        tryVerify(() => grid.visible);
        waitForPolish(grid);
        const session = shell.session;
        const slot = grid.mapToItem(views, session.sceneWidth + session.columnWidth / 2, session.headerHeight + session.rowHeight / 2);
        mouseDoubleClickSequence(grid, session.sceneWidth + session.columnWidth / 2, session.headerHeight + session.rowHeight / 2);
        tryVerify(() => Harness.slotHasClip(shell, 0, 0));
        // Down from the slot onto the track's lane, eight beats in.
        const target = timeline.mapToItem(views, 8 * 24 + 2, lane(view));
        mousePress(views, slot.x, slot.y);
        for (let step = 1; step <= 10; ++step)
            mouseMove(views, slot.x + (target.x - slot.x) * step / 10, slot.y + (target.y - slot.y) * step / 10);
        mouseRelease(views, target.x, target.y);
        tryCompare(shell.document, "undoText", "Undo Copy Clip to Arrangement");
        compare(Harness.clipStarts(shell, 0), [8]);
        verify(Harness.slotHasClip(shell, 0, 0));
        // And from the arrangement back into the slot, replacing its clip.
        mousePress(views, target.x + 10, target.y);
        for (let step = 1; step <= 10; ++step)
            mouseMove(views, target.x + 10 + (slot.x - target.x - 10) * step / 10, target.y + (slot.y - target.y) * step / 10);
        mouseRelease(views, slot.x, slot.y);
        tryCompare(shell.document, "undoText", "Undo Copy Clip to Session");
        compare(Harness.clipStarts(shell, 0), [8]);
    }

    // The headers' rows stay beside their lanes while the timeline scrolls,
    // and when tracks come and go.
    function test_track_headers_scroll_with_the_timeline() {
        const view = makeView();
        const shell = view.shell;
        shell.run("view.arrangementOnly");
        for (let index = 0; index < 14; ++index)
            keyClick(Qt.Key_T, Qt.ControlModifier | Qt.ShiftModifier);
        const headers = findChild(view, "trackHeaders");
        const rows = findChild(view, "headerRows");
        const timeline = findChild(view, "timeline");
        const arrangement = shell.arrangement;
        tryCompare(shell.tracks, "count", 14);
        const inLine = index => {
            const header = findChild(headers, "trackHeader" + index);
            if (header === null)
                return false;
            const headerY = header.mapToItem(view, 0, 0).y;
            const laneY = timeline.mapToItem(view, 0, arrangement.rulerHeight + index * arrangement.trackHeight - arrangement.scrollY).y;
            return Math.abs(headerY - laneY) < 0.5;
        };
        mouseWheel(timeline, 100, 100, 0, -360);
        tryVerify(() => arrangement.scrollY > 0);
        tryCompare(rows, "y", -arrangement.scrollY);
        tryVerify(() => inLine(8));
        keyClick(Qt.Key_T, Qt.ControlModifier | Qt.ShiftModifier);
        tryCompare(shell.tracks, "count", 15);
        tryCompare(rows, "y", -arrangement.scrollY);
        tryVerify(() => inLine(9));
        // Fewer tracks: the scroll is held inside them, and the headers go
        // with it.
        for (let index = 0; index < 12; ++index)
            keyClick(Qt.Key_Z, Qt.ControlModifier);
        tryCompare(shell.tracks, "count", 3);
        tryCompare(rows, "y", -arrangement.scrollY);
        tryVerify(() => inLine(0));
    }
}
