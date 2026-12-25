// SPDX-License-Identifier: GPL-3.0-or-later
//
// The session's place in the window: the grid of slots, a custom
// scene-graph item (docs/design/13-architecture.md, "The interface"), with
// "back to arrangement" above it while any track is suspended, and a hint
// when there is nothing to show yet (principle 9). Layout and bindings only.
import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

PaneFrame {
    id: root

    readonly property SessionController session: shell.session
    readonly property alias grid: grid
    /// The arrangement's timeline, onto which clips can be dragged.
    property Item arrangementView: null

    pane: Workspace.Session
    title: qsTr("Session")
    explanation: qsTr("Clips in slots, launched in time with each other: tracks are columns and scenes are rows. The triangle at a slot's left launches it; the squares along the bottom stop a track.")

    ShellButton {
        id: back
        objectName: "backToArrangement"
        anchors.right: parent.right
        anchors.bottom: parent.top
        anchors.bottomMargin: root.look.unit / 2
        visible: root.session.anySuspended
        shell: root.shell
        command: "session.backToArrangement"
    }

    SessionGridView {
        id: grid
        objectName: "sessionGrid"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: mixer.top
        shell: root.shell
        arrangementView: root.arrangementView
        visible: root.shell.tracks.count > 0 && root.session.sceneCount > 0
        Accessible.role: Accessible.Table
        Accessible.name: qsTr("Session grid")
        Accessible.description: root.session.selectedCount > 0 ? qsTr("%1 slots selected").arg(root.session.selectedCount) : qsTr("No slot selected")
    }

    Label {
        objectName: "sessionHint"
        anchors.centerIn: grid
        width: Math.min(parent.width, 60 * root.look.unit)
        visible: !grid.visible
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        color: root.look.mutedText
        text: root.shell.tracks.count === 0 ? qsTr("The session is empty. Add a track with “Add Audio Track” (%1) or “Add MIDI Track” (%2), then put clips into its slots.").arg(root.shell.commands.command("track.addAudio").shortcut).arg(root.shell.commands.command("track.addMidi").shortcut) : qsTr("There are no scenes yet. “Add Scene” in the command list (%1) adds a row of slots.").arg(root.shell.commands.command("app.commands").shortcut)
    }

    // The mixer, folded out under the track columns (docs/design/12,
    // "Layout", rule 6).
    MixerArea {
        id: mixer
        objectName: "mixer"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: visible ? Math.round(Math.min(36 * root.look.unit, parent.height * 0.7)) : 0
        visible: root.shell.workspace.mixerVisible
        shell: root.shell
    }
}
