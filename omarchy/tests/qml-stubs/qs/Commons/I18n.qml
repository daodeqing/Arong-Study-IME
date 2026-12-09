pragma Singleton
import QtQuick

QtObject {
  readonly property string language: "en"
  readonly property bool rightToLeft: false
  readonly property string formatLocale: "en_US"
  function formatNumber(value: real, decimals: var): string { return String(value) }
}
