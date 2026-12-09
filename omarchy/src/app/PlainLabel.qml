import QtQuick
import QtQuick.Controls

// Plain-text Label wrapper so remote API responses, D-Bus values, and paths
// never promote to HTML/rich text via Qt's Text.AutoText default.
Label {
    textFormat: Text.PlainText
}
