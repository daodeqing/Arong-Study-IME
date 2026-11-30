import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Ui

BarWidget {
  id: root
  moduleName: "community.arong-study-ime"

  property var status: ({
    ready: false,
    active: false,
    im: "",
    mode: "unknown",
    output_mode: "en",
    sentence_translation: true,
    translation_state: "idle",
    prompt_preset: "daily",
    cet_gloss: true,
    startupLanguage: "en",
    label: "--",
    tooltip: "",
    message: "Connecting to Arong Study IME..."
  })
  property bool watchEverHealthy: false
  property int reconnectAttempts: 0
  readonly property int maxReconnectAttempts: 5

  readonly property string controlPath: "arong-studyctl"
  readonly property var panelItem: panelLoader.item
  readonly property bool opened: root.panelItem ? root.panelItem.opened === true : false
  readonly property bool popoutSwitchClosing: root.panelItem
    ? root.panelItem.popoutSwitchClosing === true
    : false
  readonly property string label: root.computeLabel(root.status)
  readonly property string computedTooltip: root.computeTooltip(root.status)

  function computeLabel(state) {
    if (!state || state.ready !== true) return "--"
    if (typeof state.label === "string" && state.label.length > 0) return state.label
    if (state.active !== true) return "en"
    if (state.translation_state === "pending") return "译…"
    if (state.sentence_translation === true && state.output_mode === "en") return "EN译"
    return "cn"
  }

  function computeTooltip(state) {
    if (!state || state.ready !== true) {
      var msg = (state && typeof state.message === "string" && state.message.length > 0)
        ? state.message
        : "Setup required"
      return msg + "\nClick to open guided setup"
    }
    if (typeof state.tooltip === "string" && state.tooltip.length > 0) {
      return state.tooltip
        + "\nLeft click or Ctrl+Space to switch"
        + "\nRight click for study settings"
    }
    var modeText = state.active === true
      ? (state.sentence_translation === true
          ? ("Arong Study (" + (state.output_mode === "cn" ? "CN output" : "EN translation") + ")")
          : "Arong Study (Chinese)")
      : "English input"
    var presetText = typeof state.prompt_preset === "string" && state.prompt_preset.length > 0
      ? state.prompt_preset
      : "daily"
    var cetText = state.cet_gloss === true ? "ON" : "OFF"
    return modeText
      + "\nPreset: " + presetText + " | CET-4/6: " + cetText
      + "\nLeft click or Ctrl+Space to switch"
      + "\nRight click for study settings"
  }

  function applyStatus(value) {
    if (!value || typeof value !== "object") return
    root.status = value
    var target = root.panelItem
    if (target && typeof target.applyStatus === "function") {
      target.applyStatus(value)
    }
  }

  function startWatch() {
    reconnectTimer.stop()
    if (!watchProc.running) {
      watchProc.running = true
    }
  }

  function refreshStatus() {
    root.reconnectAttempts = 0
    if (!watchProc.running) {
      root.startWatch()
    } else if (!statusProc.running) {
      statusProc.running = true
    }
  }

  function runAction(args) {
    if (root.status.ready !== true) {
      root.open()
      return
    }
    if (actionProc.running) return
    actionProc.command = [root.controlPath].concat(args)
    actionProc.running = true
  }

  function toggleLanguage() {
    root.runAction(["--toggle"])
  }

  function toggleOutputMode() {
    root.runAction(["--toggle-output"])
  }

  function toggleSentenceTranslation() {
    root.runAction(["--toggle-sentence"])
  }

  function injectPanel() {
    var target = root.panelItem
    if (!target) return
    if ("bar" in target) target.bar = root.bar
    if ("settings" in target) target.settings = root.settings
    if ("anchorItem" in target) target.anchorItem = button
    if ("hostWidget" in target) target.hostWidget = root
    if ("controlPath" in target) target.controlPath = root.controlPath
    if (typeof target.applyStatus === "function") target.applyStatus(root.status)
  }

  function open() {
    var target = root.panelItem
    if (target && typeof target.open === "function") target.open()
  }

  function close() {
    var target = root.panelItem
    if (target && typeof target.close === "function") target.close()
  }

  function togglePanel() {
    var target = root.panelItem
    if (target && typeof target.toggle === "function") target.toggle()
  }

  function closeForPopoutSwitch() {
    var target = root.panelItem
    if (target && typeof target.closeForPopoutSwitch === "function") target.closeForPopoutSwitch()
  }

  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  onBarChanged: root.injectPanel()
  onSettingsChanged: root.injectPanel()
  Component.onCompleted: root.startWatch()

  Loader {
    id: panelLoader
    active: true
    source: Qt.resolvedUrl("Panel.qml")
    visible: false
    onLoaded: {
      root.injectPanel()
      Qt.callLater(root.injectPanel)
    }
  }

  Process {
    id: watchProc
    command: [root.controlPath, "watch"]

    stdout: SplitParser {
      onRead: function(line) {
        var trimmed = String(line || "").trim()
        if (trimmed === "") return
        try {
          var parsed = JSON.parse(trimmed)
          if (parsed && typeof parsed === "object") {
            root.watchEverHealthy = true
            root.reconnectAttempts = 0
            root.applyStatus(parsed)
          }
        } catch (error) {
          // Ignore partial or malformed lines on the stream.
        }
      }
    }

    onExited: function(exitCode, exitStatus) {
      if (!root.watchEverHealthy) {
        var missingMsg = exitCode === 127
          ? "arong-studyctl is not installed"
          : "Arong Study IME is not configured"
        root.applyStatus({
          ready: false,
          active: false,
          im: "",
          mode: "unknown",
          output_mode: "en",
          sentence_translation: true,
          translation_state: "idle",
          prompt_preset: "daily",
          cet_gloss: true,
          startupLanguage: "en",
          label: "--",
          tooltip: "",
          message: missingMsg
        })
        return
      }

      if (root.reconnectAttempts < root.maxReconnectAttempts) {
        root.reconnectAttempts = root.reconnectAttempts + 1
        reconnectTimer.interval = Math.min(30000, 1000 * Math.pow(2, root.reconnectAttempts - 1))
        reconnectTimer.start()
      } else {
        root.applyStatus({
          ready: false,
          active: false,
          im: "",
          mode: "unknown",
          output_mode: "en",
          sentence_translation: true,
          translation_state: "idle",
          prompt_preset: "daily",
          cet_gloss: true,
          startupLanguage: "en",
          label: "--",
          tooltip: "",
          message: "Event stream disconnected. Click to reconnect or open setup."
        })
      }
    }
  }

  Timer {
    id: reconnectTimer
    interval: 1000
    repeat: false
    running: false
    onTriggered: root.startWatch()
  }

  Process {
    id: statusProc
    command: [root.controlPath, "--status"]

    stdout: StdioCollector {
      id: statusStdout
      waitForEnd: true
      onStreamFinished: {
        try {
          var parsed = JSON.parse(statusStdout.text || "{}")
          if (parsed && typeof parsed === "object") {
            root.applyStatus(parsed)
          }
        } catch (error) {
          // Keep last valid state on transient parse errors.
        }
      }
    }
  }

  Process {
    id: actionProc
    onExited: function(exitCode, exitStatus) {
      if (exitCode !== 0) {
        root.open()
      } else if (!watchProc.running) {
        root.refreshStatus()
      }
    }
  }

  IpcHandler {
    target: "community.arong-study-ime"

    function refresh(): void { root.broadcast("refreshStatus") }
    function toggle(): void { root.toggleLanguage() }
    function toggleOutput(): void { root.toggleOutputMode() }
    function toggleSentence(): void { root.toggleSentenceTranslation() }
    function open(): void { root.open() }
    function close(): void { root.close() }
    function show(): void { root.open() }
    function hide(): void { root.close() }
  }

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: root.label
    fontSize: Style.font.caption
    horizontalMargin: 6
    useActiveColor: root.status.ready === true && root.status.active === true
    tooltipText: root.computedTooltip

    onPressed: function(buttonCode) {
      if (buttonCode === Qt.RightButton) {
        root.togglePanel()
      } else if (buttonCode === Qt.LeftButton) {
        root.toggleLanguage()
      } else if (buttonCode === Qt.MiddleButton) {
        root.toggleSentenceTranslation()
      }
    }
  }
}
