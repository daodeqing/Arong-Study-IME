import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Ui

Panel {
  id: root
  moduleName: "community.arong-study-ime"
  ipcTarget: "community.arong-study-ime"
  manageIpc: false

  property var anchorItem: null
  property var hostWidget: null
  property string controlPath: "arong-studyctl"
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
    message: "正在检查阿龍学习输入法状态..."
  })
  property int focusIndex: 0
  property bool advancedExpanded: false
  property bool apiTestRunning: false
  property bool apiTestOk: false
  property string apiTestText: ""
  property string errorText: ""

  readonly property int controlCount: 17
  readonly property int activeControlCount: root.advancedExpanded ? root.controlCount : 7
  readonly property var barIdentity: root.hostWidget || root
  readonly property string setupPath: root.localPath(Qt.resolvedUrl("scripts/setup"))
  readonly property color foreground: root.bar ? root.bar.foreground : Color.foreground
  readonly property color dimForeground: Qt.darker(root.foreground, 1.5)
  readonly property color urgent: root.bar ? root.bar.urgent : Color.urgent
  readonly property color accentColor: Color.accent
  readonly property string fontFamily: root.bar ? root.bar.fontFamily : Style.font.family
  readonly property bool isReady: root.status.ready === true
  readonly property string outputMode: root.status.output_mode === "cn" ? "cn" : "en"
  readonly property bool sentenceTranslation: root.status.sentence_translation === true
  readonly property bool cetGloss: root.status.cet_gloss === true
  readonly property string inputSchema: root.status.schema === "shuangpin" ? "shuangpin" : "quanpin"
  readonly property string shuangpinSchema: typeof root.status.shuangpin_schema === "string" &&
      root.status.shuangpin_schema !== ""
    ? root.status.shuangpin_schema
    : "xiaohe"
  readonly property bool fuzzyPinyin: root.status.fuzzy_pinyin === true
  readonly property bool apiConfigured: root.status.api_configured === true
  readonly property string promptPreset: typeof root.status.prompt_preset === "string"
    ? root.status.prompt_preset
    : "daily"
  readonly property string startupLanguage: root.status.startupLanguage === "cn" ? "cn" : "en"
  readonly property bool commandBusy: actionProc.running || statusProc.running || root.apiTestRunning

  function localPath(url) {
    var value = String(url || "")
    if (value.indexOf("file://") === 0) value = value.substring(7)
    try {
      return decodeURIComponent(value)
    } catch (error) {
      return value
    }
  }

  function applyStatus(value) {
    if (!value || typeof value !== "object") return
    root.status = value
  }

  function shuangpinLabel(name) {
    if (name === "ziranma") return "自然码"
    if (name === "microsoft" || name === "ms") return "微软"
    if (name === "sogou") return "搜狗"
    if (name === "ziguang") return "紫光"
    if (name === "zhinengabc" || name === "abc") return "智能ABC"
    if (name === "guobiao" || name === "gb") return "国标"
    if (name === "pinyinjiajia" || name === "jiajia") return "拼音加加"
    return "小鹤"
  }

  function statusSummary() {
    if (!root.isReady) {
      return String(root.status.message || "尚未完成配置")
    }
    var activeStr = root.status.active === true ? "中文输入已激活" : "英文直通"
    var outStr = root.sentenceTranslation
      ? (root.apiConfigured ? (root.outputMode === "en" ? "EN译" : "中文") : "未配置 API（普通中文）")
      : "普通中文"
    var transStr = ""
    if (root.status.translation_state === "pending") transStr = " · 翻译中…"
    else if (root.status.translation_state === "offline") transStr = " · 离线降级"
    else if (root.status.translation_state === "timeout") transStr = " · 翻译超时"
    else if (root.status.translation_state === "failed") transStr = " · API 异常"
    return activeStr + " · " + outStr + transStr
  }

  function refreshStatus() {
    if (root.controlPath !== "" && !statusProc.running) {
      statusProc.running = true
    }
  }

  function runControl(args) {
    if (root.commandBusy || root.controlPath === "") return
    root.errorText = ""
    actionProc.command = [root.controlPath].concat(args)
    actionProc.running = true
  }

  function toggleOutputMode() {
    if (!root.isReady) return
    root.runControl(["--toggle-output"])
  }

  function toggleSentenceTranslation() {
    if (!root.isReady) return
    root.runControl(["--toggle-sentence"])
  }

  function toggleSchema() {
    if (!root.isReady) return
    root.runControl(["--set-schema", root.inputSchema === "shuangpin" ? "quanpin" : "shuangpin"])
  }

  function toggleFuzzy() {
    if (!root.isReady) return
    root.runControl(["--set-fuzzy", root.fuzzyPinyin ? "off" : "on"])
  }

  function toggleCetGloss() {
    if (!root.isReady) return
    root.runControl(["--set-cet", root.cetGloss ? "off" : "on"])
  }

  function setPromptPreset(preset) {
    if (!root.isReady) return
    if (preset !== "daily" && preset !== "casual" && preset !== "academic" && preset !== "creative") {
      return
    }
    root.runControl(["--set-prompt", preset])
  }

  function toggleAdvanced() {
    root.advancedExpanded = !root.advancedExpanded
    if (!root.advancedExpanded && root.focusIndex > 6) {
      root.focusIndex = 6
    }
  }

  function setStartupLanguage(language) {
    if (language !== "en" && language !== "cn") return
    if (language === "cn" && !root.isReady) return
    root.runControl(["--set-startup", language])
  }

  function testApi() {
    if (root.commandBusy || root.controlPath === "") return
    root.errorText = ""
    root.apiTestOk = false
    root.apiTestText = "正在测试 API 连接…"
    root.apiTestRunning = true
    testApiProc.parsedError = ""
    testApiProc.command = [root.controlPath, "--test-api", "--json"]
    testApiProc.running = true
  }

  function syncTheme() {
    if (root.commandBusy || root.controlPath === "") return
    root.runControl(["--sync-theme"])
  }

  function launchConfig() {
    if (root.commandBusy || root.controlPath === "") return
    root.close()
    Quickshell.execDetached(["omarchy", "launch", "terminal", root.controlPath, "--config"])
  }

  function launchDoctor() {
    if (root.commandBusy || root.controlPath === "") return
    root.close()
    Quickshell.execDetached(["omarchy", "launch", "terminal", root.controlPath, "--doctor", "--pause"])
  }

  function launchSetup() {
    if (root.commandBusy || root.setupPath === "") return
    root.close()
    Quickshell.execDetached(["omarchy", "launch", "terminal", root.setupPath, "--from-ui"])
  }

  function open() {
    root.controller.show()
    root.errorText = ""
    root.apiTestText = ""
    root.advancedExpanded = false
    root.focusIndex = 0
    root.refreshStatus()
    Qt.callLater(function() { keyCatcher.forceActiveFocus() })
  }

  function close() {
    root.controller.hide()
  }

  function toggle() {
    if (root.opened) root.close()
    else root.open()
  }

  function switchPanel(direction) {
    if (root.bar && typeof root.bar.switchPanelFrom === "function") {
      return root.bar.switchPanelFrom(root.barIdentity, direction)
    }
    return false
  }

  function moveFocus(delta) {
    var count = root.activeControlCount
    var step = delta > 0 ? 1 : -1
    root.focusIndex = (root.focusIndex + step + count) % count
  }

  function activateFocused() {
    switch (root.focusIndex) {
      case 0: root.toggleOutputMode(); break
      case 1: root.toggleSentenceTranslation(); break
      case 2: root.setPromptPreset("daily"); break
      case 3: root.setPromptPreset("casual"); break
      case 4: root.setPromptPreset("academic"); break
      case 5: root.setPromptPreset("creative"); break
      case 6: root.toggleAdvanced(); break
      case 7: root.toggleSchema(); break
      case 8: root.toggleFuzzy(); break
      case 9: root.toggleCetGloss(); break
      case 10: root.setStartupLanguage("en"); break
      case 11: root.setStartupLanguage("cn"); break
      case 12: root.testApi(); break
      case 13: root.syncTheme(); break
      case 14: root.launchConfig(); break
      case 15: root.launchDoctor(); break
      case 16: root.launchSetup(); break
      default: break
    }
  }

  Process {
    id: statusProc
    command: [root.controlPath, "--status"]

    stdout: StdioCollector {
      id: statusOut
      waitForEnd: true
      onStreamFinished: {
        try {
          var parsed = JSON.parse(statusOut.text || "{}")
          if (parsed && typeof parsed === "object") {
            root.applyStatus(parsed)
            if (parsed.ready === true && root.hostWidget && typeof root.hostWidget.refreshStatus === "function") {
              root.hostWidget.refreshStatus()
            }
          }
        } catch (error) {
          root.errorText = "无法读取 arong-studyctl 状态。"
        }
      }
    }
  }

  Process {
    id: actionProc

    stderr: StdioCollector {
      id: actionErr
      waitForEnd: true
      onStreamFinished: {
        var value = String(actionErr.text || "").trim()
        if (value !== "") root.errorText = value
      }
    }

    onExited: function(exitCode, exitStatus) {
      if (exitCode === 0) {
        root.errorText = ""
        if (root.hostWidget && typeof root.hostWidget.broadcast === "function") {
          root.hostWidget.broadcast("refreshStatus")
        }
      } else if (root.errorText === "") {
        root.errorText = "命令执行失败（退出码 " + exitCode + "）。"
      }
      root.refreshStatus()
    }
  }

  Process {
    id: testApiProc
    property string parsedError: ""

    stdout: StdioCollector {
      id: testApiOut
      waitForEnd: true
      onStreamFinished: {
        try {
          var parsed = JSON.parse(testApiOut.text || "{}")
          if (parsed && typeof parsed === "object") {
            if (parsed.ok === true) {
              root.apiTestOk = true
              var ms = typeof parsed.latency_ms === "number" ? parsed.latency_ms : 0
              root.apiTestText = "OK · " + ms + " ms"
            } else {
              root.apiTestOk = false
              var err = typeof parsed.error === "string" && parsed.error !== ""
                ? parsed.error
                : "请求失败"
              root.apiTestText = "失败：" + err
            }
            testApiProc.parsedError = ""
            return
          }
        } catch (error) {
          // Handled via parsedError in onExited.
        }
        testApiProc.parsedError = "无法解析 API 测试结果"
      }
    }

    onExited: function(exitCode, exitStatus) {
      root.apiTestRunning = false
      if (testApiProc.parsedError !== "") {
        root.apiTestOk = false
        root.apiTestText = exitCode === 0 ? testApiProc.parsedError : ("测试失败（退出码 " + exitCode + "）")
        testApiProc.parsedError = ""
      }
    }
  }

  KeyboardPanel {
    id: panel
    anchorItem: root.anchorItem
    owner: root.barIdentity
    bar: root.bar
    open: root.opened
    focusTarget: keyCatcher
    contentWidth: panel.fittedContentWidth(Style.space(350))
    contentHeight: panel.fittedContentHeight(content.implicitHeight)

    PanelKeyCatcher {
      id: keyCatcher
      anchors.fill: parent
      blocked: root.commandBusy
      onMoveRequested: function(dx, dy) {
        if (dy !== 0) root.moveFocus(dy)
        else if (dx !== 0) root.moveFocus(dx)
      }
      onActivateRequested: root.activateFocused()
      onCloseRequested: root.close()
      onTabRequested: function(direction) { root.switchPanel(direction) }
      onTextKey: function(text) {
        if (text === "o" || text === "O") root.toggleOutputMode()
        else if (text === "t" || text === "T") root.toggleSentenceTranslation()
        else if (text === "1") root.setPromptPreset("daily")
        else if (text === "2") root.setPromptPreset("casual")
        else if (text === "3") root.setPromptPreset("academic")
        else if (text === "4") root.setPromptPreset("creative")
        else if (text === "m" || text === "M") root.toggleAdvanced()
        else if (text === "p" || text === "P") root.toggleSchema()
        else if (text === "f" || text === "F") root.toggleFuzzy()
        else if (text === "v" || text === "V") root.toggleCetGloss()
        else if (text === "e" || text === "E") root.setStartupLanguage("en")
        else if (text === "c" || text === "C") root.setStartupLanguage("cn")
        else if (text === "k" || text === "K") root.testApi()
        else if (text === "y" || text === "Y") root.syncTheme()
        else if (text === "a" || text === "A") root.launchConfig()
        else if (text === "d" || text === "D") root.launchDoctor()
        else if (text === "s" || text === "S") root.launchSetup()
      }

      Column {
        id: content
        width: keyCatcher.width
        spacing: Style.space(6)

        Text {
          width: content.width
          text: "阿龍学习输入法"
          color: root.foreground
          font.family: root.fontFamily
          font.pixelSize: Style.font.subtitle
          font.bold: true
        }

        Text {
          width: content.width
          text: root.statusSummary()
          color: root.isReady ? root.dimForeground : root.urgent
          font.family: root.fontFamily
          font.pixelSize: Style.font.bodySmall
          wrapMode: Text.WordWrap
        }

        Text {
          width: content.width
          topPadding: Style.space(4)
          text: "核心模式"
          color: root.dimForeground
          font.family: root.fontFamily
          font.pixelSize: Style.font.caption
          font.bold: true
        }

        Button {
          width: content.width
          text: root.outputMode === "en" ? "切换输出：当前 英文译文 (EN译)" : "切换输出：当前 中文原句 (中)"
          iconText: root.outputMode === "en" ? "译" : "中"
          leftAlign: true
          selected: root.outputMode === "en"
          hasCursor: root.focusIndex === 0
          enabled: !root.commandBusy && root.isReady
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.toggleOutputMode()
          onHovered: function(isHovered) { if (isHovered) root.focusIndex = 0 }
        }

        Button {
          width: content.width
          text: !root.sentenceTranslation
            ? "整句翻译：已关闭"
            : (root.apiConfigured ? "整句翻译：已开启" : "整句翻译：已开启（未配置 API）")
          iconText: root.sentenceTranslation ? "●" : "○"
          leftAlign: true
          selected: root.sentenceTranslation
          hasCursor: root.focusIndex === 1
          enabled: !root.commandBusy && root.isReady
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.toggleSentenceTranslation()
          onHovered: function(isHovered) { if (isHovered) root.focusIndex = 1 }
        }

        Text {
          width: content.width
          topPadding: Style.space(4)
          text: "翻译场景预设"
          color: root.dimForeground
          font.family: root.fontFamily
          font.pixelSize: Style.font.caption
          font.bold: true
        }

        Grid {
          id: promptGrid
          width: content.width
          columns: 2
          columnSpacing: Style.space(6)
          rowSpacing: Style.space(6)

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: "日常"
            iconText: root.promptPreset === "daily" ? "●" : "○"
            leftAlign: true
            selected: root.promptPreset === "daily"
            hasCursor: root.focusIndex === 2
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("daily")
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 2 }
          }

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: "口语"
            iconText: root.promptPreset === "casual" ? "●" : "○"
            leftAlign: true
            selected: root.promptPreset === "casual"
            hasCursor: root.focusIndex === 3
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("casual")
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 3 }
          }

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: "学术"
            iconText: root.promptPreset === "academic" ? "●" : "○"
            leftAlign: true
            selected: root.promptPreset === "academic"
            hasCursor: root.focusIndex === 4
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("academic")
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 4 }
          }

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: "写作"
            iconText: root.promptPreset === "creative" ? "●" : "○"
            leftAlign: true
            selected: root.promptPreset === "creative"
            hasCursor: root.focusIndex === 5
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("creative")
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 5 }
          }
        }

        Button {
          width: content.width
          text: root.advancedExpanded ? "高级与配置 ▾" : "高级与配置 ▸"
          iconText: "⚙"
          leftAlign: true
          bordered: true
          selected: root.advancedExpanded
          hasCursor: root.focusIndex === 6
          enabled: !root.commandBusy
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.toggleAdvanced()
          onHovered: function(isHovered) { if (isHovered) root.focusIndex = 6 }
        }

        Column {
          id: advancedSection
          visible: root.advancedExpanded
          width: content.width
          spacing: Style.space(6)

          Button {
            width: advancedSection.width
            text: root.inputSchema === "shuangpin"
              ? ("切换拼音方案：双拼（" + root.shuangpinLabel(root.shuangpinSchema) + "）")
              : "切换拼音方案：全拼"
            iconText: root.inputSchema === "shuangpin" ? "双" : "全"
            leftAlign: true
            selected: root.inputSchema === "shuangpin"
            hasCursor: root.focusIndex === 7
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.toggleSchema()
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 7 }
          }

          Button {
            width: advancedSection.width
            text: root.fuzzyPinyin ? "模糊音：已开启" : "模糊音：已关闭"
            iconText: root.fuzzyPinyin ? "●" : "○"
            leftAlign: true
            selected: root.fuzzyPinyin
            hasCursor: root.focusIndex === 8
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.toggleFuzzy()
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 8 }
          }

          Button {
            width: advancedSection.width
            text: root.cetGloss ? "CET-4/6 词卡：已开启" : "CET-4/6 词卡：已关闭"
            iconText: root.cetGloss ? "●" : "○"
            leftAlign: true
            selected: root.cetGloss
            hasCursor: root.focusIndex === 9
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.toggleCetGloss()
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 9 }
          }

          Text {
            width: advancedSection.width
            topPadding: Style.space(2)
            text: "新应用默认语言"
            color: root.dimForeground
            font.family: root.fontFamily
            font.pixelSize: Style.font.caption
            font.bold: true
          }

          Row {
            id: startupRow
            width: advancedSection.width
            spacing: Style.space(6)

            Button {
              width: (startupRow.width - startupRow.spacing) / 2
              text: "默认英文"
              iconText: root.startupLanguage === "en" ? "●" : "○"
              leftAlign: true
              selected: root.startupLanguage === "en"
              hasCursor: root.focusIndex === 10
              enabled: !root.commandBusy
              foreground: root.foreground
              fontFamily: root.fontFamily
              onClicked: root.setStartupLanguage("en")
              onHovered: function(isHovered) { if (isHovered) root.focusIndex = 10 }
            }

            Button {
              width: (startupRow.width - startupRow.spacing) / 2
              text: "默认中文"
              iconText: root.startupLanguage === "cn" ? "●" : "○"
              leftAlign: true
              selected: root.startupLanguage === "cn"
              hasCursor: root.focusIndex === 11
              enabled: !root.commandBusy && root.isReady
              foreground: root.foreground
              fontFamily: root.fontFamily
              onClicked: root.setStartupLanguage("cn")
              onHovered: function(isHovered) { if (isHovered) root.focusIndex = 11 }
            }
          }

          Button {
            width: advancedSection.width
            text: root.apiTestRunning ? "正在测试翻译 API…" : "测试翻译 API"
            iconText: "⚡"
            leftAlign: true
            bordered: true
            hasCursor: root.focusIndex === 12
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.testApi()
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 12 }
          }

          Text {
            visible: root.apiTestText !== ""
            width: advancedSection.width
            text: root.apiTestText
            color: root.apiTestOk ? root.accentColor : root.urgent
            font.family: root.fontFamily
            font.pixelSize: Style.font.caption
            wrapMode: Text.WordWrap
          }

          Button {
            width: advancedSection.width
            text: "同步 Omarchy 主题配色"
            iconText: "◐"
            leftAlign: true
            bordered: true
            hasCursor: root.focusIndex === 13
            enabled: !root.commandBusy
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.syncTheme()
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 13 }
          }

          Button {
            width: advancedSection.width
            text: "配置 API 与模型"
            iconText: "✎"
            leftAlign: true
            bordered: true
            hasCursor: root.focusIndex === 14
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.launchConfig()
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 14 }
          }

          Button {
            width: advancedSection.width
            text: "运行系统诊断 (Doctor)"
            iconText: "?"
            leftAlign: true
            bordered: true
            hasCursor: root.focusIndex === 15
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.launchDoctor()
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 15 }
          }

          Button {
            width: advancedSection.width
            text: root.isReady ? "修复环境与插件" : "安装阿龍学习输入法"
            iconText: root.isReady ? "↻" : "+"
            leftAlign: true
            bordered: true
            hasCursor: root.focusIndex === 16
            enabled: !root.commandBusy
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.launchSetup()
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 16 }
          }
        }

        Text {
          width: content.width
          text: "Shift 切换 EN/中文输出 · Enter 确认英文 · Ctrl+Enter 提交中文"
          color: root.dimForeground
          font.family: root.fontFamily
          font.pixelSize: Style.font.caption
          wrapMode: Text.WordWrap
        }

        Text {
          visible: root.errorText !== ""
          width: content.width
          text: root.errorText
          color: root.urgent
          font.family: root.fontFamily
          font.pixelSize: Style.font.caption
          wrapMode: Text.WordWrap
        }
      }
    }
  }
}
