import QtQuick

Item {
  property var bar: null
  property string text: ""
  property int fontSize: 12
  property real horizontalMargin: 6
  property bool active: false
  property bool useActiveColor: true
  property string tooltipText: ""
  readonly property real labelWidth: 24
  signal pressed(int buttonCode)
}
