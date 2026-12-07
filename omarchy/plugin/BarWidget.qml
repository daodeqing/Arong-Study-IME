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
    schema: "quanpin",
    shuangpin_schema: "xiaohe",
    fuzzy_pinyin: false,
    api_configured: false,
    startupLanguage: "en",
    label: "--",
    tooltip: "",
    message: "正在连接阿龍学习输入法..."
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
    if (state.translation_state === "offline") return "离线"
    if (state.translation_state === "unconfigured") return "未配置"
    if (state.translation_state === "pending") return "译…"
    if (state.sentence_translation === true && state.output_mode === "en") return "EN译"
    return "中"
  }

  function computeTooltip(state) {
    if (!state || state.ready !== true) {
      var msg = (state && typeof state.message === "string" && state.message.length > 0)
        ? state.message
        : "尚未完成初始化配置"
      return msg + "\n点击打开配置与向导"
    }
    if (typeof state.tooltip === "string" && state.tooltip.length > 0) {
      return state.tooltip
    }
    var modeText = state.active === true
      ? (state.sentence_translation === true
          ? ("阿龍学习输入法（" + (state.output_mode === "cn" ? "中文输出" : "英文整句译文") + "）")
          : "阿龍学习输入法（中文拼音）")
      : "英文直通"
    var presetText = typeof state.prompt_preset === "string" && state.prompt_preset.length > 0
      ? state.prompt_preset
      : "daily"
    var cetText = state.cet_gloss === true ? "开启" : "关闭"
    var schemaText = state.schema === "shuangpin" ? "双拼" : "全拼"
    return modeText
      + "\n场景: " + presetText + " | 方案: " + schemaText + " | CET-4/6: " + cetText
      + "\n左键切换中英 · 右键打开学习面板"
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
          ? "未安装 arong-studyctl 控制端"
          : "阿龍学习输入法尚未启用"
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
          schema: "quanpin",
          shuangpin_schema: "xiaohe",
          fuzzy_pinyin: false,
          api_configured: false,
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
          schema: "quanpin",
          shuangpin_schema: "xiaohe",
          fuzzy_pinyin: false,
          api_configured: false,
          startupLanguage: "en",
          label: "--",
          tooltip: "",
          message: "状态监听已断开，点击重连或打开引导"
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
