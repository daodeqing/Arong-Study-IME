import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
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
  property string focusId: "outputMode"
  property bool moreExpanded: false
  property string errorText: ""

  readonly property var barIdentity: root.hostWidget || root
  readonly property string setupPath: root.localPath(Qt.resolvedUrl("scripts/setup"))
  readonly property color foreground: Commons.Color.popups.text
  readonly property color dimForeground: Commons.Color.muted
  readonly property color urgent: Commons.Color.urgent
  readonly property color accentColor: Commons.Color.accent
  readonly property string fontFamily: Style.font.family
  readonly property bool isReady: root.status.ready === true
  readonly property bool isActive: root.status.active === true
  readonly property bool ctlMissing: root.status.ctlMissing === true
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
  readonly property string apiTargetHost: typeof root.status.api_target_host === "string"
    ? root.status.api_target_host.slice(0, 128)
    : ""
  readonly property bool apiIsLocal: root.status.api_is_local !== false
  readonly property string promptPreset: typeof root.status.prompt_preset === "string"
    ? root.status.prompt_preset.slice(0, 32)
    : "daily"
  readonly property bool promptIsCustom: root.status.prompt_is_custom === true ||
    (root.promptPreset !== "daily" && root.promptPreset !== "casual" &&
     root.promptPreset !== "academic" && root.promptPreset !== "creative")
  readonly property bool commandBusy: actionProc.running || statusProc.running
  readonly property var visibleControls: root.buildVisibleControls()

  Commons.Translations {
    id: strings
    directory: Qt.resolvedUrl("i18n")
  }

  function localPath(url) {
    let value = String(url || "")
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
    root.ensureValidFocus()
  }

  function buildVisibleControls() {
    const list = []
    if (root.isReady) {
      list.push("imToggle")
      list.push("outputMode")
      list.push("sentence")
      list.push("preset_daily")
      list.push("preset_casual")
      list.push("preset_academic")
      list.push("preset_creative")
      list.push("cet")
    } else {
      list.push("setup")
    }
    list.push("openSettings")
    list.push("moreToggle")
    if (root.moreExpanded) {
      if (root.isReady) {
        list.push("schema")
        list.push("fuzzy")
      }
      if (!root.ctlMissing) {
        list.push("doctor")
      }
    }
    return list
  }

  function ensureValidFocus() {
    const list = root.visibleControls
    if (list.length === 0) return
    if (list.indexOf(root.focusId) < 0) {
      root.focusId = list[0]
    }
  }

  function shuangpinLabel(name) {
    const key = "panel.shuangpin." + String(name || "xiaohe")
    const translated = strings.t(key, "")
    return translated !== "" ? translated : strings.t("panel.shuangpin.xiaohe")
  }

  function privacySummary() {
    if (!root.isReady) return ""
    if (!root.sentenceTranslation) return strings.t("panel.privacy.off")
    if (root.apiTargetHost === "") return strings.t("panel.privacy.unconfigured")
    return root.apiIsLocal
      ? strings.t("panel.privacy.local").arg(root.apiTargetHost)
      : strings.t("panel.privacy.remote").arg(root.apiTargetHost)
  }

  function statusSummary() {
    if (!root.isReady) {
      const msg = typeof root.status.message === "string" && root.status.message !== ""
        ? root.status.message
        : strings.t("panel.status.notConfigured")
      return msg
    }
    if (!root.isActive || root.outputMode === "en") {
      return root.isActive ? strings.t("panel.status.outEnPassthrough") : strings.t("panel.status.inactive")
    }
    const activeStr = strings.t("panel.status.active")
    let outStr = strings.t("panel.status.outPinyin")
    if (root.sentenceTranslation) {
      outStr = root.apiConfigured ? strings.t("panel.status.outEn") : strings.t("panel.status.outUnconfigured")
    }
    let transStr = ""
    if (root.status.translation_state === "pending") transStr = " · " + strings.t("panel.status.pending")
    else if (root.status.translation_state === "offline") transStr = " · " + strings.t("panel.status.offline")
    else if (root.status.translation_state === "timeout") transStr = " · " + strings.t("panel.status.timeout")
    else if (root.status.translation_state === "failed") transStr = " · " + strings.t("panel.status.failed")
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

  function runInFloatingTerminal(cmdLine) {
    const full = "omarchy-launch-floating-terminal-with-presentation " + Commons.Util.shellQuote(cmdLine)
    if (root.bar && typeof root.bar.run === "function") {
      root.bar.run(full)
    } else {
      Quickshell.execDetached(["bash", "-lc", full])
    }
  }

  function toggleInput() {
    if (!root.isReady) return
    root.runControl(["--toggle"])
  }

  function toggleOutputMode() {
    if (!root.isReady) return
    root.runControl(["--toggle-output"])
  }

  function toggleSentenceTranslation() {
    if (!root.isReady) return
    root.runControl(["--toggle-sentence"])
  }

  function setPromptPreset(preset) {
    if (!root.isReady) return
    if (preset !== "daily" && preset !== "casual" && preset !== "academic" && preset !== "creative") {
      return
    }
    root.runControl(["--set-prompt", preset])
  }

  function toggleCetGloss() {
    if (!root.isReady) return
    root.runControl(["--set-cet", root.cetGloss ? "off" : "on"])
  }

  function toggleSchema() {
    if (!root.isReady) return
    root.runControl(["--set-schema", root.inputSchema === "shuangpin" ? "quanpin" : "shuangpin"])
  }

  function toggleFuzzy() {
    if (!root.isReady) return
    root.runControl(["--set-fuzzy", root.fuzzyPinyin ? "off" : "on"])
  }

  function toggleMore() {
    root.moreExpanded = !root.moreExpanded
    root.ensureValidFocus()
  }

  function launchConfig() {
    if (root.commandBusy || root.controlPath === "") return
    root.close()
    Quickshell.execDetached([root.controlPath, "--app"])
  }

  function launchDoctor() {
    if (root.commandBusy || root.ctlMissing || root.controlPath === "") return
    root.close()
    root.runInFloatingTerminal(Commons.Util.shellQuote(root.controlPath) + " --doctor")
  }

  function launchSetup() {
    if (root.commandBusy) return
    root.close()
    if (!root.ctlMissing && root.controlPath !== "") {
      root.runInFloatingTerminal(Commons.Util.shellQuote(root.controlPath) + " --enable")
    } else if (root.setupPath !== "") {
      root.runInFloatingTerminal(Commons.Util.shellQuote(root.setupPath) + " --from-ui")
    }
  }

  function open() {
    root.controller.show()
    root.errorText = ""
    root.moreExpanded = false
    root.focusId = root.isReady ? "outputMode" : "setup"
    root.ensureValidFocus()
    // Reuse live zero-polling watcher status when healthy instead of spawning a redundant CLI process.
    if (!(root.hostWidget && root.hostWidget.watchHealthy === true)) {
      root.refreshStatus()
    }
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

  function moveFocus(dx, dy) {
    const list = root.visibleControls
    if (list.length === 0) return
    const curIdx = Math.max(0, list.indexOf(root.focusId))

    if (dx !== 0) {
      const effectiveDx = Commons.I18n.rightToLeft ? -dx : dx
      const pairs = {
        "preset_daily": "preset_casual",
        "preset_casual": "preset_daily",
        "preset_academic": "preset_creative",
        "preset_creative": "preset_academic"
      }
      if (root.focusId in pairs) {
        if ((effectiveDx > 0 && (root.focusId === "preset_daily" || root.focusId === "preset_academic")) ||
            (effectiveDx < 0 && (root.focusId === "preset_casual" || root.focusId === "preset_creative"))) {
          root.focusId = pairs[root.focusId]
          return
        }
      }
      const stepX = effectiveDx > 0 ? 1 : -1
      root.focusId = list[(curIdx + stepX + list.length) % list.length]
      return
    }

    if (dy !== 0) {
      const stepY = dy > 0 ? 1 : -1
      root.focusId = list[(curIdx + stepY + list.length) % list.length]
    }
  }

  function activateFocused() {
    switch (root.focusId) {
      case "imToggle": root.toggleInput(); break
      case "setup": root.launchSetup(); break
      case "outputMode": root.toggleOutputMode(); break
      case "sentence": root.toggleSentenceTranslation(); break
      case "preset_daily": root.setPromptPreset("daily"); break
      case "preset_casual": root.setPromptPreset("casual"); break
      case "preset_academic": root.setPromptPreset("academic"); break
      case "preset_creative": root.setPromptPreset("creative"); break
      case "cet": root.toggleCetGloss(); break
      case "openSettings": root.launchConfig(); break
      case "moreToggle": root.toggleMore(); break
      case "schema": root.toggleSchema(); break
      case "fuzzy": root.toggleFuzzy(); break
      case "doctor": root.launchDoctor(); break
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
          const text = String(statusOut.text || "")
          if (text.length > 16384) {
            root.errorText = strings.t("panel.error.statusRead")
            return
          }
          const parsed = JSON.parse(text || "{}")
          if (parsed && typeof parsed === "object") {
            parsed.ctlMissing = false
            root.applyStatus(parsed)
            if (root.hostWidget && typeof root.hostWidget.syncPeers === "function") {
              root.hostWidget.syncPeers(parsed)
            }
          }
        } catch (error) {
          root.errorText = strings.t("panel.error.statusRead")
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
        const value = String(actionErr.text || "").replace(/[\u0000-\u001F\u007F]/g, " ").trim()
        if (value !== "") root.errorText = value.length > 240 ? value.slice(0, 240) + "…" : value
      }
    }

    onExited: function(exitCode, exitStatus) {
      const watchLive = root.hostWidget && root.hostWidget.watchHealthy === true
      if (exitCode === 0) {
        root.errorText = ""
        // When event-driven watch is healthy, D-Bus StateChanged pushes the update automatically.
        if (!watchLive) {
          root.refreshStatus()
        }
      } else {
        if (root.errorText === "") {
          root.errorText = strings.t("panel.error.commandFailed").arg(Commons.I18n.formatNumber(exitCode))
        }
        root.refreshStatus()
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
    contentWidth: panel.fittedContentWidth(Style.space(340))
    contentHeight: panel.fittedContentHeight(content.implicitHeight)

    PanelKeyCatcher {
      id: keyCatcher
      anchors.fill: parent
      blocked: root.commandBusy
      onMoveRequested: function(dx, dy) { root.moveFocus(dx, dy) }
      onActivateRequested: root.activateFocused()
      onCloseRequested: root.close()
      onTabRequested: function(direction) { root.switchPanel(direction) }
      onTextKey: function(text) {
        const key = String(text || "").toLowerCase()
        if (key === "i" && root.isReady) root.toggleInput()
        else if (key === "o" && root.isReady) root.toggleOutputMode()
        else if (key === "t" && root.isReady) root.toggleSentenceTranslation()
        else if (key === "1" && root.isReady) root.setPromptPreset("daily")
        else if (key === "2" && root.isReady) root.setPromptPreset("casual")
        else if (key === "3" && root.isReady) root.setPromptPreset("academic")
        else if (key === "4" && root.isReady) root.setPromptPreset("creative")
        else if (key === "v" && root.isReady) root.toggleCetGloss()
        else if (key === "a") root.launchConfig()
        else if (key === "m") root.toggleMore()
        else if (key === "p" && root.moreExpanded && root.isReady) root.toggleSchema()
        else if (key === "f" && root.moreExpanded && root.isReady) root.toggleFuzzy()
        else if (key === "d" && root.moreExpanded && !root.ctlMissing) root.launchDoctor()
        else if (key === "s" && !root.isReady) root.launchSetup()
      }

      Column {
        id: content
        width: keyCatcher.width
        spacing: Style.space(6)

        // Header: title + active toggle switch
        Row {
          width: content.width
          spacing: Style.space(8)

          PlainText {
            width: parent.width - (imSwitch.visible ? imSwitch.implicitWidth + parent.spacing : 0)
            anchors.verticalCenter: parent.verticalCenter
            text: strings.t("panel.title")
            color: root.foreground
            font.pixelSize: Style.font.subtitle
            font.bold: true
            elide: Text.ElideRight
          }

          ToggleSwitch {
            id: imSwitch
            visible: root.isReady
            anchors.verticalCenter: parent.verticalCenter
            checked: root.isActive
            busy: root.commandBusy
            hasCursor: root.focusId === "imToggle"
            foreground: root.foreground
            accent: root.accentColor
            onToggled: root.toggleInput()
            onHovered: function(isHovered) { if (isHovered) root.focusId = "imToggle" }
          }
        }

        PlainText {
          width: content.width
          text: root.statusSummary()
          color: root.isReady ? root.dimForeground : root.urgent
          font.pixelSize: Style.font.bodySmall
          wrapMode: Text.WordWrap
        }

        PlainText {
          visible: root.isReady && root.privacySummary() !== ""
          width: content.width
          text: root.privacySummary()
          color: root.dimForeground
          font.pixelSize: Style.font.caption
          wrapMode: Text.WordWrap
        }

        // Not-ready safe onboarding button (only shown when !isReady)
        Button {
          visible: !root.isReady
          width: content.width
          text: root.ctlMissing ? strings.t("panel.setup.install") : strings.t("panel.setup.enable")
          iconText: "\u{F0493}"
          leftAlign: true
          bordered: true
          hasCursor: root.focusId === "setup"
          enabled: !root.commandBusy
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.launchSetup()
          onHovered: function(isHovered) { if (isHovered) root.focusId = "setup" }
        }

        PanelSeparator {
          visible: root.isReady
          foreground: root.foreground
        }

        PanelSectionHeader {
          visible: root.isReady
          width: content.width
          text: strings.t("panel.section.controls")
          foreground: root.foreground
        }

        Button {
          visible: root.isReady
          width: content.width
          text: (!root.isActive || root.outputMode === "en")
            ? strings.t("panel.output.toCn")
            : strings.t("panel.output.toEn")
          iconText: "\u{F05CA}"
          leftAlign: true
          selected: root.isActive && root.outputMode !== "en"
          hasCursor: root.focusId === "outputMode"
          enabled: !root.commandBusy && root.isReady
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.toggleOutputMode()
          onHovered: function(isHovered) { if (isHovered) root.focusId = "outputMode" }
        }

        Button {
          visible: root.isReady
          width: content.width
          text: !root.sentenceTranslation
            ? strings.t("panel.sentence.off")
            : (root.apiConfigured ? strings.t("panel.sentence.on") : strings.t("panel.sentence.onUnconfigured"))
          iconText: root.sentenceTranslation ? "\u{F012C}" : "\u{F0130}"
          leftAlign: true
          selected: root.sentenceTranslation
          hasCursor: root.focusId === "sentence"
          enabled: !root.commandBusy && root.isReady
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.toggleSentenceTranslation()
          onHovered: function(isHovered) { if (isHovered) root.focusId = "sentence" }
        }

        PanelSectionHeader {
          visible: root.isReady
          width: content.width
          text: strings.t("panel.section.presets")
          foreground: root.foreground
        }

        Grid {
          id: promptGrid
          visible: root.isReady
          width: content.width
          columns: 2
          columnSpacing: Style.space(6)
          rowSpacing: Style.space(6)

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: strings.t("panel.preset.daily")
            iconText: root.promptPreset === "daily" ? "\u{F012C}" : "\u{F0130}"
            leftAlign: true
            selected: root.promptPreset === "daily"
            hasCursor: root.focusId === "preset_daily"
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("daily")
            onHovered: function(isHovered) { if (isHovered) root.focusId = "preset_daily" }
          }

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: strings.t("panel.preset.casual")
            iconText: root.promptPreset === "casual" ? "\u{F012C}" : "\u{F0130}"
            leftAlign: true
            selected: root.promptPreset === "casual"
            hasCursor: root.focusId === "preset_casual"
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("casual")
            onHovered: function(isHovered) { if (isHovered) root.focusId = "preset_casual" }
          }

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: strings.t("panel.preset.academic")
            iconText: root.promptPreset === "academic" ? "\u{F012C}" : "\u{F0130}"
            leftAlign: true
            selected: root.promptPreset === "academic"
            hasCursor: root.focusId === "preset_academic"
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("academic")
            onHovered: function(isHovered) { if (isHovered) root.focusId = "preset_academic" }
          }

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: strings.t("panel.preset.creative")
            iconText: root.promptPreset === "creative" ? "\u{F012C}" : "\u{F0130}"
            leftAlign: true
            selected: root.promptPreset === "creative"
            hasCursor: root.focusId === "preset_creative"
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("creative")
            onHovered: function(isHovered) { if (isHovered) root.focusId = "preset_creative" }
          }
        }

        PlainText {
          visible: root.isReady && root.promptIsCustom
          width: content.width
          text: strings.t("panel.preset.customBadge").arg(root.promptPreset)
          color: root.accentColor
          font.pixelSize: Style.font.caption
          wrapMode: Text.WordWrap
        }

        Button {
          visible: root.isReady
          width: content.width
          text: root.cetGloss ? strings.t("panel.cet.on") : strings.t("panel.cet.off")
          iconText: root.cetGloss ? "\u{F012C}" : "\u{F0130}"
          leftAlign: true
          selected: root.cetGloss
          hasCursor: root.focusId === "cet"
          enabled: !root.commandBusy && root.isReady
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.toggleCetGloss()
          onHovered: function(isHovered) { if (isHovered) root.focusId = "cet" }
        }

        PanelSeparator {
          foreground: root.foreground
        }

        Button {
          width: content.width
          text: strings.t("panel.openSettings")
          iconText: "\u{F0493}"
          leftAlign: true
          bordered: true
          hasCursor: root.focusId === "openSettings"
          enabled: !root.commandBusy && !root.ctlMissing
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.launchConfig()
          onHovered: function(isHovered) { if (isHovered) root.focusId = "openSettings" }
        }

        Button {
          width: content.width
          text: strings.t("panel.more")
          iconText: Commons.I18n.rightToLeft ? "\u{F0141}" : "\u{F0142}"
          iconRotation: root.moreExpanded ? (Commons.I18n.rightToLeft ? -90 : 90) : 0
          leftAlign: true
          bordered: true
          selected: root.moreExpanded
          hasCursor: root.focusId === "moreToggle"
          enabled: !root.commandBusy
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.toggleMore()
          onHovered: function(isHovered) { if (isHovered) root.focusId = "moreToggle" }

          Behavior on iconRotation {
            NumberAnimation {
              duration: Style.duration(180)
              easing.type: Easing.Bezier
              easing.bezierCurve: Style.easeOut
            }
          }
        }

        Column {
          id: moreSection
          visible: opacity > 0.01
          opacity: root.moreExpanded ? 1 : 0
          width: content.width
          spacing: Style.space(6)

          Behavior on opacity {
            NumberAnimation {
              duration: Style.duration(180)
              easing.type: Easing.OutCubic
            }
          }

          Button {
            visible: root.isReady
            width: moreSection.width
            text: root.inputSchema === "shuangpin"
              ? strings.t("panel.schema.shuangpin").arg(root.shuangpinLabel(root.shuangpinSchema))
              : strings.t("panel.schema.quanpin")
            iconText: "\u{F030C}"
            leftAlign: true
            selected: root.inputSchema === "shuangpin"
            hasCursor: root.focusId === "schema"
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.toggleSchema()
            onHovered: function(isHovered) { if (isHovered) root.focusId = "schema" }
          }

          Button {
            visible: root.isReady
            width: moreSection.width
            text: root.fuzzyPinyin ? strings.t("panel.fuzzy.on") : strings.t("panel.fuzzy.off")
            iconText: root.fuzzyPinyin ? "\u{F012C}" : "\u{F0130}"
            leftAlign: true
            selected: root.fuzzyPinyin
            hasCursor: root.focusId === "fuzzy"
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.toggleFuzzy()
            onHovered: function(isHovered) { if (isHovered) root.focusId = "fuzzy" }
          }

          Button {
            visible: !root.ctlMissing
            width: moreSection.width
            text: strings.t("panel.doctor")
            iconText: "\u{F04CA}"
            leftAlign: true
            bordered: true
            hasCursor: root.focusId === "doctor"
            enabled: !root.commandBusy
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.launchDoctor()
            onHovered: function(isHovered) { if (isHovered) root.focusId = "doctor" }
          }
        }

        PlainText {
          width: content.width
          text: strings.t("panel.hint")
          color: root.dimForeground
          font.pixelSize: Style.font.caption
          wrapMode: Text.WordWrap
        }

        PlainText {
          visible: root.errorText !== ""
          width: content.width
          text: root.errorText
          color: root.urgent
          font.pixelSize: Style.font.caption
          wrapMode: Text.WordWrap
        }
      }
    }
  }
}
