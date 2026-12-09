import QtQuick

Item {
  property bool checked: false
  property bool busy: false
  property bool hasCursor: false
  property color foreground: "#ffffff"
  property color accent: "#7aa2f7"
  signal toggled()
  signal hovered(bool isHovered)
}
