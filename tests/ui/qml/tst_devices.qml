// SPDX-License-Identifier: GPL-3.0-or-later
//
// The device chain and the browser in the main window, driven by the pointer
// and the keys.
import QtQuick
import Lina.Shell
import Lina.Ui
import LinaTest

ShellTestCase {
    name: "Devices"

    // A MIDI and an audio track, the first selected, its chain on screen.
    function chainView(): MainView {
        const view = makeView();
        const shell = view.shell;
        Harness.setPlugins(shell, ["Echo"]);
        shell.run("track.addMidi");
        shell.run("track.addAudio");
        shell.run("track.next");
        keyClick(Qt.Key_4, Qt.ControlModifier);
        tryVerify(() => findChild(view, "deviceChain").activeFocus);
        return view;
    }

    function addNamed(view: MainView, name: string) {
        const search = findChild(view, "deviceSearch");
        if (!search.visible || !search.activeFocus)
            keyClick(Qt.Key_B, Qt.ControlModifier);
        tryVerify(() => search.activeFocus);
        search.selectAll();
        typeText(name);
        keyClick(Qt.Key_Return);
    }

    function panel(view: MainView, row: int): Item {
        const devices = findChild(view, "devices");
        tryVerify(() => devices.itemAtIndex(row) !== null);
        waitForPolish(devices);
        return devices.itemAtIndex(row);
    }

    function test_the_strip_shows_what_the_selection_is_about() {
        const view = chainView();
        const shell = view.shell;
        verify(!findChild(view, "clipEditor").visible);
        verify(findChild(view, "chainProblem").visible);
        verify(findChild(view, "chainHint").text.includes("MIDI 1"));
        Harness.addMidiClip(shell, 0, 0, 4);
        shell.arrangement.selectAll();
        verify(findChild(view, "clipEditor").visible);
        verify(!findChild(view, "deviceChain").visible);
        keyClick(Qt.Key_4, Qt.ControlModifier);
        verify(findChild(view, "deviceChain").visible);
        keyClick(Qt.Key_3, Qt.ControlModifier);
        tryVerify(() => findChild(view, "clipEditor").activeFocus);
    }

    function test_devices_are_added_from_the_browser() {
        const view = chainView();
        const shell = view.shell;
        addNamed(view, "ech");
        compare(Harness.devices(shell, 0), ["Echo"]);
        // The search keeps the keys, to go on adding.
        addNamed(view, "organ");
        compare(Harness.devices(shell, 0), ["Organ", "Echo"]);
        verify(!findChild(view, "chainProblem").visible);

        const search = findChild(view, "deviceSearch");
        search.clear();
        const offers = findChild(view, "deviceOffers");
        compare(offers.count, 3);
        keyClick(Qt.Key_Down);
        compare(offers.currentIndex, 1);
        keyClick(Qt.Key_Down);
        tryVerify(() => offers.itemAtIndex(2) !== null);
        verify(offers.itemAtIndex(2).details.includes("crashed"));
        // A failed plugin is not added.
        keyClick(Qt.Key_Return);
        compare(Harness.devices(shell, 0).length, 2);
        offers.positionViewAtIndex(1, ListView.Beginning);
        tryVerify(() => offers.itemAtIndex(1) !== null);
        waitForPolish(offers);
        mouseDoubleClickSequence(offers.itemAtIndex(1));
        compare(Harness.devices(shell, 0).length, 3);
        keyClick(Qt.Key_Escape);
        // The first Escape may be the double-click's; the keys are back.
        tryVerify(() => findChild(view, "deviceChain").activeFocus);
        compare(findChild(view, "scanText").text, "Plugins found: 2, failed: 1");
        verify(!findChild(view, "scanButton").enabled);
        keyClick(Qt.Key_B, Qt.ControlModifier);
        verify(!search.visible);
    }

    function test_a_held_enter_adds_one_device() {
        const view = chainView();
        const search = findChild(view, "deviceSearch");
        keyClick(Qt.Key_B, Qt.ControlModifier);
        tryVerify(() => search.activeFocus);
        typeText("echo");
        Harness.holdKey(search, Qt.Key_Return);
        compare(Harness.devices(view.shell, 0), ["Echo"]);
        Harness.holdKey(search, Qt.Key_Enter);
        compare(Harness.devices(view.shell, 0), ["Echo", "Echo"]);
    }

    function test_a_device_is_bypassed_dragged_and_removed() {
        const view = chainView();
        const shell = view.shell;
        addNamed(view, "echo");
        shell.run("devices.browse");
        shell.run("edit.duplicate");
        shell.run("device.bypass");
        compare(shell.devices.count, 2);
        compare(findChild(panel(view, 1), "bypass").text, "Bypassed");
        verify(panel(view, 1).current);
        mouseClick(findChild(panel(view, 0), "bypass"));
        compare(findChild(panel(view, 0), "bypass").text, "Bypassed");
        mouseClick(findChild(panel(view, 0), "bypass"));
        compare(findChild(panel(view, 0), "bypass").text, "On");

        // By its title to the other's place: the bypassed one is first then.
        const title = findChild(panel(view, 0), "deviceTitle");
        const width = panel(view, 0).width;
        mousePress(title, 20, 8);
        for (let step = 1; step <= 6; ++step)
            mouseMove(title, 20 + width * step / 6, 8);
        compare(shell.devices.dropRow, 1);
        verify(findChild(panel(view, 1), "dropMark").visible);
        mouseRelease(title, 20 + width, 8);
        compare(shell.document.undoText, "Undo Move Echo");
        compare(shell.devices.dropRow, -1);
        verify(panel(view, 0).bypassed);
        verify(!panel(view, 1).bypassed);
        keyClick(Qt.Key_Delete);
        compare(Harness.devices(shell, 0), ["Echo"]);
        verify(panel(view, 0).bypassed);
    }

    function test_the_menu_copies_to_another_track() {
        const view = chainView();
        const shell = view.shell;
        addNamed(view, "echo");
        mouseClick(findChild(panel(view, 0), "deviceMenuButton"));
        const menu = findChild(panel(view, 0), "deviceMenu");
        tryVerify(() => menu.opened);
        // The audio track and the master.
        compare(menu.targets.length, 2);
        compare(menu.targets[0].name, "Audio 1");
        const copy = menu.menuAt(3);
        compare(copy.title, "Copy to Track");
        tryCompare(copy, "count", 2);
        copy.itemAt(0).triggered();
        compare(Harness.devices(shell, 1), ["Echo"]);
        // The menu's keys are its own.
        keyClick(Qt.Key_Down);
        keyClick(Qt.Key_Return);
        tryVerify(() => !menu.visible);
        compare(Harness.devices(shell, 0), ["Echo", "Echo"]);
        tryVerify(() => findChild(view, "deviceChain").activeFocus);
    }

    function test_an_open_menu_has_its_keys_to_itself() {
        const view = chainView();
        const shell = view.shell;
        addNamed(view, "echo");
        shell.run("devices.browse");
        const menu = findChild(panel(view, 0), "deviceMenu");
        mouseClick(findChild(panel(view, 0), "deviceMenuButton"));
        tryVerify(() => menu.opened);
        keyClick(Qt.Key_Delete);
        compare(Harness.devices(shell, 0), ["Echo"]);
        verify(menu.opened);
        keyClick(Qt.Key_Escape);
        tryVerify(() => !menu.visible);
        // Closed, the key is the chain's again.
        tryVerify(() => findChild(view, "deviceChain").activeFocus);
        keyClick(Qt.Key_Delete);
        compare(Harness.devices(shell, 0), []);
    }

    function test_a_generic_panel_shows_and_sets_parameters() {
        const view = chainView();
        const shell = view.shell;
        addNamed(view, "echo");
        shell.run("devices.browse");
        Harness.setParameters(shell, 0, 0, 500);
        const parameters = findChild(panel(view, 0), "parameters");
        tryCompare(parameters, "count", 500);
        waitForPolish(parameters);
        // Only those in sight are items.
        verify(parameters.contentItem.children.length < 60);
        const first = parameters.itemAtIndex(0);
        compare(first.control.name, "Parameter 0");
        compare(first.control.text, "50 %");
        mouseDrag(first.groove, 40, 8, first.groove.width / 4, 0);
        const set = Harness.parameter(shell, 0, 0, "p0");
        verify(set > 0.55 && set < 0.8);
        compare(shell.document.undoText, "Undo Change Parameter 0");

        // A click types a value.
        mouseClick(first.groove, 40, 8);
        tryVerify(() => first.editing);
        typeText("30");
        keyClick(Qt.Key_Enter);
        fuzzyCompare(Harness.parameter(shell, 0, 0, "p0"), 0.3, 1e-6);
        // Changing a value leaves the panel where it was scrolled to.
        parameters.contentY = 200;
        shell.run("edit.undo");
        compare(parameters.contentY, 200);

        const editor = findChild(panel(view, 0), "editor");
        verify(editor.visible);
        mouseClick(editor);
        compare(editor.text, "Close Window");
    }

    function test_a_scan_that_ends_leaves_the_chosen_device_chosen() {
        const view = chainView();
        const shell = view.shell;
        keyClick(Qt.Key_B, Qt.ControlModifier);
        tryVerify(() => findChild(view, "deviceSearch").activeFocus);
        const offers = findChild(view, "deviceOffers");
        keyClick(Qt.Key_Down);
        compare(offers.currentIndex, 1);
        // An effect that comes before it was found.
        Harness.setPlugins(shell, ["Chorus", "Echo"]);
        compare(offers.count, 4);
        compare(offers.currentIndex, 2);
        keyClick(Qt.Key_Return);
        compare(Harness.devices(shell, 0), ["Echo"]);
        // It is gone: nothing takes its place under the Enter key.
        Harness.setPlugins(shell, ["Chorus"]);
        compare(offers.currentIndex, -1);
        keyClick(Qt.Key_Return);
        compare(Harness.devices(shell, 0), ["Echo"]);
        keyClick(Qt.Key_Down);
        compare(offers.currentIndex, 0);
    }

    function test_another_track_selected_by_key_ends_a_parameter_drag() {
        const view = chainView();
        const shell = view.shell;
        addNamed(view, "echo");
        shell.run("devices.browse");
        Harness.setParameters(shell, 0, 0, 3);
        const parameters = findChild(panel(view, 0), "parameters");
        tryCompare(parameters, "count", 3);
        waitForPolish(parameters);
        const groove = parameters.itemAtIndex(0).groove;
        mousePress(groove, 40, 8);
        for (let step = 1; step <= 5; ++step)
            mouseMove(groove, 40 + 8 * step, 8);
        const set = Harness.parameter(shell, 0, 0, "p0");
        verify(set > 0.5);
        keyClick(Qt.Key_Right, Qt.AltModifier);
        compare(shell.devices.trackName, "Audio 1");
        // The panel is gone, and its drag is one finished step.
        tryCompare(shell.document, "undoText", "Undo Change Parameter 0");
        compare(Harness.parameter(shell, 0, 0, "p0"), set);
        keyClick(Qt.Key_Escape);
        compare(Harness.parameter(shell, 0, 0, "p0"), set);
        mouseRelease(view, 5, 5);
        shell.run("edit.undo");
        compare(Harness.parameter(shell, 0, 0, "p0"), -1);
    }

    function test_a_missing_plugin_says_so() {
        const view = chainView();
        addNamed(view, "echo");
        Harness.setMissing(view.shell, 0, 0);
        const problem = findChild(panel(view, 0), "deviceProblem");
        verify(problem.visible);
        verify(problem.text.includes("Echo by Somebody"));
    }
}
