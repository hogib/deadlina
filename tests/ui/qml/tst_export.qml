// SPDX-License-Identifier: GPL-3.0-or-later
//
// The export dialog: reached by its shortcut, its choices, the export that
// runs behind its progress bar, and the ways out.
import QtQuick
import Lina.Shell
import Lina.Ui
import LinaTest

ShellTestCase {
    name: "Export"

    function openDialog(): MainView {
        const view = makeView();
        keyClick(Qt.Key_T, Qt.ControlModifier | Qt.ShiftModifier);
        Harness.addMidiClip(view.shell, 0, 0, 4);
        keyClick(Qt.Key_E, Qt.ControlModifier);
        tryCompare(findChild(view, "exportDialog"), "opened", true);
        return view;
    }

    // Popups live in the window's overlay, not in the view.
    function part(view: MainView, name: string): Item {
        const item = findChild(findChild(view, "exportDialog").contentItem, name) ?? findChild(findChild(view, "exportDialog").footer, name);
        verify(item !== null, name);
        return item;
    }

    function test_choices() {
        const view = openDialog();
        const exporter = view.shell.exporter;
        compare(part(view, "exportSummary").text, "Length: 0:04.0");
        mouseClick(part(view, "exportFlac"));
        compare(exporter.flac, true);
        compare(part(view, "exportBitDepth").count, 2);
        mouseClick(part(view, "exportWav"));
        compare(part(view, "exportBitDepth").count, 3);
        compare(part(view, "exportBitDepth").displayText, "24-bit");
        compare(part(view, "exportSampleRate").displayText, "48000 Hz");
        mouseClick(part(view, "exportLoop"));
        compare(exporter.loopRange, true);
        verify(!part(view, "exportTail").enabled);
        mouseClick(part(view, "exportArrangement"));
        compare(exporter.loopRange, false);
        verify(part(view, "exportStart").enabled);
        // The application's own keys wait.
        keyClick(Qt.Key_T, Qt.ControlModifier);
        compare(view.shell.tracks.count, 1);
        keyClick(Qt.Key_Escape);
        tryCompare(exporter, "open", false);
        tryCompare(findChild(view, "exportDialog"), "visible", false);
        keyClick(Qt.Key_T, Qt.ControlModifier);
        compare(view.shell.tracks.count, 2);
    }

    function test_an_export_shows_how_it_ends() {
        const view = openDialog();
        const exporter = view.shell.exporter;
        const file = Harness.scratchFile("export-dialog.wav");
        exporter.start(file);
        // Making the file safe takes as long as a busy disk needs.
        tryCompare(exporter, "state", ExportController.Done, 60000);
        verify(part(view, "exportMessage").text.includes("export-dialog.wav"));
        verify(!part(view, "exportStart").visible);
        compare(part(view, "exportLeave").text, "Close");
        mouseClick(part(view, "exportLeave"));
        tryCompare(exporter, "open", false);
    }

    function test_escape_cancels_an_export_and_then_closes() {
        const view = openDialog();
        const exporter = view.shell.exporter;
        // Long enough to be caught running.
        exporter.tailSeconds = 600;
        exporter.start(Harness.scratchFile("export-cancelled.wav"));
        compare(exporter.state, ExportController.Rendering);
        tryVerify(() => exporter.progress > 0);
        verify(part(view, "exportProgress").visible);
        verify(!part(view, "exportSummary").visible);
        keyClick(Qt.Key_Escape);
        compare(exporter.state, ExportController.Settings);
        keyClick(Qt.Key_Escape);
        compare(exporter.open, false);
    }

    function test_a_failure_is_told() {
        const view = openDialog();
        view.shell.exporter.start(Harness.scratchFile("no/such/folder.wav"));
        tryCompare(view.shell.exporter, "state", ExportController.Failed);
        verify(part(view, "exportMessage").visible);
        // For another try.
        verify(part(view, "exportStart").visible);
    }
}
