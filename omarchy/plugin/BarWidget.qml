import QtQuick
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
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
    sentence_translation: false,
    translation_state: "idle",
    prompt_preset: "daily",
    prompt_is_custom: false,
    cet_gloss: false,
    schema: "quanpin",
    shuangpin_schema: "xiaohe",
    fuzzy_pinyin: false,
    api_configured: false,
    api_provider: "local",
    api_target_host: "",
    api_is_local: true,
    startup_language: "en",
    ctlMissing: false,
    message: ""
  })
  property bool watchEverHealthy: false
  property int reconnectAttempts: 0
  property bool pendingOpen: false
  property string lastStatusLine: ""
  readonly property int maxReconnectAttempts: 5
  readonly property bool watchHealthy: root.watchEverHealthy && watchProc.running

  readonly property string controlPath: "arong-studyctl"
  readonly property bool isLeader: ipc.enabled === true
  readonly property var panelItem: panelLoader.item
  readonly property bool opened: root.panelItem ? root.panelItem.opened === true : false
  readonly property bool popoutSwitchClosing: root.panelItem
    ? root.panelItem.popoutSwitchClosing === true
    : false
  readonly property real openPanelIndicatorWidth: button.labelWidth
  readonly property real openPanelIndicatorHeight: button.implicitHeight
  readonly property string label: root.computeLabel(root.status, false)
  readonly property string verticalLabel: root.computeLabel(root.status, true)
  readonly property string computedTooltip: root.plainTooltipText(root.computeTooltip(root.status))

  Commons.Translations {
    id: strings
    directory: Qt.resolvedUrl("i18n")
  }

  function plainTooltipText(value) {
    return String(value || "").replace(/[\u0000-\u0008\u000B\u000C\u000E-\u001F\u007F]/g, "").replace(/</g, "\u2039").replace(/>/g, "\u203A")
  }

  function clampPlainField(value, maxLen) {
    const clean = String(value || "").replace(/[\u0000-\u001F\u007F]/g, " ").trim()
    return clean.length > maxLen ? clean.slice(0, maxLen) : clean
  }

  function sanitizeStatusPayload(raw) {
    if (!raw || typeof raw !== "object") return null
    raw.im = root.clampPlainField(raw.im, 64)
    raw.prompt_preset = root.clampPlainField(raw.prompt_preset || "daily", 32)
    raw.shuangpin_schema = root.clampPlainField(raw.shuangpin_schema || "xiaohe", 32)
    raw.api_provider = root.clampPlainField(raw.api_provider || "local", 32)
    raw.api_target_host = root.clampPlainField(raw.api_target_host, 128)
    raw.message = root.clampPlainField(raw.message, 160)
    return raw
  }

  function presetDisplayName(preset) {
    if (preset === "casual") return strings.t("panel.preset.casual")
    if (preset === "academic") return strings.t("panel.preset.academic")
    if (preset === "creative") return strings.t("panel.preset.creative")
    if (preset === "daily") return strings.t("panel.preset.daily")
    return String(preset || "daily")
  }

  function computeLabel(state, compact) {
    const prefix = compact ? "bar.vertical." : "bar.label."
    if (!state || state.ready !== true) return strings.t(prefix + "notReady")
    if (state.active !== true) return strings.t(prefix + "en")
    if (state.translation_state === "offline") return strings.t(prefix + "offline")
    if (state.translation_state === "unconfigured") return strings.t(prefix + "unconfigured")
    if (state.translation_state === "pending") return strings.t(prefix + "pending")
    if (state.sentence_translation === true && state.output_mode === "en") {
      return strings.t(prefix + "enTranslate")
    }
    return strings.t(prefix + "cn")
  }

  function computeTooltip(state) {
    if (!state || state.ready !== true) {
      let msg = ""
      if (state && typeof state.message === "string" && state.message.length > 0) {
        msg = state.message
      } else {
        msg = strings.t("bar.status.connecting")
      }
      return strings.t("bar.tooltip.notReady").arg(msg)
    }

    let modeText = strings.t("bar.tooltip.mode.english")
    if (state.active === true) {
      if (state.sentence_translation === true) {
        if (state.api_configured !== true) {
          modeText = strings.t("bar.tooltip.mode.unconfigured")
        } else if (state.output_mode === "cn") {
          modeText = strings.t("bar.tooltip.mode.sentenceCn")
        } else {
          modeText = strings.t("bar.tooltip.mode.sentenceEn")
        }
      } else {
        modeText = strings.t("bar.tooltip.mode.pinyin")
      }
    }

    const presetText = root.presetDisplayName(state.prompt_preset)
    const schemaText = state.schema === "shuangpin"
      ? strings.t("panel.schema.shuangpin").arg(strings.t("panel.shuangpin." + (state.shuangpin_schema || "xiaohe")))
      : strings.t("panel.schema.quanpin")
    const cetText = state.cet_gloss === true ? strings.t("common.on") : strings.t("common.off")
    return strings.t("bar.tooltip.ready").arg(modeText).arg(presetText).arg(schemaText).arg(cetText)
  }

  function applyStatus(value) {
    if (!value || typeof value !== "object") return
    root.status = value
    const target = root.panelItem
    if (target && typeof target.applyStatus === "function") {
      target.applyStatus(value)
    }
  }

  function syncPeers(value) {
    const items = root.bar && typeof root.bar.moduleWidgets === "function"
      ? root.bar.moduleWidgets(root.moduleName)
      : [root]
    for (let i = 0; i < items.length; ++i) {
      if (items[i] && typeof items[i].applyStatus === "function") {
        items[i].applyStatus(value)
      }
    }
  }

  function startWatch() {
    if (!root.isLeader) return
    reconnectTimer.stop()
    if (!watchProc.running) {
      watchProc.running = true
    }
  }

  function refreshStatus() {
    if (!root.isLeader) return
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
    const target = root.panelItem
    if (!target) return
    if ("bar" in target) target.bar = root.bar
    if ("settings" in target) target.settings = root.settings
    if ("anchorItem" in target) target.anchorItem = button
    if ("hostWidget" in target) target.hostWidget = root
    if ("controlPath" in target) target.controlPath = root.controlPath
    if (typeof target.applyStatus === "function") target.applyStatus(root.status)
  }

  function open() {
    if (!panelLoader.active) {
      root.pendingOpen = true
      panelLoader.active = true
      return
    }
    const target = root.panelItem
    if (target && typeof target.open === "function") target.open()
  }

  function close() {
    root.pendingOpen = false
    const target = root.panelItem
    if (target && typeof target.close === "function") target.close()
  }

  function togglePanel() {
    if (root.opened) root.close()
    else root.open()
  }

  function closeForPopoutSwitch() {
    root.pendingOpen = false
    const target = root.panelItem
    if (target && typeof target.closeForPopoutSwitch === "function") target.closeForPopoutSwitch()
  }

  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  onBarChanged: root.injectPanel()
  onSettingsChanged: root.injectPanel()
  onIsLeaderChanged: {
    if (root.isLeader) {
      root.startWatch()
    } else {
      reconnectTimer.stop()
      watchProc.running = false
    }
  }
  Component.onCompleted: {
    if (root.isLeader) {
      root.startWatch()
    }
  }

  Loader {
    id: panelLoader
    active: false
    source: Qt.resolvedUrl("Panel.qml")
    visible: false
    onLoaded: {
      root.injectPanel()
      if (root.pendingOpen) {
        root.pendingOpen = false
        Qt.callLater(function() {
          const target = root.panelItem
          if (target && typeof target.open === "function") target.open()
        })
      }
    }
  }

  Process {
    id: watchProc
    command: [root.controlPath, "watch"]

    stdout: SplitParser {
      onRead: function(line) {
        const rawLine = String(line || "")
        if (rawLine.length > 16384) return
        const trimmed = rawLine.trim()
        if (trimmed === "" || trimmed === root.lastStatusLine) return
        try {
          const parsed = root.sanitizeStatusPayload(JSON.parse(trimmed))
          if (parsed && typeof parsed === "object") {
            root.lastStatusLine = trimmed
            parsed.ctlMissing = false
            root.watchEverHealthy = true
            root.reconnectAttempts = 0
            root.syncPeers(parsed)
          }
        } catch (error) {
          // Ignore partial or malformed lines on the stream.
        }
      }
    }

    onExited: function(exitCode, exitStatus) {
      root.lastStatusLine = ""
      if (!root.isLeader) return
      if (exitCode === 127) {
        root.syncPeers({
          ready: false,
          active: false,
          im: "",
          mode: "unknown",
          output_mode: "en",
          sentence_translation: false,
          translation_state: "idle",
          prompt_preset: "daily",
          prompt_is_custom: false,
          cet_gloss: false,
          schema: "quanpin",
          shuangpin_schema: "xiaohe",
          fuzzy_pinyin: false,
          api_configured: false,
          api_provider: "local",
          api_target_host: "",
          api_is_local: true,
          startup_language: "en",
          ctlMissing: true,
          message: strings.t("bar.status.notInstalled")
        })
        return
      }

      if (root.reconnectAttempts < root.maxReconnectAttempts) {
        root.reconnectAttempts = root.reconnectAttempts + 1
        reconnectTimer.interval = Math.min(30000, 1000 * Math.pow(2, root.reconnectAttempts - 1))
        reconnectTimer.start()
      } else {
        root.syncPeers({
          ready: false,
          active: false,
          im: "",
          mode: "unknown",
          output_mode: "en",
          sentence_translation: false,
          translation_state: "idle",
          prompt_preset: "daily",
          prompt_is_custom: false,
          cet_gloss: false,
          schema: "quanpin",
          shuangpin_schema: "xiaohe",
          fuzzy_pinyin: false,
          api_configured: false,
          api_provider: "local",
          api_target_host: "",
          api_is_local: true,
          startup_language: "en",
          ctlMissing: false,
          message: root.watchEverHealthy
            ? strings.t("bar.status.disconnected")
            : strings.t("bar.status.notEnabled")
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
          const text = String(statusStdout.text || "")
          if (text.length > 16384) return
          const parsed = root.sanitizeStatusPayload(JSON.parse(text || "{}"))
          if (parsed && typeof parsed === "object") {
            parsed.ctlMissing = false
            root.syncPeers(parsed)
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
        root.broadcast("refreshStatus")
      }
    }
  }

  Commons.ShellIpc {
    id: ipc
    target: "community.arong-study-ime"

    function refresh(): void { root.broadcast("refreshStatus") }
    function toggle(): void { root.togglePanel() }
    function open(): void { root.open() }
    function close(): void { root.close() }
    function show(): void { root.open() }
    function hide(): void { root.close() }
    function toggleInput(): void { root.toggleLanguage() }
    function toggleOutput(): void { root.toggleOutputMode() }
    function toggleSentence(): void { root.toggleSentenceTranslation() }
  }

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: root.vertical ? root.verticalLabel : root.label
    fontSize: Style.font.caption
    horizontalMargin: 6
    active: root.status.ready === true && root.status.active === true
    useActiveColor: true
    tooltipText: root.computedTooltip

    onPressed: function(buttonCode) {
      if (buttonCode === Qt.LeftButton) {
        root.togglePanel()
      } else if (buttonCode === Qt.RightButton) {
        if (root.status.ready !== true) {
          root.open()
        } else if (root.status.active === true) {
          root.toggleOutputMode()
        } else {
          root.toggleLanguage()
        }
      } else if (buttonCode === Qt.MiddleButton) {
        root.toggleSentenceTranslation()
      }
    }
  }
}
