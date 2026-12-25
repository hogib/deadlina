// SPDX-License-Identifier: GPL-3.0-or-later
//
// The mixer under the session grid (docs/design/12-interaction-principles.md,
// "Layout", rule 6): one strip under each column, scrolling with it. Strips
// are a list view, which makes items only for the columns in sight. Under the
// scenes: the delay being compensated, and adding a return track. Layout and
// bindings only.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

Item {
    id: root

    required property Shell shell
    readonly property Appearance look: shell.appearance
    readonly property SessionController session: shell.session

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Mixer")

    Column {
        id: corner
        width: root.session.sceneWidth - root.look.unit
        topPadding: root.look.unit / 2
        spacing: root.look.unit / 2

        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("Delay: %1").arg(root.shell.mixer.delayText)
            objectName: "mixerDelay"
            color: root.look.mutedText
        }

        ShellButton {
            objectName: "addReturn"
            width: parent.width
            shell: root.shell
            command: "track.addReturn"
            label: qsTr("Add Return")
        }

        ShellButton {
            objectName: "clearOvers"
            width: parent.width
            visible: root.shell.mixer.anyOver
            shell: root.shell
            command: "mixer.clearOvers"
            label: qsTr("Clear Overs")
        }
    }

    ListView {
        id: strips
        objectName: "strips"
        anchors.left: parent.left
        anchors.leftMargin: root.session.sceneWidth
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        orientation: ListView.Horizontal
        interactive: false
        clip: true
        model: root.shell.mixer.strips
        contentX: root.session.scrollX
        Accessible.role: Accessible.List
        Accessible.name: qsTr("Mixer strips")

        delegate: MixerStrip {
            width: root.session.columnWidth
            height: strips.height
            shell: root.shell
        }

        WheelHandler {
            acceptedModifiers: Qt.ShiftModifier
            onWheel: event => root.session.scrollBy(-event.angleDelta.y / 120 * 48, 0)
        }
    }

    // The meters are read once per frame, and only while they have something
    // to show (docs/design/13-architecture.md, "The interface", item 5).
    FrameAnimation {
        id: meters
        running: root.visible && (root.shell.transport.playing || root.shell.mixer.metersMoving)
        onTriggered: root.shell.mixer.poll(frameTime)
    }

    Binding {
        target: root.shell.mixer
        property: "everyFrame"
        value: meters.running
    }
}
