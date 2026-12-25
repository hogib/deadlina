// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arrangement's place in the window: track headers from the track list
// model beside the timeline, a custom scene-graph item
// (docs/design/13-architecture.md, "The interface"). Headers are a list
// view, which makes items only for the rows in sight, scrolled with the
// timeline. Layout and bindings only.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

PaneFrame {
    id: root

    readonly property ArrangementController arrangement: shell.arrangement
    readonly property alias timeline: timeline
    /// The session's grid, onto which clips can be dragged.
    property Item sessionView: null

    pane: Workspace.Arrangement
    title: qsTr("Arrangement")
    explanation: qsTr("Clips at fixed places in time, played from left to right: tracks are rows. Drag clips to move them, Ctrl+drag to copy, drag their ends to trim; Alt turns snapping off while dragging.")

    Label {
        id: snapLabel
        objectName: "snapLabel"
        anchors.left: parent.left
        anchors.top: parent.top
        width: headers.width
        height: root.arrangement.rulerHeight
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        color: root.look.mutedText
        text: root.arrangement.snapText
    }

    ListView {
        id: headers
        objectName: "trackHeaders"
        anchors.left: parent.left
        anchors.top: snapLabel.bottom
        anchors.bottom: parent.bottom
        width: 24 * root.look.unit
        visible: count > 0
        clip: true
        interactive: false
        model: root.shell.tracks
        contentY: root.arrangement.scrollY
        Accessible.role: Accessible.List
        Accessible.name: qsTr("Track headers")

        WheelHandler {
            onWheel: event => root.arrangement.scrollBy(0, -event.angleDelta.y / 120 * 48)
        }

        delegate: Rectangle {
            id: header

            required property string trackId
            required property string name
            required property string kindText
            required property color trackColour
            required property string problem
            readonly property bool selected: root.shell.selection.track === trackId

            width: ListView.view.width
            height: root.arrangement.trackHeight
            color: root.look.raised
            border.color: selected ? root.look.focus : root.look.divider
            border.width: selected ? 2 : 1
            Accessible.role: Accessible.ListItem
            Accessible.name: qsTr("%1, %2 track").arg(header.name).arg(header.kindText)
            Accessible.description: header.problem
            Accessible.selected: selected
            Accessible.onPressAction: root.shell.pressTrack(header.trackId, 1)

            // Not a TapHandler: the pane's own would take the keys back
            // from the devices that a double-click opens.
            MouseArea {
                anchors.fill: parent
                onClicked: {
                    root.forceActiveFocus();
                    root.shell.pressTrack(header.trackId, 1);
                }
                onDoubleClicked: root.shell.pressTrack(header.trackId, 2)
            }

            Rectangle {
                id: swatch
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: root.look.unit
                color: header.trackColour
            }

            Label {
                anchors.left: swatch.right
                anchors.leftMargin: root.look.unit
                anchors.right: kind.left
                anchors.top: parent.top
                anchors.topMargin: root.look.unit / 2
                elide: Text.ElideRight
                text: header.name
                color: root.look.text
            }

            Label {
                id: kind
                anchors.right: parent.right
                anchors.rightMargin: root.look.unit
                anchors.top: parent.top
                anchors.topMargin: root.look.unit / 2
                text: header.kindText
                color: root.look.mutedText
            }

            Label {
                objectName: "trackProblem"
                anchors.left: swatch.right
                anchors.leftMargin: root.look.unit
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.bottomMargin: root.look.unit / 2
                visible: header.problem !== "" && header.height >= 2 * height + root.look.unit
                elide: Text.ElideRight
                text: header.problem
                color: root.look.warning
            }
        }
    }

    ArrangementView {
        id: timeline
        objectName: "timeline"
        anchors.left: headers.right
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        shell: root.shell
        sessionView: root.sessionView
        Accessible.role: Accessible.Canvas
        Accessible.name: qsTr("Timeline")
        Accessible.description: root.arrangement.selectedCount > 0 ? qsTr("%1 clips selected").arg(root.arrangement.selectedCount) : qsTr("No clip selected")
    }

    Label {
        anchors.left: timeline.left
        anchors.leftMargin: 2 * root.look.unit
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        visible: root.shell.tracks.count === 0
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        color: root.look.mutedText
        text: qsTr("The arrangement is empty. Tracks you add appear here as rows; double-click a MIDI track's lane to make a clip there.")
    }
}
