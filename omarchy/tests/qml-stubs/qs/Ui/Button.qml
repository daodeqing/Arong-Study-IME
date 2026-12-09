import QtQuick

Item {
  property string text: ""
  property string iconText: ""
  property real iconRotation: 0
  property bool leftAlign: false
  property bool selected: false
  property bool bordered: false
  property bool hasCursor: false
  property color foreground: "#ffffff"
  property string fontFamily: "sans-serif"
  signal clicked()
  signal hovered(bool isHovered)
}
