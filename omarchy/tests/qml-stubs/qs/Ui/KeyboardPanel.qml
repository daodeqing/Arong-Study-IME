import QtQuick

Item {
  property var anchorItem: null
  property var owner: null
  property var bar: null
  property bool open: false
  property Item focusTarget: null
  property real contentWidth: 320
  property real contentHeight: 240
  function fittedContentWidth(px: real): real { return px }
  function fittedContentHeight(px: real): real { return px }
}
