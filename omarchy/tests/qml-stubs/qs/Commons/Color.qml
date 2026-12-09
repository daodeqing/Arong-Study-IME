pragma Singleton
import QtQuick

QtObject {
  readonly property color foreground: "#ffffff"
  readonly property color background: "#0e0e10"
  readonly property color urgent: "#ff5555"
  readonly property color accent: "#7aa2f7"
  readonly property color muted: "#888894"
  readonly property PopupColors popups: PopupColors {}
}
