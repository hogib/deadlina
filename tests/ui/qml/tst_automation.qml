// SPDX-License-Identifier: GPL-3.0-or-later
//
// Automation lanes in the main window, driven by the pointer and the keys:
// shown from a track's header, given a parameter, drawn in, and a control
// that was moved by hand given back to its automation.
import QtQuick
import Lina.Shell
import Lina.Ui
import LinaTest

ShellTestCase {
    name: "Automation"

    function arrangement(): MainView {
        const view = makeView();
        keyClick(Qt.Key_T, Qt.ControlModifier | Qt.ShiftModifier);
        keyClick(Qt.Key_T, Qt.ControlModifier | Qt.ShiftModifier);
        view.shell.run("view.arrangementOnly");
        waitForPolish(findChild(view, "timeline"));
        return view;
    }

    // The middle of a lane under the first track, in the timeline.
    function laneY(view: MainView, lane: int): real {
        const arrangement = view.shell.arrangement;
        return arrangement.rulerHeight + (lane + 1.5) * arrangement.trackHeight;
    }

    function header(view: MainView, name: string): Item {
        tryVerify(() => findChild(view, name) !== null);
        return findChild(view, name);
    }

    function inLine(view: MainView, name: string, row: int): bool {
        const item = findChild(view, name);
        const timeline = findChild(view, "timeline");
        const top = view.shell.arrangement.rulerHeight + row * view.shell.arrangement.trackHeight;
        return item !== null && Math.abs(item.mapToItem(view, 0, 0).y - timeline.mapToItem(view, 0, top).y) < 0.5;
    }

    function test_lanes_are_shown_beside_their_headers() {
        const view = arrangement();
        mouseClick(header(view, "lanesButton0"));
        verify(inLine(view, "laneHeader0.0", 1));
        // The track below made room.
        tryVerify(() => inLine(view, "trackHeader1", 2));
        compare(findChild(view, "laneHeader0.0").Accessible.name, "Volume, no automation yet");
        mouseClick(findChild(header(view, "laneHeader0.0"), "addLane"));
        tryVerify(() => inLine(view, "laneHeader0.1", 2));
        tryVerify(() => inLine(view, "trackHeader1", 3));
        compare(findChild(view, "laneHeader0.1").name, "Pan");
        mouseClick(findChild(header(view, "laneHeader0.0"), "removeLane"));
        tryVerify(() => inLine(view, "trackHeader1", 2));
        compare(findChild(view, "laneHeader0.0").name, "Pan");
        mouseClick(header(view, "lanesButton0"));
        tryVerify(() => inLine(view, "trackHeader1", 1));
        // The command does it for every track.
        keyClick(Qt.Key_L, Qt.ControlModifier);
        tryVerify(() => inLine(view, "laneHeader1.0", 3));
    }

    function test_a_lane_is_given_another_parameter() {
        const view = arrangement();
        mouseClick(header(view, "lanesButton0"));
        mouseClick(findChild(header(view, "laneHeader0.0"), "chooseParameter"));
        const popup = findChild(view, "parameterPopup");
        tryCompare(popup, "opened", true);
        keyClick(Qt.Key_Down);
        keyClick(Qt.Key_Return);
        tryCompare(popup, "visible", false);
        tryCompare(findChild(view, "laneHeader0.0"), "name", "Pan");
    }

    function test_points_are_made_moved_and_deleted() {
        const view = arrangement();
        const shell = view.shell;
        const timeline = findChild(view, "timeline");
        mouseClick(header(view, "lanesButton0"));
        waitForPolish(timeline);
        const y = laneY(view, 0);
        mouseDoubleClickSequence(timeline, 48, y);
        tryCompare(shell.document, "undoText", "Undo Add Automation Point");
        compare(shell.arrangement.lanes.selectedCount, 1);
        verify(findChild(view, "arrangement").activeFocus);
        mouseDrag(timeline, 48, y, 48, 10);
        tryCompare(shell.document, "undoText", "Undo Move Automation Points");
        keyClick(Qt.Key_Delete);
        tryCompare(shell.document, "undoText", "Undo Delete Automation Points");
        compare(shell.arrangement.lanes.selectedCount, 0);
        keyClick(Qt.Key_Z, Qt.ControlModifier);
        keyClick(Qt.Key_Z, Qt.ControlModifier);
        keyClick(Qt.Key_Z, Qt.ControlModifier);
        tryCompare(shell.document, "undoText", "Undo Add MIDI Track");
    }

    function test_a_control_moved_by_hand_is_shown_and_given_back() {
        const view = arrangement();
        const shell = view.shell;
        mouseClick(header(view, "lanesButton0"));
        waitForPolish(findChild(view, "timeline"));
        mouseDoubleClickSequence(findChild(view, "timeline"), 48, laneY(view, 0));
        const all = findChild(view, "reenableAutomation");
        verify(!all.visible);
        Harness.setVolume(shell, 0, -7);
        tryCompare(all, "visible", true);
        const lane = findChild(view, "laneHeader0.0");
        compare(lane.Accessible.name, "Automation of Volume, overridden by hand");
        const button = findChild(lane, "reenableLane");
        // Its row makes room for it in the next frame.
        tryVerify(() => button.visible && button.mapToItem(lane, button.width, 0).x < lane.width);
        mouseClick(button);
        tryCompare(all, "visible", false);
        compare(lane.Accessible.name, "Automation of Volume");
        Harness.setVolume(shell, 0, -9);
        tryCompare(all, "visible", true);
        mouseClick(all);
        tryCompare(all, "visible", false);
    }

    function test_a_mixer_control_is_marked_and_given_back() {
        const view = arrangement();
        const shell = view.shell;
        mouseClick(header(view, "lanesButton0"));
        waitForPolish(findChild(view, "timeline"));
        mouseDoubleClickSequence(findChild(view, "timeline"), 48, laneY(view, 0));
        shell.run("view.both");
        keyClick(Qt.Key_M, Qt.ControlModifier);
        const strips = findChild(view, "strips");
        tryVerify(() => strips.itemAtIndex(0) !== null);
        const volume = findChild(strips.itemAtIndex(0), "volume");
        const mark = findChild(volume, "automatedMark");
        const button = findChild(volume, "reenableControl");
        tryVerify(() => mark.visible);
        verify(!button.visible);
        verify(volume.Accessible.description.includes("follows its automation"));
        // The next track's has neither.
        const other = findChild(strips.itemAtIndex(1), "volume");
        verify(!findChild(other, "automatedMark").visible);
        verify(!findChild(other, "reenableControl").visible);

        volume.forceActiveFocus(Qt.TabFocusReason);
        keyClick(Qt.Key_Down);
        verify(button.visible);
        verify(!mark.visible);
        verify(volume.Accessible.description.includes("Changed by hand"));
        mouseClick(button);
        verify(mark.visible);
        verify(!button.visible);

        // With the keys, which then stay with the control.
        volume.forceActiveFocus(Qt.TabFocusReason);
        keyClick(Qt.Key_Down);
        button.forceActiveFocus(Qt.TabFocusReason);
        keyClick(Qt.Key_Return);
        verify(mark.visible);
        verify(volume.activeFocus);
    }
}
