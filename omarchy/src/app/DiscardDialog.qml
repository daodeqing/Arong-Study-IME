import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Dialog {
    id: dialog
    objectName: "discardDialog"
    anchors.centerIn: Overlay.overlay
    modal: true
    focus: true
    title: qsTr("Unsaved changes")
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Material.roundedScale: theme.radius

    property bool rightToLeft: false

    signal saveAndCloseRequested()
    signal discardRequested()

    background: Rectangle {
        color: theme.background
        border.color: theme.colors.selection
        border.width: 1
        radius: theme.radius
    }

    contentItem: ColumnLayout {
        implicitWidth: 380
        spacing: 16
        LayoutMirroring.enabled: dialog.rightToLeft
        LayoutMirroring.childrenInherit: true

        PlainLabel {
            Layout.fillWidth: true
            text: qsTr("You have unsaved configuration changes. Save them before closing?")
            color: theme.foreground
            font.pixelSize: Math.max(12, theme.textSize)
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Item { Layout.fillWidth: true }

            Button {
                id: keepEditingButton
                objectName: "keepEditingButton"
                text: qsTr("Keep Editing")
                Material.roundedScale: theme.radius
                onClicked: dialog.close()
            }

            Button {
                id: discardButton
                objectName: "discardButton"
                text: qsTr("Discard")
                Material.roundedScale: theme.radius
                onClicked: {
                    dialog.close()
                    dialog.discardRequested()
                }
            }

            Button {
                id: saveCloseButton
                objectName: "saveCloseButton"
                text: qsTr("Save & Close")
                highlighted: true
                Material.roundedScale: theme.radius
                onClicked: {
                    dialog.close()
                    dialog.saveAndCloseRequested()
                }
                contentItem: PlainLabel {
                    text: saveCloseButton.text
                    font: saveCloseButton.font
                    color: theme.accentForeground
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }
}
