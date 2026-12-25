// SPDX-License-Identifier: GPL-3.0-or-later
//
// The device chain of the selected track, in the detail strip it shares with
// the clip editor (docs/design/12-interaction-principles.md, "Layout", rule
// 5): the devices from left to right as the sound goes through them, and the
// browser they come from beside them. Layout and bindings only.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

PaneFrame {
    id: root

    readonly property DeviceChainController chain: shell.devices

    pane: Workspace.Clip
    title: chain.hasTrack ? qsTr("Devices: %1").arg(chain.trackName) : qsTr("Devices")
    explanation: qsTr("What the selected track's sound goes through, from left to right: on a MIDI track an instrument first, then effects. Drag a device by its title to move it.")

    ShellButton {
        objectName: "browseButton"
        anchors.right: parent.right
        anchors.bottom: parent.top
        anchors.bottomMargin: root.look.unit / 4
        padding: root.look.unit / 2
        shell: root.shell
        command: "devices.browse"
    }

    BrowserPanel {
        id: browser
        objectName: "browser"
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: visible ? 32 * root.look.unit : 0
        visible: root.shell.workspace.browserVisible
        shell: root.shell
    }

    Label {
        id: silent
        objectName: "chainProblem"
        anchors.left: browser.right
        anchors.leftMargin: browser.visible ? root.look.unit : 0
        anchors.right: parent.right
        anchors.top: parent.top
        visible: root.chain.trackProblem !== ""
        elide: Text.ElideRight
        color: root.look.warning
        text: qsTr("⚠ %1: this MIDI track makes no sound until an instrument is first in its chain.").arg(root.chain.trackProblem)
    }

    ListView {
        id: devices
        objectName: "devices"
        anchors.left: silent.left
        anchors.right: parent.right
        anchors.top: silent.visible ? silent.bottom : parent.top
        anchors.bottom: parent.bottom
        orientation: ListView.Horizontal
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        spacing: root.look.unit
        model: root.chain
        currentIndex: root.chain.currentRow
        highlightFollowsCurrentItem: true
        highlightMoveDuration: root.look.animationMs
        Accessible.role: Accessible.List
        Accessible.name: qsTr("Device chain")

        ScrollBar.horizontal: ScrollBar {}

        delegate: DevicePanel {
            width: 32 * root.look.unit
            height: devices.height
            shell: root.shell
        }
    }

    Label {
        objectName: "chainHint"
        anchors.centerIn: devices
        width: Math.min(devices.width, 60 * root.look.unit)
        visible: devices.count === 0
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        color: root.look.mutedText
        text: root.chain.hasTrack ? qsTr("%1 has no devices. “Show Device Browser” (%2) lists what can be added.").arg(root.chain.trackName).arg(root.shell.commands.command("devices.browse").shortcut) : qsTr("Select a track by its header to see its devices here.")
    }

    Connections {
        target: root.shell.workspace
        function onBrowserShown() {
            browser.takeKeys();
        }
    }
}
