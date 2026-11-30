pragma Singleton
import QtQuick

QtObject {
  readonly property StyleFont font: StyleFont {}
  function space(px: real): real { return px }
}
