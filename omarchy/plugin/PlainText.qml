import QtQuick
import qs.Commons
import qs.Commons as Commons

// Plain-text wrapper so dynamic plugin text never promotes itself to rich text
// via Qt's Text.AutoText default.
Text {
  textFormat: Text.PlainText
  color: Commons.Color.popups.text
  font.family: Style.font.family
}
