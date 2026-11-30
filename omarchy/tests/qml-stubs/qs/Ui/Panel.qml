import QtQuick

Item {
  property string moduleName: ""
  property string ipcTarget: ""
  property bool manageIpc: true
  property var bar: null
  property var settings: null
  property bool opened: false
  property bool popoutSwitchClosing: false
  property var controller: ({ show: function() {}, hide: function() {} })
  function closeForPopoutSwitch(): void {}
}
