// SPDX-License-Identifier: GPL-3.0-or-later
//
// One track's mixer strip (docs/design/09-mixer-routing-and-devices.md, "The
// mixer strip"): mute, solo, pan and a send per return track at the left, the
// meter and the volume at the right. The master has the volume and the meter
// only, and return tracks have no sends. Layout and bindings only.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

Rectangle {
    id: root

    required property Shell shell
    required property string trackId
    required property string name
    required property string kind
    required property string kindText
    required property color trackColour
    required property bool muted
    required property bool soloed

    readonly property Appearance look: shell.appearance
    readonly property bool selected: shell.selection.track === trackId

    color: look.surface
    border.color: selected ? look.focus : look.divider
    border.width: selected ? 2 : 1
    Accessible.role: Accessible.Grouping
    Accessible.name: qsTr("Mixer strip of %1, %2 track").arg(name).arg(kindText)

    // Below everything else. Not a TapHandler: the pane's own would take the
    // keys back from the devices that a double-click opens.
    MouseArea {
        anchors.fill: parent
        onClicked: root.shell.pressTrack(root.trackId, 1)
        onDoubleClicked: root.shell.pressTrack(root.trackId, 2)
    }

    Rectangle {
        id: title
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: root.border.width
        height: caption.implicitHeight + root.look.unit / 2
        color: root.look.raised

        Rectangle {
            id: swatch
            width: root.look.unit / 2
            height: parent.height
            color: root.trackColour
        }

        Label {
            id: caption
            anchors.left: swatch.right
            anchors.right: parent.right
            anchors.margins: root.look.unit / 2
            anchors.verticalCenter: parent.verticalCenter
            elide: Text.ElideRight
            text: root.name
            color: root.look.text
        }
    }

    Column {
        id: left
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.margins: root.look.unit / 2
        width: root.width - right.width - 1.5 * root.look.unit
        spacing: root.look.unit / 4
        visible: root.kind !== "master"

        ToggleButton {
            objectName: "mute"
            width: parent.width
            shell: root.shell
            on: root.muted
            text: root.muted ? qsTr("Muted") : qsTr("Mute")
            explanation: qsTr("Silences %1. Its devices go on running, so it comes back at once.").arg(root.name)
            onActivated: root.shell.mixer.toggleMute(root.trackId)
        }

        ToggleButton {
            objectName: "solo"
            width: parent.width
            shell: root.shell
            on: root.soloed
            text: root.soloed ? qsTr("Soloed") : qsTr("Solo")
            explanation: qsTr("Lets %1 be heard alone, with the return tracks. With Ctrl or Shift it joins the tracks already soloed.").arg(root.name)
            onActivated: modifiers => root.shell.mixer.toggleSolo(root.trackId, (modifiers & (Qt.ControlModifier | Qt.ShiftModifier)) !== 0)
        }

        ValueSlider {
            objectName: "pan"
            width: parent.width
            shell: root.shell
            stacked: true
            owner: root.name
            kind: ParameterControl.Pan
            track: root.trackId
        }
    }

    // A row per return track; only those in sight are made.
    ListView {
        id: sends
        objectName: "sends"
        anchors.left: left.left
        anchors.top: left.bottom
        anchors.topMargin: root.look.unit / 4
        anchors.bottom: title.top
        width: left.width
        visible: root.kind === "audio" || root.kind === "midi"
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        spacing: root.look.unit / 4
        model: visible ? root.shell.mixer.returns : null
        Accessible.role: Accessible.List
        Accessible.name: qsTr("Sends of %1").arg(root.name)

        ScrollBar.vertical: ScrollBar {}

        delegate: ValueSlider {
            required property string trackId

            width: ListView.view.width
            shell: root.shell
            stacked: true
            owner: root.name
            kind: ParameterControl.Send
            track: root.trackId
            target: trackId
        }
    }

    Item {
        id: right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: title.top
        anchors.margins: root.look.unit / 2
        width: 6.5 * root.look.unit

        ToggleButton {
            id: over
            objectName: "over"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            shell: root.shell
            on: false
            opacity: meter.over ? 1 : 0
            enabled: meter.over
            text: qsTr("Over")
            explanation: qsTr("The level of %1 has been over full scale. Click to clear the mark.").arg(root.name)
            onActivated: root.shell.mixer.clearOver(root.trackId)

            background: Rectangle {
                color: root.look.raised
                border.color: root.look.error
                border.width: 2
            }

            contentItem: Text {
                text: over.text
                font.bold: true
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                color: root.look.error
            }
        }

        LevelMeter {
            id: meter
            objectName: "meter"
            anchors.left: parent.left
            y: volume.y + volume.groove.y
            width: 2.5 * root.look.unit
            height: volume.groove.height
            shell: root.shell
            track: root.trackId
            Accessible.role: Accessible.Indicator
            Accessible.name: over ? qsTr("Level of %1, has been over full scale").arg(root.name) : qsTr("Level of %1").arg(root.name)

            TapHandler {
                onTapped: root.shell.mixer.clearOver(root.trackId)
            }
        }

        ValueSlider {
            id: volume
            objectName: "volume"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: over.bottom
            anchors.topMargin: root.look.unit / 4
            anchors.bottom: parent.bottom
            anchors.bottomMargin: root.look.unit / 4
            shell: root.shell
            vertical: true
            grooveMargin: 3 * root.look.unit
            owner: root.name
            kind: ParameterControl.Volume
            track: root.trackId
        }
    }
}
