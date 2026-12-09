import QtQuick

Item {
  property string moduleName: ""
  property var bar: null
  property var settings: null
  readonly property bool vertical: bar ? bar.vertical === true : false
  function broadcast(methodName: string): void {}
}
