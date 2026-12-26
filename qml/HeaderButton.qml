// SPDX-License-Identifier: GPL-3.0-or-later
//
// A small button on a header of the arrangement, that acts on the row it is
// on. It looks and explains itself like ShellButton, which runs a command
// for the whole window. Clicking does not take the keys from the pane that
// has them; Tab reaches it.
import QtQuick
import QtQuick.Controls.Basic
import Lina.Ui

Button {
    id: control

    required property Shell shell
    /// What the help area says.
    required property string explanation
    /// What it is called where its text is only a sign.
    property string title: text
    readonly property Appearance look: shell.appearance

    focusPolicy: Qt.TabFocus
    leftPadding: look.unit / 2
    rightPadding: look.unit / 2
    topPadding: 0
    bottomPadding: 0
    Accessible.name: title
    Accessible.description: explanation
    Keys.onReturnPressed: click()
    Keys.onEnterPressed: click()

    onActiveFocusChanged: {
        if (activeFocus)
            shell.workspace.showHelp(title, explanation);
    }

    HoverHandler {
        onHoveredChanged: {
            if (hovered)
                control.shell.workspace.showHelp(control.title, control.explanation);
            else
                control.shell.workspace.clearHelp(control.title);
        }
    }

    background: Rectangle {
        radius: control.look.unit / 2
        color: control.highlighted ? control.look.accent : (control.down ? control.look.divider : control.look.raised)
        border.color: control.visualFocus ? control.look.focus : control.look.divider
        border.width: control.visualFocus ? 2 : 1
    }

    contentItem: Text {
        text: control.text
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        color: control.highlighted ? control.look.onAccent : control.look.text
    }
}
