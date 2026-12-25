// SPDX-License-Identifier: GPL-3.0-or-later
//
// A small button that turns something on and off: mute, solo, bypass. Its
// text says which it is, so that the state does not rest on colour alone. A
// click does not take the keys from the pane that has them; Tab reaches it,
// and Enter presses it.
import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

Button {
    id: control

    required property Shell shell
    required property bool on
    required property string explanation
    readonly property Appearance look: shell.appearance

    /// With the modifier keys held.
    signal activated(modifiers: int)

    focusPolicy: Qt.TabFocus
    padding: look.unit / 2
    horizontalPadding: look.unit / 4
    Accessible.name: text
    Accessible.description: explanation
    Accessible.checkable: true
    Accessible.checked: on
    Accessible.onPressAction: activated(Qt.NoModifier)

    // Once for as long as the key is held.
    function pressByKey(event: KeyEvent) {
        if (!event.isAutoRepeat)
            activated(event.modifiers);
    }

    Keys.onReturnPressed: event => pressByKey(event)
    Keys.onEnterPressed: event => pressByKey(event)
    Keys.onEscapePressed: {
        focus = false;
        shell.workspace.returnFocus();
    }

    onActiveFocusChanged: {
        if (activeFocus)
            shell.workspace.showHelp(text, explanation);
        else
            // Or its pane would hand it the keys next time.
            focus = false;
    }

    // Over the button, whose own click does not tell the modifiers.
    MouseArea {
        anchors.fill: parent
        onClicked: mouse => control.activated(mouse.modifiers)
    }

    HoverHandler {
        onHoveredChanged: {
            if (hovered)
                control.shell.workspace.showHelp(control.text, control.explanation);
            else
                control.shell.workspace.clearHelp(control.text);
        }
    }

    background: Rectangle {
        radius: control.look.unit / 2
        color: control.on ? control.look.accent : control.look.raised
        border.color: control.visualFocus ? control.look.focus : control.look.divider
        border.width: control.visualFocus ? 2 : 1
    }

    contentItem: Text {
        text: control.text
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        color: control.on ? control.look.onAccent : control.look.text
    }
}
