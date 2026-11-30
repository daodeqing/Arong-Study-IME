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
    startupLanguage: "en",
    label: "--",
    tooltip: "",
    message: "Checking Arong Study IME setup..."
  })
  property int focusIndex: 0
  property string errorText: ""

  readonly property int controlCount: 12
  readonly property var barIdentity: root.hostWidget || root
  readonly property string setupPath: root.localPath(Qt.resolvedUrl("scripts/setup"))
  readonly property color foreground: root.bar ? root.bar.foreground : Color.foreground
  readonly property color dimForeground: Qt.darker(root.foreground, 1.5)
  readonly property color urgent: root.bar ? root.bar.urgent : Color.urgent
  readonly property string fontFamily: root.bar ? root.bar.fontFamily : Style.font.family
  readonly property bool isReady: root.status.ready === true
  readonly property string outputMode: root.status.output_mode === "cn" ? "cn" : "en"
  readonly property bool sentenceTranslation: root.status.sentence_translation === true
  readonly property bool cetGloss: root.status.cet_gloss !== false
  readonly property string promptPreset: typeof root.status.prompt_preset === "string"
    ? root.status.prompt_preset
    : "daily"
  readonly property string startupLanguage: root.status.startupLanguage === "cn" ? "cn" : "en"
  readonly property bool commandBusy: actionProc.running || statusProc.running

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

  function statusSummary() {
    if (!root.isReady) {
      return String(root.status.message || "Setup required")
    }
    var activeStr = root.status.active === true ? "Active (Arong Study)" : "English passthrough"
    var outStr = root.outputMode === "en" ? "EN译" : "CN"
    var transStr = root.status.translation_state === "pending"
      ? " | Translating..."
      : (root.status.translation_state === "failed" ? " | API error" : "")
    return activeStr + " | Output: " + outStr + transStr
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

  function setStartupLanguage(language) {
    if (language !== "en" && language !== "cn") return
    if (language === "cn" && !root.isReady) return
    root.runControl(["--set-startup", language])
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
    var step = delta > 0 ? 1 : -1
    root.focusIndex = (root.focusIndex + step + root.controlCount) % root.controlCount
  }

  function activateFocused() {
    switch (root.focusIndex) {
      case 0: root.toggleOutputMode(); break
      case 1: root.toggleSentenceTranslation(); break
      case 2: root.toggleCetGloss(); break
      case 3: root.setPromptPreset("daily"); break
      case 4: root.setPromptPreset("casual"); break
      case 5: root.setPromptPreset("academic"); break
      case 6: root.setPromptPreset("creative"); break
      case 7: root.setStartupLanguage("en"); break
      case 8: root.setStartupLanguage("cn"); break
      case 9: root.launchConfig(); break
      case 10: root.launchDoctor(); break
      case 11: root.launchSetup(); break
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
          root.errorText = "Could not query arong-studyctl status."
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
        root.errorText = "Command failed (exit " + exitCode + ")."
      }
      root.refreshStatus()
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
        else if (text === "v" || text === "V") root.toggleCetGloss()
        else if (text === "1") root.setPromptPreset("daily")
        else if (text === "2") root.setPromptPreset("casual")
        else if (text === "3") root.setPromptPreset("academic")
        else if (text === "4") root.setPromptPreset("creative")
        else if (text === "e" || text === "E") root.setStartupLanguage("en")
        else if (text === "c" || text === "C") root.setStartupLanguage("cn")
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
          text: "Arong Study IME"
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
          text: "Study Controls"
          color: root.dimForeground
          font.family: root.fontFamily
          font.pixelSize: Style.font.caption
          font.bold: true
        }

        Button {
          width: content.width
          text: root.outputMode === "en" ? "Output Mode: English (EN译)" : "Output Mode: Chinese (CN)"
          iconText: root.outputMode === "en" ? "EN" : "CN"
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
          text: root.sentenceTranslation ? "Sentence Translation: ON" : "Sentence Translation: OFF"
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

        Button {
          width: content.width
          text: root.cetGloss ? "CET-4/6 Vocab Gloss: ON" : "CET-4/6 Vocab Gloss: OFF"
          iconText: root.cetGloss ? "●" : "○"
          leftAlign: true
          selected: root.cetGloss
          hasCursor: root.focusIndex === 2
          enabled: !root.commandBusy && root.isReady
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.toggleCetGloss()
          onHovered: function(isHovered) { if (isHovered) root.focusIndex = 2 }
        }

        Text {
          width: content.width
          topPadding: Style.space(4)
          text: "Scene Prompt Preset"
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
            text: "Daily"
            iconText: root.promptPreset === "daily" ? "●" : "○"
            leftAlign: true
            selected: root.promptPreset === "daily"
            hasCursor: root.focusIndex === 3
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("daily")
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 3 }
          }

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: "Casual"
            iconText: root.promptPreset === "casual" ? "●" : "○"
            leftAlign: true
            selected: root.promptPreset === "casual"
            hasCursor: root.focusIndex === 4
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("casual")
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 4 }
          }

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: "Academic"
            iconText: root.promptPreset === "academic" ? "●" : "○"
            leftAlign: true
            selected: root.promptPreset === "academic"
            hasCursor: root.focusIndex === 5
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("academic")
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 5 }
          }

          Button {
            width: (promptGrid.width - promptGrid.columnSpacing) / 2
            text: "Creative"
            iconText: root.promptPreset === "creative" ? "●" : "○"
            leftAlign: true
            selected: root.promptPreset === "creative"
            hasCursor: root.focusIndex === 6
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setPromptPreset("creative")
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 6 }
          }
        }

        Text {
          width: content.width
          topPadding: Style.space(4)
          text: "Start new apps in"
          color: root.dimForeground
          font.family: root.fontFamily
          font.pixelSize: Style.font.caption
          font.bold: true
        }

        Row {
          id: startupRow
          width: content.width
          spacing: Style.space(6)

          Button {
            width: (startupRow.width - startupRow.spacing) / 2
            text: "English"
            iconText: root.startupLanguage === "en" ? "●" : "○"
            leftAlign: true
            selected: root.startupLanguage === "en"
            hasCursor: root.focusIndex === 7
            enabled: !root.commandBusy
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setStartupLanguage("en")
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 7 }
          }

          Button {
            width: (startupRow.width - startupRow.spacing) / 2
            text: "Chinese"
            iconText: root.startupLanguage === "cn" ? "●" : "○"
            leftAlign: true
            selected: root.startupLanguage === "cn"
            hasCursor: root.focusIndex === 8
            enabled: !root.commandBusy && root.isReady
            foreground: root.foreground
            fontFamily: root.fontFamily
            onClicked: root.setStartupLanguage("cn")
            onHovered: function(isHovered) { if (isHovered) root.focusIndex = 8 }
          }
        }

        Text {
          width: content.width
          topPadding: Style.space(4)
          text: "Configuration & Maintenance"
          color: root.dimForeground
          font.family: root.fontFamily
          font.pixelSize: Style.font.caption
          font.bold: true
        }

        Button {
          width: content.width
          text: "Configure API & Model"
          iconText: "⚙"
          leftAlign: true
          bordered: true
          hasCursor: root.focusIndex === 9
          enabled: !root.commandBusy && root.isReady
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.launchConfig()
          onHovered: function(isHovered) { if (isHovered) root.focusIndex = 9 }
        }

        Button {
          width: content.width
          text: "Run Diagnostics (Doctor)"
          iconText: "?"
          leftAlign: true
          bordered: true
          hasCursor: root.focusIndex === 10
          enabled: !root.commandBusy && root.isReady
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.launchDoctor()
          onHovered: function(isHovered) { if (isHovered) root.focusIndex = 10 }
        }

        Button {
          width: content.width
          text: root.isReady ? "Repair Setup" : "Install Arong Study IME"
          iconText: root.isReady ? "↻" : "+"
          leftAlign: true
          bordered: true
          hasCursor: root.focusIndex === 11
          enabled: !root.commandBusy
          foreground: root.foreground
          fontFamily: root.fontFamily
          onClicked: root.launchSetup()
          onHovered: function(isHovered) { if (isHovered) root.focusIndex = 11 }
        }

        Text {
          width: content.width
          text: "Shift switches EN/CN output; Enter commits translation; Ctrl+Enter commits Chinese."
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
