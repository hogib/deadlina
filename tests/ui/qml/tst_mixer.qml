// SPDX-License-Identifier: GPL-3.0-or-later
//
// The mixer in the main window: strips under their columns, driven by the
// pointer and the keys, and the track selected in both views.
import QtQuick
import Lina.Shell
import Lina.Ui
import LinaTest

ShellTestCase {
    name: "Mixer"

    // An audio track, a MIDI track, a return track and the master, with the
    // session alone on screen.
    function mixerView(): MainView {
        const view = makeView();
        const shell = view.shell;
        shell.run("track.addAudio");
        shell.run("track.addMidi");
        shell.run("track.addReturn");
        shell.run("session.addScene");
        shell.run("view.sessionOnly");
        keyClick(Qt.Key_M, Qt.ControlModifier);
        const mixer = findChild(view, "mixer");
        tryVerify(() => mixer.visible && mixer.height > 0);
        waitForPolish(mixer);
        tryCompare(findChild(view, "strips"), "count", 4);
        return view;
    }

    function strip(view: MainView, column: int): Item {
        const strips = findChild(view, "strips");
        tryVerify(() => strips.itemAtIndex(column) !== null);
        return strips.itemAtIndex(column);
    }

    function test_strips_stand_under_their_columns_and_scroll_with_them() {
        const view = mixerView();
        const shell = view.shell;
        const grid = findChild(view, "sessionGrid");
        for (let column = 0; column < 4; ++column) {
            const at = strip(view, column).mapToItem(grid, 0, 0).x;
            compare(at, shell.session.sceneWidth + column * shell.session.columnWidth);
        }
        compare(strip(view, 3).kind, "master");
        verify(!findChild(strip(view, 3), "pan").visible);
        verify(!findChild(strip(view, 2), "sends").visible);
        compare(findChild(strip(view, 0), "sends").count, 1);

        for (let track = 0; track < 6; ++track)
            shell.run("track.addAudio");
        shell.session.scrollBy(60, 0);
        verify(shell.session.scrollX === 60);
        tryVerify(() => strip(view, 1).mapToItem(grid, 0, 0).x === shell.session.sceneWidth + shell.session.columnWidth - 60);
    }

    function test_the_volume_is_dragged_typed_and_reset() {
        const view = mixerView();
        const shell = view.shell;
        const volume = findChild(strip(view, 0), "volume");
        const before = shell.document.undoText;
        const groove = volume.groove;
        mousePress(groove, 5, 30);
        for (let step = 1; step <= 5; ++step)
            mouseMove(groove, 5, 30 + 8 * step);
        verify(Harness.volume(shell, 0) < 0);
        keyClick(Qt.Key_Escape);
        compare(Harness.volume(shell, 0), 0);
        mouseRelease(groove, 5, 70);
        compare(Harness.volume(shell, 0), 0);
        compare(shell.document.undoText, before);

        mousePress(groove, 5, 30);
        for (let step = 1; step <= 5; ++step)
            mouseMove(groove, 5, 30 + 8 * step);
        mouseRelease(groove, 5, 70);
        verify(Harness.volume(shell, 0) < 0);
        compare(shell.document.undoText, "Undo Change Volume");
        mouseDoubleClickSequence(groove, 5, 10);
        tryVerify(() => Harness.volume(shell, 0) === 0);

        // A click on the value types one, and gives the keys back.
        mouseClick(findChild(volume, "valueText"));
        const field = findChild(volume, "valueField");
        tryVerify(() => field.activeFocus);
        typeText("-12");
        keyClick(Qt.Key_Return);
        compare(Harness.volume(shell, 0), -12);
        verify(!field.visible);
        verify(!findChild(volume, "valueText").truncated);
        verify(findChild(view, "session").activeFocus);
        verify(!volume.activeFocus);

        // What is no value stays to be put right; Escape leaves it.
        mouseClick(findChild(volume, "valueText"));
        tryVerify(() => field.activeFocus);
        typeText("loud");
        keyClick(Qt.Key_Return);
        verify(field.visible);
        verify(shell.document.notice.includes("loud"));
        keyClick(Qt.Key_Escape);
        verify(!field.visible);
        compare(Harness.volume(shell, 0), -12);
    }

    function test_a_control_with_the_keys_keeps_the_arrows() {
        const view = mixerView();
        const shell = view.shell;
        const volume = findChild(strip(view, 1), "volume");
        volume.forceActiveFocus(Qt.TabFocusReason);
        verify(volume.activeFocus);
        keyClick(Qt.Key_Down);
        keyClick(Qt.Key_Down);
        keyClick(Qt.Key_Up, Qt.ShiftModifier);
        fuzzyCompare(Harness.volume(shell, 1), -1.9, 0.001);
        compare(shell.session.selectedCount, 0);
        // Enter types a value and does not launch anything.
        keyClick(Qt.Key_Return);
        verify(volume.editing);
        typeText("3");
        keyClick(Qt.Key_Return);
        compare(Harness.volume(shell, 1), 3);
        verify(volume.activeFocus);
        keyClick(Qt.Key_Delete);
        compare(Harness.volume(shell, 1), 0);
        // Other keys are commands still.
        keyClick(Qt.Key_Space);
        verify(shell.transport.playing);
        keyClick(Qt.Key_Space);
        keyClick(Qt.Key_Escape);
        verify(!volume.activeFocus);
        verify(findChild(view, "session").activeFocus);
        keyClick(Qt.Key_Right);
        compare(shell.session.selectedCount, 1);
    }

    function test_a_held_enter_opens_or_closes_the_value_once() {
        const view = mixerView();
        const volume = findChild(strip(view, 0), "volume");
        const field = findChild(volume, "valueField");
        for (const key of [Qt.Key_Return, Qt.Key_Enter]) {
            volume.forceActiveFocus(Qt.TabFocusReason);
            Harness.holdKey(volume, key);
            verify(volume.editing);
            verify(field.activeFocus);
            field.text = "-3";
            Harness.holdKey(volume, key);
            verify(!volume.editing);
            compare(volume.control.text, "-3.0 dB");
        }
    }

    function test_mute_and_solo() {
        const view = mixerView();
        const shell = view.shell;
        const mute = findChild(strip(view, 0), "mute");
        mouseClick(mute);
        compare(mute.text, "Muted");
        verify(!mute.contentItem.truncated);
        verify(mute.on);
        mouseClick(mute);
        compare(mute.text, "Mute");

        mouseClick(findChild(strip(view, 0), "solo"));
        mouseClick(findChild(strip(view, 1), "solo"));
        verify(!Harness.soloed(shell, 0));
        verify(Harness.soloed(shell, 1));
        verify(!findChild(strip(view, 1), "solo").contentItem.truncated);
        mouseClick(findChild(strip(view, 0), "solo"), 5, 5, Qt.LeftButton, Qt.ControlModifier);
        verify(Harness.soloed(shell, 0));
        verify(Harness.soloed(shell, 1));
        // Reached with Tab, Enter presses it.
        const second = findChild(strip(view, 1), "mute");
        second.forceActiveFocus(Qt.TabFocusReason);
        // Held down, once.
        Harness.holdKey(second, Qt.Key_Return);
        verify(second.on);
        Harness.holdKey(second, Qt.Key_Enter);
        verify(!second.on);
        const solo = findChild(strip(view, 1), "solo");
        solo.forceActiveFocus(Qt.TabFocusReason);
        keyClick(Qt.Key_Return, Qt.ShiftModifier);
        verify(!Harness.soloed(shell, 1));
    }

    function test_meters_move_and_the_over_mark_stays() {
        const view = mixerView();
        const shell = view.shell;
        const meter = findChild(strip(view, 0), "meter");
        const over = findChild(strip(view, 0), "over");
        verify(!shell.mixer.metersMoving);
        verify(!shell.mixer.everyFrame);
        compare(over.opacity, 0);
        Harness.setLevel(shell, 0, 1.5, 0.2);
        verify(meter.over);
        compare(over.opacity, 1);
        // Read every frame until it has fallen, and then left alone.
        tryVerify(() => shell.mixer.everyFrame);
        tryVerify(() => !shell.mixer.metersMoving, 10000);
        tryVerify(() => !shell.mixer.everyFrame);
        verify(meter.over);
        verify(findChild(view, "clearOvers").visible);
        mouseClick(over);
        verify(!meter.over);
        verify(!findChild(view, "clearOvers").visible);
    }

    function test_the_delay_is_shown() {
        const view = mixerView();
        const label = findChild(view, "delayLabel");
        verify(!label.visible);
        compare(findChild(view, "mixerDelay").text, "Delay: None");
        Harness.setDelay(view.shell, 480, 10);
        verify(label.visible);
        compare(label.text, "Delay 10.0 ms (480 samples)");
        compare(findChild(view, "mixerDelay").text, "Delay: 10.0 ms (480 samples)");
    }

    function test_a_track_selected_in_one_view_is_selected_in_the_other() {
        const view = mixerView();
        const shell = view.shell;
        shell.run("view.both");
        const grid = findChild(view, "sessionGrid");
        tryVerify(() => grid.height > shell.session.headerHeight);
        const headers = findChild(view, "trackHeaders");
        tryVerify(() => headers.itemAtIndex(1) !== null);
        mouseClick(grid, shell.session.sceneWidth + shell.session.columnWidth * 1.5, 8);
        verify(headers.itemAtIndex(1).selected);
        verify(!headers.itemAtIndex(0).selected);
        verify(strip(view, 1).selected);
        compare(shell.devices.trackName, "MIDI 1");

        mouseClick(headers.itemAtIndex(0), 40, 8);
        verify(headers.itemAtIndex(0).selected);
        verify(strip(view, 0).selected);
        compare(shell.devices.trackName, "Audio 1");
        verify(!shell.workspace.clipVisible);
        // A MIDI track says that it cannot be heard.
        compare(findChild(headers.itemAtIndex(1), "trackProblem").text, "No instrument");
        verify(findChild(headers.itemAtIndex(1), "trackProblem").visible);
        verify(!findChild(headers.itemAtIndex(0), "trackProblem").visible);

        // A double-click on a header opens its devices.
        mouseDoubleClickSequence(headers.itemAtIndex(1), 40, 8);
        const chain = findChild(view, "deviceChain");
        tryVerify(() => chain.visible);
        tryVerify(() => chain.activeFocus);
    }

    function test_return_tracks_are_added_from_the_mixer() {
        const view = mixerView();
        mouseClick(findChild(view, "addReturn"));
        const strips = findChild(view, "strips");
        tryCompare(strips, "count", 5);
        tryVerify(() => strip(view, 3).name === "Return 2");
        verify(strip(view, 3).selected);
        tryCompare(findChild(strip(view, 0), "sends"), "count", 2);
        view.shell.run("track.delete");
        tryCompare(strips, "count", 4);
    }

    function test_a_held_enter_runs_a_button_once() {
        const view = mixerView();
        const strips = findChild(view, "strips");
        for (const key of [Qt.Key_Return, Qt.Key_Enter]) {
            const count = strips.count;
            const button = findChild(view, "addReturn");
            button.forceActiveFocus(Qt.TabFocusReason);
            Harness.holdKey(button, key);
            tryCompare(strips, "count", count + 1);
        }
    }
}
