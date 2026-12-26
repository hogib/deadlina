// SPDX-License-Identifier: GPL-3.0-or-later
//
// The control of one value: every volume, pan, send and device parameter is
// shown and changed by one of these (docs/design/12-interaction-principles.md,
// principle 8). Drag it, with Shift finely; double-click to reset it; click
// the value, or press Enter, to type one. With the keys the arrows step it.
// A round mark says that the value follows its automation, a button with the
// letter struck out that it was changed by hand and does not; the button lets
// it follow again.
// What it shows and does is ParameterControl's; Escape gives the keys back
// to the pane.
import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

Item {
    id: root

    required property Shell shell
    /// A ParameterControl.Kind. Not an alias: Qt 6.12.1's QML compiler
    /// crashes on an enumeration given to an alias of another file.
    property int kind: ParameterControl.None
    property alias track: control.track
    property alias target: control.target
    property alias device: control.device
    property alias parameter: control.parameter
    /// Up and down, with the value below, instead of left to right with the
    /// name and value on it.
    property bool vertical: false
    /// For a narrow place: the name on a line of its own.
    property bool stacked: false
    /// Room at the left of an upright control's groove, for a meter.
    property real grooveMargin: 0
    /// Whose value it is, for assistive technology.
    property string owner: ""
    /// Read by ShortcutDispatcher: the arrows, Enter and Delete are this
    /// control's while it has the keys.
    readonly property bool takesValueKeys: true

    readonly property alias control: control
    readonly property alias groove: groove
    property bool editing: false
    readonly property Appearance look: shell.appearance
    readonly property string helpName: owner === "" ? control.name : qsTr("%1: %2").arg(owner).arg(control.name)
    property bool returnToPane: false

    function startEditing(byPointer: bool) {
        root.returnToPane = byPointer;
        field.text = control.text;
        root.editing = true;
        field.forceActiveFocus();
        field.selectAll();
    }

    function finishEditing() {
        if (root.returnToPane)
            root.leave();
        else
            root.forceActiveFocus();
        root.editing = false;
    }

    // The Enter that opened the field may still be held.
    function commitByKey(event: KeyEvent) {
        if (!event.isAutoRepeat)
            root.commit();
    }

    function commit() {
        // A text that is no value stays, to be put right.
        if (control.setText(field.text))
            root.finishEditing();
    }

    function endAbandoned() {
        if (!field.activeFocus)
            root.editing = false;
    }

    function leave() {
        field.focus = false;
        root.focus = false;
        root.shell.workspace.returnFocus();
    }

    implicitHeight: vertical ? 16 * look.unit : groove.height + (stacked ? label.height : 0)
    implicitWidth: vertical ? 7 * look.unit : 16 * look.unit
    visible: control.valid
    activeFocusOnTab: true
    Accessible.role: Accessible.Slider
    Accessible.name: qsTr("%1, %2").arg(helpName).arg(control.text)
    Accessible.description: control.explanation
    Accessible.onIncreaseAction: control.press(Qt.Key_Up, 0)
    Accessible.onDecreaseAction: control.press(Qt.Key_Down, 0)
    Component.onDestruction: control.endDrag()

    onActiveFocusChanged: {
        if (activeFocus)
            shell.workspace.showHelp(helpName, control.explanation);
        else if (!field.activeFocus)
            // Or its pane would hand it the keys next time.
            focus = false;
    }

    Keys.onPressed: event => {
        if (root.editing) {
            // Left over by the text field.
            event.accepted = false;
        } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
            // Once for as long as the key is held.
            if (!event.isAutoRepeat)
                root.startEditing(false);
            event.accepted = true;
        } else if (event.key === Qt.Key_Escape) {
            root.leave();
            event.accepted = true;
        } else {
            event.accepted = control.press(event.key, event.modifiers);
        }
    }

    ParameterControl {
        id: control
        shell: root.shell
        kind: root.kind
    }

    Label {
        id: label
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.rightMargin: automation.width
        anchors.top: parent.top
        visible: root.stacked
        elide: Text.ElideRight
        text: control.name
        color: root.look.mutedText
    }

    Rectangle {
        id: groove
        anchors.left: parent.left
        anchors.leftMargin: root.vertical ? root.grooveMargin : 0
        anchors.right: parent.right
        anchors.top: root.stacked ? label.bottom : parent.top
        height: root.vertical ? root.height - value.height - root.look.unit / 2 : value.implicitHeight + root.look.unit
        color: root.look.window
        border.color: root.activeFocus ? root.look.focus : root.look.divider
        border.width: root.activeFocus ? 2 : 1

        // From where the value starts (silence, the centre) to the value.
        Rectangle {
            readonly property real from: Math.min(control.position, control.origin)
            readonly property real share: Math.abs(control.position - control.origin)
            opacity: 0.45
            color: root.look.accent
            x: root.vertical ? 1 : Math.round(from * parent.width)
            y: root.vertical ? Math.round((1 - from - share) * parent.height) : 1
            width: root.vertical ? parent.width - 2 : Math.round(share * parent.width)
            height: root.vertical ? Math.round(share * parent.height) : parent.height - 2
        }

        // The value itself.
        Rectangle {
            objectName: "valueMark"
            color: root.look.text
            x: root.vertical ? 0 : Math.round(control.position * (parent.width - width))
            y: root.vertical ? Math.round((1 - control.position) * (parent.height - height)) : 0
            width: root.vertical ? parent.width : 2
            height: root.vertical ? 3 : parent.height
        }

        Label {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: root.look.unit / 2
            anchors.rightMargin: value.width + root.look.unit + automation.width
            anchors.verticalCenter: parent.verticalCenter
            visible: !root.vertical && !root.stacked
            elide: Text.ElideRight
            text: control.name
            color: root.look.text
        }

        // A drag ends by how its grab ends, not by `active`; see TempoField.
        DragHandler {
            target: null
            xAxis.enabled: !root.vertical
            yAxis.enabled: root.vertical
            cursorShape: root.vertical ? Qt.SizeVerCursor : Qt.SizeHorCursor
            onActiveChanged: {
                if (active)
                    control.beginDrag();
            }
            onActiveTranslationChanged: {
                if (active)
                    control.drag(root.vertical ? -activeTranslation.y : activeTranslation.x, root.vertical ? groove.height : groove.width, (centroid.modifiers & Qt.ShiftModifier) !== 0);
            }
            onGrabChanged: transition => {
                if (transition === PointerDevice.UngrabExclusive)
                    control.endDrag();
                else if (transition === PointerDevice.CancelGrabExclusive)
                    control.cancelDrag();
            }
            onCanceled: control.cancelDrag()
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: root.vertical ? Qt.SizeVerCursor : Qt.SizeHorCursor
            onClicked: {
                if (!root.vertical)
                    click.restart();
            }
            onDoubleClicked: {
                click.stop();
                control.reset();
            }
        }

        // A click types a value once it cannot become a double-click.
        Timer {
            id: click
            interval: Application.styleHints.mouseDoubleClickInterval
            onTriggered: root.startEditing(true)
        }
    }

    Item {
        id: automation
        width: automated.visible ? automated.width : reenable.visible ? reenable.width : 0
        height: label.implicitHeight
        x: root.vertical ? groove.x + groove.width - width - 2 : root.stacked ? root.width - width : value.x - width - root.look.unit / 2
        y: root.vertical ? groove.y + root.look.unit / 2 : root.stacked ? 0 : groove.y + (groove.height - height) / 2

        Rectangle {
            id: automated
            objectName: "automatedMark"
            visible: control.automated
            width: height
            height: parent.height
            radius: height / 2
            color: root.look.accent

            Label {
                anchors.centerIn: parent
                //: The mark of a value that follows its automation.
                text: qsTr("A")
                color: root.look.onAccent
            }
        }

        HeaderButton {
            id: reenable
            objectName: "reenableControl"
            visible: control.overridden
            height: parent.height
            shell: root.shell
            text: qsTr("A")
            font.strikeout: true
            title: qsTr("Re-enable automation of %1").arg(root.helpName)
            explanation: qsTr("%1 was changed by hand and keeps that value. Lets it follow its automation again.").arg(control.name)
            onClicked: {
                // It goes, and must not take the keys with it.
                if (activeFocus)
                    root.forceActiveFocus();
                control.reenable();
            }
        }
    }

    Label {
        id: value
        objectName: "valueText"
        anchors.right: parent.right
        anchors.rightMargin: root.vertical ? 0 : root.look.unit / 2
        anchors.left: root.vertical ? parent.left : undefined
        y: root.vertical ? root.height - height : groove.y + (groove.height - height) / 2
        horizontalAlignment: root.vertical ? Text.AlignHCenter : Text.AlignRight
        text: control.text
        color: root.look.text

        TapHandler {
            enabled: root.vertical
            onTapped: root.startEditing(true)
        }
    }

    TextField {
        id: field
        objectName: "valueField"
        visible: root.editing
        anchors.left: parent.left
        anchors.right: parent.right
        y: root.vertical ? root.height - height : groove.y
        height: root.vertical ? implicitHeight : groove.height
        padding: root.look.unit / 4
        Accessible.name: root.helpName
        Accessible.description: control.explanation

        // Taken here and not from `accepted`, after which the key would go
        // on to the control itself and start typing again.
        Keys.onReturnPressed: event => root.commitByKey(event)
        Keys.onEnterPressed: event => root.commitByKey(event)
        Keys.onEscapePressed: root.finishEditing()
        onActiveFocusChanged: {
            // Not at once: hiding it while the keys are on their way
            // elsewhere would take them from there.
            if (!activeFocus)
                Qt.callLater(root.endAbandoned);
        }
    }

    HoverHandler {
        onHoveredChanged: {
            if (hovered)
                root.shell.workspace.showHelp(root.helpName, control.explanation);
            else
                root.shell.workspace.clearHelp(root.helpName);
        }
    }
}
