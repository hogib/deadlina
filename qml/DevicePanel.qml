// SPDX-License-Identifier: GPL-3.0-or-later
//
// One device of the chain: its name, bypass, its own window if it has one,
// what is wrong with it, and its parameters as a generic panel
// (docs/design/15-plugin-hosting.md, "Editor windows", 4). Drag the title to
// move it within the chain; the menu does the rest. Layout and bindings only.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

Rectangle {
    id: root

    required property Shell shell
    required property int index
    required property string deviceId
    required property string name
    required property string vendor
    required property string kindText
    required property bool bypassed
    required property string problem
    required property var parameters
    required property bool hasEditor
    required property bool editorOpen

    readonly property Appearance look: shell.appearance
    readonly property DeviceChainController chain: shell.devices
    readonly property bool current: chain.currentRow === index

    color: look.surface
    border.color: current ? look.focus : look.divider
    border.width: current ? 2 : 1
    Accessible.role: Accessible.Grouping
    Accessible.name: qsTr("%1, %2").arg(name).arg(kindText)
    Accessible.description: problem

    TapHandler {
        onTapped: root.chain.setCurrentRow(root.index)
    }

    Rectangle {
        id: header
        objectName: "deviceTitle"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: root.border.width
        height: titleText.implicitHeight + root.look.unit
        color: root.look.raised

        Label {
            id: titleText
            anchors.left: parent.left
            anchors.right: menuButton.left
            anchors.margins: root.look.unit / 2
            anchors.verticalCenter: parent.verticalCenter
            elide: Text.ElideRight
            font.bold: true
            text: root.name
            color: root.bypassed ? root.look.mutedText : root.look.text
        }

        DragHandler {
            id: mover
            target: null
            yAxis.enabled: false
            onActiveChanged: {
                if (active)
                    root.chain.beginMove(root.index);
            }
            onCentroidChanged: {
                const view = root.ListView.view;
                if (active && view)
                    root.chain.dragMove(Math.floor(root.mapToItem(view.contentItem, centroid.position).x / (root.width + view.spacing)));
            }
            onGrabChanged: transition => {
                if (transition === PointerDevice.UngrabExclusive)
                    root.chain.endMove();
                else if (transition === PointerDevice.CancelGrabExclusive)
                    root.chain.cancelMove();
            }
            onCanceled: root.chain.cancelMove()
        }

        ToggleButton {
            id: menuButton
            objectName: "deviceMenuButton"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            shell: root.shell
            on: false
            text: "⋯"
            Accessible.name: qsTr("More for %1").arg(root.name)
            explanation: qsTr("Duplicate or remove %1, or move or copy it to another track.").arg(root.name)
            onActivated: {
                root.chain.setCurrentRow(root.index);
                menu.popup(menuButton, 0, menuButton.height);
            }
        }
    }

    Menu {
        id: menu
        objectName: "deviceMenu"
        property var targets: []

        onAboutToShow: targets = root.chain.targetsFor(root.index)
        onClosed: root.shell.workspace.returnFocus()

        MenuItem {
            objectName: "duplicateDevice"
            text: qsTr("Duplicate")
            onTriggered: root.chain.duplicate(root.index)
        }

        MenuItem {
            objectName: "removeDevice"
            text: qsTr("Remove")
            onTriggered: root.chain.remove(root.index)
        }

        Menu {
            id: moveMenu
            title: qsTr("Move to Track")
            enabled: menu.targets.length > 0

            Instantiator {
                model: menu.targets
                onObjectAdded: (index, object) => moveMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => moveMenu.removeItem(object)
                delegate: MenuItem {
                    required property var modelData
                    text: modelData.name
                    onTriggered: root.chain.moveToTrack(root.index, modelData.trackId)
                }
            }
        }

        Menu {
            id: copyMenu
            title: qsTr("Copy to Track")
            enabled: menu.targets.length > 0

            Instantiator {
                model: menu.targets
                onObjectAdded: (index, object) => copyMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => copyMenu.removeItem(object)
                delegate: MenuItem {
                    required property var modelData
                    text: modelData.name
                    onTriggered: root.chain.copyToTrack(root.index, modelData.trackId)
                }
            }
        }
    }

    Row {
        id: switches
        anchors.left: parent.left
        anchors.top: header.bottom
        anchors.margins: root.look.unit / 2
        spacing: root.look.unit / 2

        ToggleButton {
            objectName: "bypass"
            shell: root.shell
            on: !root.bypassed
            text: root.bypassed ? qsTr("Bypassed") : qsTr("On")
            Accessible.name: root.bypassed ? qsTr("%1 is bypassed").arg(root.name) : qsTr("%1 is on").arg(root.name)
            explanation: qsTr("Turns %1 on or off. While it is bypassed the sound passes through unchanged.").arg(root.name)
            onActivated: root.chain.toggleBypass(root.index)
        }

        ToggleButton {
            objectName: "editor"
            visible: root.hasEditor
            shell: root.shell
            on: root.editorOpen
            text: root.editorOpen ? qsTr("Close Window") : qsTr("Open Window")
            explanation: qsTr("Opens the window %1 brings with it, or closes it.").arg(root.name)
            onActivated: root.chain.toggleEditor(root.index)
        }
    }

    Label {
        id: problemText
        objectName: "deviceProblem"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: switches.bottom
        anchors.margins: root.look.unit / 2
        visible: root.problem !== ""
        wrapMode: Text.WordWrap
        text: qsTr("⚠ %1").arg(root.problem)
        color: root.look.warning
    }

    // Plugins can have thousands of parameters; only those in sight are
    // made.
    ListView {
        id: panel
        objectName: "parameters"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: problemText.visible ? problemText.bottom : switches.bottom
        anchors.bottom: parent.bottom
        anchors.margins: root.look.unit / 2
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        spacing: root.look.unit / 4
        model: root.parameters
        Accessible.role: Accessible.List
        Accessible.name: qsTr("Parameters of %1").arg(root.name)

        ScrollBar.vertical: ScrollBar {}

        delegate: ValueSlider {
            required property string modelData

            width: ListView.view.width
            shell: root.shell
            owner: root.name
            kind: ParameterControl.DeviceParameter
            device: root.deviceId
            parameter: modelData
        }

        Label {
            anchors.centerIn: parent
            width: parent.width
            visible: panel.count === 0 && root.problem === ""
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: qsTr("No parameters.")
            color: root.look.mutedText
        }
    }

    // Where a dragged device goes: a bar at the side it comes to.
    Rectangle {
        objectName: "dropMark"
        visible: root.chain.dropRow === root.index && !root.current
        x: root.chain.dropRow < root.chain.currentRow ? 0 : root.width - width
        width: root.look.unit / 2
        height: parent.height
        color: root.look.accent
    }
}
