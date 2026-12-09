import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Popup {
    id: overlay
    objectName: "shortcutOverlay"
    anchors.centerIn: Overlay.overlay
    modal: true
    focus: true
    padding: 24
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property bool rightToLeft: false

    background: Rectangle {
        color: theme.background
        border.color: theme.colors.selection
        border.width: 1
        radius: theme.radius
    }

    ColumnLayout {
        implicitWidth: 420
        spacing: 12
        LayoutMirroring.enabled: overlay.rightToLeft
        LayoutMirroring.childrenInherit: true

        PlainLabel {
            Layout.fillWidth: true
            text: qsTr("Keyboard Shortcuts")
            font.pixelSize: Math.round(theme.textSize * 1.35)
            font.bold: true
            color: theme.foreground
        }

        Repeater {
            model: [
                { keys: "Ctrl+1 .. Ctrl+4", action: qsTr("Switch settings section") },
                { keys: "Ctrl+S", action: qsTr("Save and apply changes") },
                { keys: "Ctrl+R", action: qsTr("Reload configuration from disk") },
                { keys: "Ctrl+M", action: qsTr("Fetch models from /models") },
                { keys: "Ctrl+T", action: qsTr("Test translation connection") },
                { keys: "Ctrl+F", action: qsTr("Focus model filter") },
                { keys: "F1 / Ctrl+?", action: qsTr("Show or hide keyboard shortcuts") },
                { keys: "Ctrl+Q / Ctrl+W", action: qsTr("Close settings window") }
            ]

            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 16

                PlainLabel {
                    Layout.preferredWidth: 132
                    text: modelData.keys
                    color: theme.accent
                    font.pixelSize: Math.max(12, theme.textSize)
                    font.bold: true
                }

                PlainLabel {
                    Layout.fillWidth: true
                    text: modelData.action
                    color: theme.foreground
                    font.pixelSize: Math.max(12, theme.textSize)
                    wrapMode: Text.Wrap
                }
            }
        }
    }
}
