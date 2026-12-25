// SPDX-License-Identifier: GPL-3.0-or-later
//
// The device browser beside the device chain: type to narrow it, Up and Down
// to choose, Enter or a double-click to add the device to the selected track.
// Plugins that failed their scan are listed last with the reason
// (docs/design/15-plugin-hosting.md, "Scanning", 4). Looking for plugins goes
// on while everything else works. Layout and bindings only.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

Item {
    id: root

    required property Shell shell
    readonly property Appearance look: shell.appearance
    readonly property DeviceBrowser browser: shell.browser

    function takeKeys() {
        search.forceActiveFocus();
        search.selectAll();
    }

    // Once for as long as the key is held.
    function addByKey(event: KeyEvent) {
        if (!event.isAutoRepeat)
            root.shell.addDevice(root.browser.currentRow);
    }

    onVisibleChanged: {
        // Or the pane would hand the keys to a hidden search.
        if (!visible)
            search.focus = false;
    }

    Accessible.role: Accessible.Pane
    Accessible.name: qsTr("Device browser")

    // Not a binding: the view sets its index itself when the list is renewed.
    Connections {
        target: root.browser

        function onCurrentRowChanged() {
            list.currentIndex = root.browser.currentRow;
        }
    }

    TextField {
        id: search
        objectName: "deviceSearch"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        placeholderText: qsTr("Type to find a device")
        Accessible.name: qsTr("Find a device")
        onTextChanged: root.browser.query = text
        onActiveFocusChanged: {
            if (!activeFocus)
                focus = false;
        }
        Keys.onDownPressed: root.browser.step(1)
        Keys.onUpPressed: root.browser.step(-1)
        Keys.onReturnPressed: event => root.addByKey(event)
        Keys.onEnterPressed: event => root.addByKey(event)
        Keys.onEscapePressed: {
            focus = false;
            root.shell.workspace.returnFocus();
        }
    }

    ListView {
        id: list
        objectName: "deviceOffers"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: search.bottom
        anchors.bottom: status.top
        anchors.topMargin: root.look.unit / 2
        anchors.bottomMargin: root.look.unit / 2
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: root.browser
        Component.onCompleted: currentIndex = root.browser.currentRow
        section.property: "section"
        Accessible.role: Accessible.List
        Accessible.name: qsTr("Devices")

        ScrollBar.vertical: ScrollBar {}

        section.delegate: Label {
            required property string section

            width: ListView.view.width
            topPadding: root.look.unit / 2
            font.bold: true
            text: section
            color: root.look.mutedText
        }

        delegate: ItemDelegate {
            id: entry

            required property int index
            required property string name
            required property string vendor
            required property string format
            required property string reason
            readonly property string details: reason !== "" ? qsTr("%1: %2").arg(format).arg(reason) : (vendor !== "" ? qsTr("%1, %2").arg(vendor).arg(format) : format)

            width: ListView.view.width
            highlighted: ListView.isCurrentItem
            focusPolicy: Qt.NoFocus
            Accessible.name: qsTr("%1, %2").arg(name).arg(details)
            onClicked: root.browser.currentRow = index
            onDoubleClicked: root.shell.addDevice(index)
            onHoveredChanged: {
                if (hovered)
                    root.shell.workspace.showHelp(name, reason !== "" ? qsTr("This plugin failed when it was examined: %1. It is not tried again until it changes or you ask for it.").arg(reason) : qsTr("%1. Double-click to add it to the selected track.").arg(details));
                else
                    root.shell.workspace.clearHelp(name);
            }

            contentItem: Column {
                Label {
                    width: parent.width
                    elide: Text.ElideRight
                    text: entry.reason !== "" ? qsTr("⚠ %1").arg(entry.name) : entry.name
                    color: entry.highlighted ? root.look.onAccent : root.look.text
                }

                Label {
                    width: parent.width
                    elide: Text.ElideRight
                    text: entry.details
                    color: entry.highlighted ? root.look.onAccent : root.look.mutedText
                }
            }

            background: Rectangle {
                color: entry.highlighted ? root.look.accent : "transparent"
                radius: root.look.unit / 2
            }
        }

        Label {
            objectName: "browserHint"
            anchors.centerIn: parent
            width: parent.width
            visible: list.count === 0
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: root.look.mutedText
            text: search.text !== "" ? qsTr("No device matches “%1”.").arg(search.text) : (root.browser.scanning ? qsTr("Plugins appear here once they have been examined.") : qsTr("No plugins were found. LINA looks for VST3 and LV2 plugins in their usual folders."))
        }
    }

    Column {
        id: status
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        spacing: root.look.unit / 2

        Label {
            objectName: "scanText"
            width: parent.width
            elide: Text.ElideRight
            text: root.browser.scanText
            color: root.look.mutedText
        }

        Row {
            spacing: root.look.unit / 2

            ShellButton {
                objectName: "scanButton"
                visible: !root.browser.scanning
                shell: root.shell
                command: "plugins.scan"
                label: qsTr("Look for New")
            }

            ShellButton {
                objectName: "rescanButton"
                visible: !root.browser.scanning
                shell: root.shell
                command: "plugins.rescan"
                label: qsTr("Rescan All")
            }

            ShellButton {
                objectName: "cancelScanButton"
                visible: root.browser.scanning
                shell: root.shell
                command: "plugins.cancelScan"
                label: qsTr("Stop")
            }
        }
    }
}
