// SPDX-License-Identifier: GPL-3.0-or-later
//
// The clip editor's place in the window: for a MIDI clip the note editor
// with its velocity lane, a custom scene-graph item
// (docs/design/13-architecture.md, "The interface"); otherwise a hint.
// It is the detail strip below both views (docs/design/12, "Layout"), which
// the device chain is to share. Layout and bindings only.
import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

PaneFrame {
    id: root

    readonly property ClipEditorController editor: shell.editor

    pane: Workspace.Clip
    title: editor.hasClip ? qsTr("Clip: %1").arg(editor.clipName) : qsTr("Clip")
    explanation: qsTr("The notes of the selected MIDI clip: pitches run up the keyboard, time to the right, velocities in the lane below. Double-click to draw a note, drag notes to move them, drag their ends to change their length.")

    Label {
        id: snapLabel
        objectName: "editorSnap"
        anchors.right: parent.right
        anchors.bottom: parent.top
        anchors.bottomMargin: root.look.unit / 2
        visible: root.editor.midi
        color: root.look.mutedText
        text: root.editor.snapText
    }

    NoteEditorView {
        id: notes
        objectName: "noteEditor"
        anchors.fill: parent
        shell: root.shell
        visible: root.editor.midi
        Accessible.role: Accessible.Canvas
        Accessible.name: qsTr("Note editor")
        Accessible.description: qsTr("%1 notes selected").arg(root.editor.selectedCount)
    }

    Label {
        objectName: "clipHint"
        anchors.centerIn: parent
        width: Math.min(parent.width, 60 * root.look.unit)
        visible: !root.editor.midi
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        color: root.look.mutedText
        text: root.editor.hasClip ? qsTr("This is an audio clip. Its settings are shown here in a later version of LINA.") : qsTr("Select a MIDI clip in the session or the arrangement to edit its notes here; double-click one to open it.")
    }
}
