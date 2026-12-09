pragma Singleton
import QtQuick

QtObject {
  function shellQuote(value: string): string { return "'" + String(value).replace(/'/g, "'\\''") + "'" }
  function execDetached(command: string): void {}
}
