import QtQuick

Item {
  property var bar: null
  property string text: ""
  property int fontSize: 12
  property real horizontalMargin: 6
  property bool useActiveColor: false
  property string tooltipText: ""
  signal pressed(int buttonCode)
}
