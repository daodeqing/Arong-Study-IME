pragma Singleton
import QtQuick

QtObject {
  readonly property StyleFont font: StyleFont {}
  readonly property var easeOut: [0.23, 1.0, 0.32, 1.0, 1.0, 1.0]
  function space(px: real): real { return px }
  function duration(ms: real): real { return ms }
}
