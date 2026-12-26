// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arrangement's place in the window: track headers from the track list
// model beside the timeline, a custom scene-graph item
// (docs/design/13-architecture.md, "The interface"). Headers, of the tracks
// and of the automation lanes under them, come from models that hold only
// the rows in sight with their places, the same ones the timeline draws at.
// Layout and bindings only.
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
    explanation: qsTr("Clips at fixed places in time, played from left to right: tracks are rows. Drag clips to move them, Ctrl+drag to copy, drag their ends to trim; Alt turns snapping off while dragging. In an automation lane, double-click to add a point.")

    Label {
        id: snapLabel
        objectName: "snapLabel"
        anchors.left: parent.left
        anchors.top: parent.top
        width: headers.width - (reenableAll.visible ? reenableAll.width : 0)
        height: root.arrangement.rulerHeight
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        color: root.look.mutedText
        text: root.arrangement.snapText
    }

    ShellButton {
        id: reenableAll
        objectName: "reenableAutomation"
        anchors.right: headers.right
        anchors.top: parent.top
        height: root.arrangement.rulerHeight
        padding: root.look.unit / 2
        topPadding: 0
        bottomPadding: 0
        visible: root.shell.automation.overriddenCount > 0
        shell: root.shell
        command: "automation.reenableAll"
    }

    Item {
        id: headers
        objectName: "trackHeaders"

        readonly property alias count: trackRows.count

        anchors.left: parent.left
        anchors.top: snapLabel.bottom
        anchors.bottom: parent.bottom
        width: 24 * root.look.unit
        visible: root.shell.tracks.count > 0
        clip: true
        Accessible.role: Accessible.List
        Accessible.name: qsTr("Track headers")

        WheelHandler {
            onWheel: event => root.arrangement.scrollBy(0, -event.angleDelta.y / 120 * 48)
        }

        Item {
            id: rows
            objectName: "headerRows"
            width: parent.width
            y: -root.arrangement.scrollY

            Repeater {
                id: trackRows
                model: root.arrangement.trackHeaders

                delegate: Rectangle {
                    id: header

                    required property int trackRow
                    required property string trackId
                    required property real rowTop
                    required property real rowHeight
                    required property string name
                    required property string kindText
                    required property color trackColour
                    required property string problem
                    required property bool lanesShown
                    readonly property bool selected: root.shell.selection.track === trackId

                    objectName: "trackHeader" + trackRow
                    y: rowTop
                    width: rows.width
                    height: rowHeight
                    color: root.look.raised
                    border.color: selected ? root.look.focus : root.look.divider
                    border.width: selected ? 2 : 1
                    Accessible.role: Accessible.ListItem
                    Accessible.name: qsTr("%1, %2 track").arg(header.name).arg(header.kindText)
                    Accessible.description: header.problem
                    Accessible.selected: selected
                    Accessible.onPressAction: root.shell.pressTrack(header.trackId, 1)

                    // Not a TapHandler: the pane's own would take the keys
                    // back from the devices that a double-click opens.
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
                        anchors.right: lanesButton.visible ? lanesButton.left : parent.right
                        anchors.rightMargin: root.look.unit / 2
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: root.look.unit / 2
                        visible: header.problem !== "" && header.height >= 2 * height + root.look.unit
                        elide: Text.ElideRight
                        text: header.problem
                        color: root.look.warning
                    }

                    HeaderButton {
                        id: lanesButton
                        objectName: "lanesButton" + header.trackRow
                        anchors.right: parent.right
                        anchors.rightMargin: root.look.unit
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: root.look.unit / 2
                        visible: kind.y + kind.height + height + anchors.bottomMargin <= header.height
                        shell: root.shell
                        text: header.lanesShown ? qsTr("Hide lanes") : qsTr("Automation")
                        explanation: qsTr("Shows the automation of %1 in lanes under it, or hides it.").arg(header.name)
                        onClicked: root.arrangement.lanes.toggle(header.trackRow)
                    }
                }
            }

            Repeater {
                id: laneRows
                model: root.arrangement.laneHeaders

                delegate: Rectangle {
                    id: laneHeader

                    required property int trackRow
                    required property int lane
                    required property real rowTop
                    required property real rowHeight
                    required property string name
                    required property color trackColour
                    required property bool automated
                    required property bool overridden

                    objectName: "laneHeader" + trackRow + "." + lane
                    y: rowTop
                    width: rows.width
                    height: rowHeight
                    color: root.look.window
                    border.color: root.look.divider
                    Accessible.role: Accessible.ListItem
                    Accessible.name: laneHeader.overridden ? qsTr("Automation of %1, overridden by hand").arg(laneHeader.name) : (laneHeader.automated ? qsTr("Automation of %1").arg(laneHeader.name) : qsTr("%1, no automation yet").arg(laneHeader.name))

                    Rectangle {
                        id: laneSwatch
                        anchors.left: parent.left
                        anchors.leftMargin: root.look.unit
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: root.look.unit / 2
                        color: laneHeader.trackColour
                    }

                    HeaderButton {
                        id: chooser
                        objectName: "chooseParameter"
                        anchors.left: laneSwatch.right
                        anchors.leftMargin: root.look.unit
                        anchors.right: parent.right
                        anchors.rightMargin: root.look.unit
                        anchors.top: parent.top
                        anchors.topMargin: root.look.unit / 2
                        shell: root.shell
                        text: laneHeader.name
                        explanation: qsTr("Chooses the parameter this lane shows.")
                        onClicked: parameterPopup.openFor(laneHeader.trackRow, laneHeader.lane, chooser)
                    }

                    Row {
                        anchors.right: parent.right
                        anchors.rightMargin: root.look.unit
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: root.look.unit / 2
                        spacing: root.look.unit / 2

                        HeaderButton {
                            objectName: "reenableLane"
                            visible: laneHeader.overridden
                            highlighted: true
                            shell: root.shell
                            text: qsTr("Re-enable")
                            explanation: qsTr("%1 was moved by hand and keeps that value. Lets it follow its automation again.").arg(laneHeader.name)
                            onClicked: root.arrangement.lanes.reenable(laneHeader.trackRow, laneHeader.lane)
                        }
                        HeaderButton {
                            objectName: "addLane"
                            shell: root.shell
                            text: "+"
                            title: qsTr("Add a lane")
                            explanation: qsTr("Shows one more parameter of this track in a lane of its own.")
                            onClicked: root.arrangement.lanes.addLane(laneHeader.trackRow)
                        }
                        HeaderButton {
                            objectName: "removeLane"
                            shell: root.shell
                            text: "−"
                            title: qsTr("Hide this lane")
                            explanation: qsTr("Hides the lane. Its automation stays and is still followed.")
                            onClicked: root.arrangement.lanes.removeLane(laneHeader.trackRow, laneHeader.lane)
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: parameterPopup
        objectName: "parameterPopup"

        property int trackRow: -1
        property int lane: -1

        function openFor(row: int, lane: int, button: Item) {
            parameterPopup.trackRow = row;
            parameterPopup.lane = lane;
            parameterList.model = root.arrangement.lanes.parameterNames(row);
            parameterList.currentIndex = root.arrangement.lanes.parameterIndex(row, lane);
            const place = button.mapToItem(root, 0, button.height);
            parameterPopup.x = place.x;
            parameterPopup.y = Math.max(0, Math.min(place.y, root.height - parameterPopup.height));
            parameterPopup.open();
        }

        parent: root
        width: 32 * root.look.unit
        height: Math.min(parameterList.contentHeight + 2 * padding, root.height)
        padding: root.look.unit / 2
        focus: true
        onOpened: parameterList.forceActiveFocus()

        background: Rectangle {
            color: root.look.raised
            border.color: root.look.divider
        }

        contentItem: ListView {
            id: parameterList
            objectName: "parameterList"

            function choose(index: int) {
                root.arrangement.lanes.chooseParameter(parameterPopup.trackRow, parameterPopup.lane, index);
                parameterPopup.close();
            }

            clip: true
            keyNavigationEnabled: true
            Accessible.role: Accessible.List
            Accessible.name: qsTr("Parameters")
            Keys.onReturnPressed: choose(currentIndex)
            Keys.onEnterPressed: choose(currentIndex)
            ScrollBar.vertical: ScrollBar {}

            delegate: ItemDelegate {
                id: choice

                required property int index
                required property string modelData

                width: ListView.view.width
                text: modelData
                highlighted: ListView.isCurrentItem
                onClicked: parameterList.choose(index)

                contentItem: Text {
                    text: choice.text
                    font: choice.font
                    elide: Text.ElideRight
                    color: choice.highlighted ? root.look.onAccent : root.look.text
                }
                background: Rectangle {
                    color: choice.highlighted ? root.look.accent : root.look.raised
                }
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
        Accessible.description: root.arrangement.lanes.selectedCount > 0 ? qsTr("%1 automation points selected").arg(root.arrangement.lanes.selectedCount) : root.arrangement.selectedCount > 0 ? qsTr("%1 clips selected").arg(root.arrangement.selectedCount) : qsTr("No clip selected")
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
