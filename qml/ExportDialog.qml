// SPDX-License-Identifier: GPL-3.0-or-later
//
// Exporting the arrangement to an audio file: the choices, then how far it
// is, then how it ended. Escape goes back or closes, and cancels an export
// that runs. Layout and bindings only (ExportController).
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import Lina.Ui

Dialog {
    id: dialog

    required property Shell shell
    readonly property ExportController exporter: shell.exporter
    readonly property Appearance look: shell.appearance
    readonly property bool choosing: exporter.state === ExportController.Settings

    anchors.centerIn: Overlay.overlay
    width: Math.min(parent ? parent.width - 4 * look.unit : 0, 64 * look.unit)
    modal: true
    closePolicy: Popup.NoAutoClose
    title: qsTr("Export Audio")
    visible: exporter.open

    function leave() {
        if (exporter.state === ExportController.Rendering)
            exporter.cancel();
        else if (exporter.state !== ExportController.Finishing)
            exporter.close();
    }

    Connections {
        target: dialog.exporter
        function onFileWanted(proposed: url) {
            fileDialog.selectedFile = proposed;
            fileDialog.open();
        }
    }

    FileDialog {
        id: fileDialog
        fileMode: FileDialog.SaveFile
        title: qsTr("Export to a File")
        // No default suffix: a dialog may add it after asking whether to replace a file, and so
        // replace another one unasked. The controller adds the ending and looks for itself.
        nameFilters: dialog.exporter.flac ? [qsTr("FLAC audio (*.flac)")] : [qsTr("WAV audio (*.wav)")]
        onAccepted: dialog.exporter.start(selectedFile)
    }

    component Choice: RadioButton {
        id: choice

        Accessible.name: text
        contentItem: Label {
            leftPadding: choice.indicator.width + choice.spacing
            verticalAlignment: Text.AlignVCenter
            text: choice.text
            color: choice.enabled ? dialog.look.text : dialog.look.mutedText
        }
    }

    contentItem: FocusScope {
        implicitHeight: pages.implicitHeight
        focus: true
        Keys.onEscapePressed: dialog.leave()

        ColumnLayout {
            id: pages
            anchors.left: parent.left
            anchors.right: parent.right
            spacing: dialog.look.unit

            GridLayout {
                Layout.fillWidth: true
                visible: dialog.choosing
                columns: 2
                columnSpacing: 2 * dialog.look.unit
                rowSpacing: dialog.look.unit

                Label {
                    text: qsTr("What")
                    color: dialog.look.mutedText
                }
                ButtonGroup {
                    id: ranges
                }
                RowLayout {
                    Choice {
                        objectName: "exportArrangement"
                        ButtonGroup.group: ranges
                        focus: true
                        text: qsTr("Whole arrangement")
                        checked: !dialog.exporter.loopRange
                        onClicked: dialog.exporter.loopRange = false
                    }
                    Choice {
                        objectName: "exportLoop"
                        ButtonGroup.group: ranges
                        text: qsTr("Loop range")
                        checked: dialog.exporter.loopRange
                        onClicked: dialog.exporter.loopRange = true
                    }
                }

                Label {
                    text: qsTr("Tail")
                    color: dialog.look.mutedText
                }
                RowLayout {
                    enabled: !dialog.exporter.loopRange
                    SpinBox {
                        objectName: "exportTail"
                        from: 0
                        to: 600
                        editable: true
                        value: dialog.exporter.tailSeconds
                        onValueModified: dialog.exporter.tailSeconds = value
                        Accessible.name: qsTr("Seconds after the last clip")
                    }
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("seconds after the last clip, for echoes to ring out")
                        wrapMode: Text.WordWrap
                        color: dialog.look.mutedText
                    }
                }

                Label {
                    text: qsTr("Format")
                    color: dialog.look.mutedText
                }
                ButtonGroup {
                    id: formats
                }
                RowLayout {
                    Choice {
                        objectName: "exportWav"
                        ButtonGroup.group: formats
                        text: "WAV"
                        checked: !dialog.exporter.flac
                        onClicked: dialog.exporter.flac = false
                    }
                    Choice {
                        objectName: "exportFlac"
                        ButtonGroup.group: formats
                        text: "FLAC"
                        checked: dialog.exporter.flac
                        onClicked: dialog.exporter.flac = true
                    }
                }

                Label {
                    text: qsTr("Bit depth")
                    color: dialog.look.mutedText
                }
                ComboBox {
                    objectName: "exportBitDepth"
                    model: dialog.exporter.bitDepths.map(bits => bits === 32 ? qsTr("32-bit floating point") : qsTr("%1-bit").arg(bits))
                    currentIndex: dialog.exporter.bitDepths.indexOf(dialog.exporter.bitDepth)
                    onActivated: index => dialog.exporter.bitDepth = dialog.exporter.bitDepths[index]
                    Accessible.name: qsTr("Bit depth")
                }

                Label {
                    text: qsTr("Sample rate")
                    color: dialog.look.mutedText
                }
                ComboBox {
                    objectName: "exportSampleRate"
                    model: dialog.exporter.sampleRates.map(rate => qsTr("%1 Hz").arg(rate))
                    currentIndex: dialog.exporter.sampleRates.indexOf(dialog.exporter.sampleRate)
                    onActivated: index => dialog.exporter.sampleRate = dialog.exporter.sampleRates[index]
                    Accessible.name: qsTr("Sample rate")
                }
            }

            Label {
                objectName: "exportSummary"
                Layout.fillWidth: true
                visible: dialog.choosing
                text: dialog.exporter.summary
                wrapMode: Text.WordWrap
                color: dialog.look.text
            }
            Label {
                objectName: "exportWarning"
                Layout.fillWidth: true
                visible: dialog.choosing && text !== ""
                text: dialog.exporter.warning
                wrapMode: Text.WordWrap
                color: dialog.look.warning
            }

            Label {
                Layout.fillWidth: true
                visible: dialog.exporter.running
                text: dialog.exporter.state === ExportController.Finishing ? qsTr("Writing the file to the disk…") : qsTr("Exporting: %1 %").arg(Math.floor(100 * dialog.exporter.progress))
                color: dialog.look.text
            }
            ProgressBar {
                objectName: "exportProgress"
                Layout.fillWidth: true
                visible: dialog.exporter.running
                value: dialog.exporter.progress
                Accessible.name: qsTr("Export progress")
            }

            Label {
                objectName: "exportMessage"
                Layout.fillWidth: true
                visible: text !== ""
                text: dialog.exporter.message
                wrapMode: Text.Wrap
                color: dialog.exporter.state === ExportController.Failed ? dialog.look.error : dialog.look.text
            }
        }
    }

    footer: RowLayout {
        spacing: dialog.look.unit

        Item {
            Layout.fillWidth: true
        }
        Button {
            objectName: "exportStart"
            Layout.margins: dialog.look.unit
            visible: dialog.choosing || dialog.exporter.state === ExportController.Failed
            enabled: dialog.exporter.ready
            highlighted: true
            text: qsTr("Choose File and Export…")
            Accessible.name: text
            onClicked: dialog.exporter.chooseFile()
            Keys.onReturnPressed: click()
            Keys.onEnterPressed: click()
            Keys.onEscapePressed: dialog.leave()
        }
        Button {
            objectName: "exportLeave"
            Layout.margins: dialog.look.unit
            enabled: dialog.exporter.state !== ExportController.Finishing
            text: dialog.exporter.state === ExportController.Done ? qsTr("Close") : qsTr("Cancel")
            Accessible.name: text
            onClicked: dialog.leave()
            Keys.onReturnPressed: click()
            Keys.onEnterPressed: click()
            Keys.onEscapePressed: dialog.leave()
        }
    }
}
