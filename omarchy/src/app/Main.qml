import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    objectName: "mainWindow"
    width: 960
    height: 680
    minimumWidth: 680
    minimumHeight: 500
    visible: true
    title: qsTr("Arong Study IME")
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property int bodySize: Math.max(12, theme.textSize)
    readonly property int captionSize: Math.max(11, theme.textSize - 1)
    readonly property int sectionTitleSize: Math.round(theme.textSize * 1.4)
    readonly property color mutedColor: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.68)
    readonly property color surfaceColor: theme.colors.lighter_background || theme.background
    readonly property color errorColor: theme.colors.red || "#f7768e"
    readonly property color okColor: theme.colors.green || theme.accent

    property int section: 0
    property bool showApiKey: false
    property bool forceClosing: false

    function indexForValue(items, value) {
        for (let i = 0; i < items.length; ++i) {
            if (items[i].value === value)
                return i
        }
        return 0
    }

    function requestClose() {
        if (backend.dirty && !win.forceClosing) {
            discardDialog.open()
            return
        }
        win.forceClosing = true
        win.close()
    }

    onClosing: function(close) {
        if (backend.dirty && !win.forceClosing) {
            close.accepted = false
            discardDialog.open()
        }
    }

    Shortcut { sequence: "Ctrl+1"; onActivated: win.section = 0 }
    Shortcut { sequence: "Ctrl+2"; onActivated: win.section = 1 }
    Shortcut { sequence: "Ctrl+3"; onActivated: win.section = 2 }
    Shortcut { sequence: "Ctrl+4"; onActivated: win.section = 3 }
    Shortcut { sequence: "Ctrl+S"; onActivated: backend.saveAndApply() }
    Shortcut { sequence: "Ctrl+R"; onActivated: backend.reloadFromDisk() }
    Shortcut {
        sequence: "Ctrl+M"
        onActivated: {
            win.section = 0
            if (backend.fetchingModels)
                backend.cancelFetchModels()
            else
                backend.fetchModels()
        }
    }
    Shortcut {
        sequence: "Ctrl+T"
        onActivated: {
            win.section = 0
            if (backend.testingConnection)
                backend.cancelTestConnection()
            else
                backend.testConnection()
        }
    }
    Shortcut {
        sequence: "Ctrl+F"
        onActivated: {
            win.section = 0
            modelFilterField.forceActiveFocus()
        }
    }
    Shortcut {
        sequences: ["F1", "Ctrl+?"]
        onActivated: shortcutOverlay.opened ? shortcutOverlay.close() : shortcutOverlay.open()
    }
    Shortcut {
        sequences: ["Ctrl+Q", "Ctrl+W"]
        onActivated: win.requestClose()
    }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // Left navigation rail
                Rectangle {
                    Layout.preferredWidth: 232
                    Layout.fillHeight: true
                    color: win.surfaceColor

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 16
                        spacing: 8

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            PlainLabel {
                                Layout.fillWidth: true
                                text: qsTr("Arong Study IME")
                                font.pixelSize: Math.round(theme.textSize * 1.25)
                                font.bold: true
                                color: theme.foreground
                                elide: Text.ElideRight
                            }

                            Rectangle {
                                implicitWidth: verLabel.implicitWidth + 12
                                implicitHeight: verLabel.implicitHeight + 6
                                radius: Math.min(4, theme.radius)
                                color: "transparent"
                                border.color: theme.colors.selection
                                border.width: 1

                                PlainLabel {
                                    id: verLabel
                                    anchors.centerIn: parent
                                    text: "v" + backend.appVersion
                                    font.pixelSize: win.captionSize
                                    color: win.mutedColor
                                }
                            }
                        }

                        PlainLabel {
                            Layout.fillWidth: true
                            text: qsTr("Settings")
                            font.pixelSize: win.captionSize
                            color: win.mutedColor
                            bottomPadding: 8
                        }

                        Repeater {
                            model: [
                                { idx: 0, label: qsTr("API & Model"), hint: "Ctrl+1" },
                                { idx: 1, label: qsTr("Input & Translation"), hint: "Ctrl+2" },
                                { idx: 2, label: qsTr("Prompts"), hint: "Ctrl+3" },
                                { idx: 3, label: qsTr("Network & System"), hint: "Ctrl+4" }
                            ]

                            delegate: Rectangle {
                                id: navItem
                                required property var modelData
                                objectName: "navSection" + modelData.idx
                                Layout.fillWidth: true
                                Layout.preferredHeight: 40
                                radius: Math.min(4, theme.radius)
                                color: win.section === modelData.idx ? theme.colors.selection : "transparent"

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 10
                                    spacing: 8

                                    Rectangle {
                                        Layout.preferredWidth: 3
                                        Layout.preferredHeight: 18
                                        radius: 1
                                        color: win.section === modelData.idx ? theme.accent : "transparent"
                                    }

                                    PlainLabel {
                                        Layout.fillWidth: true
                                        text: modelData.label
                                        font.pixelSize: win.bodySize
                                        font.bold: win.section === modelData.idx
                                        color: theme.foreground
                                        elide: Text.ElideRight
                                    }

                                    PlainLabel {
                                        text: modelData.hint
                                        font.pixelSize: Math.max(10, win.captionSize - 1)
                                        color: win.mutedColor
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: win.section = navItem.modelData.idx
                                }
                            }
                        }

                        Item { Layout.fillHeight: true }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 1
                            color: theme.colors.selection
                        }

                        // Live Fcitx5 D-Bus status summary
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                Rectangle {
                                    Layout.preferredWidth: 8
                                    Layout.preferredHeight: 8
                                    radius: 4
                                    color: backend.dbusHealthy ? win.okColor : win.mutedColor
                                }

                                PlainLabel {
                                    objectName: "dbusStatusLabel"
                                    Layout.fillWidth: true
                                    text: backend.dbusStatusText
                                    font.pixelSize: win.captionSize
                                    color: theme.foreground
                                    wrapMode: Text.Wrap
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                Button {
                                    objectName: "refreshStatusButton"
                                    Layout.fillWidth: true
                                    text: qsTr("Refresh Status")
                                    font.pixelSize: win.captionSize
                                    Material.roundedScale: theme.radius
                                    onClicked: backend.refreshDbusStatus()
                                }

                                Button {
                                    objectName: "helpButton"
                                    text: "F1"
                                    font.pixelSize: win.captionSize
                                    Material.roundedScale: theme.radius
                                    onClicked: shortcutOverlay.open()
                                }
                            }
                        }
                    }
                }

                // Vertical divider
                Rectangle {
                    Layout.preferredWidth: 1
                    Layout.fillHeight: true
                    color: theme.colors.selection
                }

                // Right detail pane
                StackLayout {
                    id: stack
                    objectName: "sectionStack"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    currentIndex: win.section

                    // Page 0: API & Model
                    Item {
                        Flickable {
                            anchors.fill: parent
                            clip: true
                            contentWidth: width
                            contentHeight: apiCol.implicitHeight + 48
                            boundsBehavior: Flickable.StopAtBounds
                            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                            ColumnLayout {
                                id: apiCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 24
                                spacing: 14

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("API & Model")
                                    font.pixelSize: win.sectionTitleSize
                                    font.bold: true
                                    color: theme.foreground
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: privacyCol.implicitHeight + 20
                                    color: win.surfaceColor
                                    border.color: backend.sentenceTranslation ? theme.accent : theme.colors.selection
                                    border.width: 1
                                    radius: Math.min(4, theme.radius)

                                    ColumnLayout {
                                        id: privacyCol
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        spacing: 6

                                        CheckBox {
                                            objectName: "apiSentenceTranslationCheck"
                                            Layout.fillWidth: true
                                            text: qsTr("Enable sentence translation mode (opt-in)")
                                            checked: backend.sentenceTranslation
                                            onToggled: backend.sentenceTranslation = checked
                                        }

                                        PlainLabel {
                                            objectName: "privacyDisclosureLabel"
                                            Layout.fillWidth: true
                                            text: backend.privacyDisclosureText
                                            font.pixelSize: win.captionSize
                                            color: win.mutedColor
                                            wrapMode: Text.Wrap
                                        }
                                    }
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Provider Preset")
                                    font.pixelSize: win.captionSize
                                    color: win.mutedColor
                                }

                                ComboBox {
                                    id: providerCombo
                                    objectName: "providerCombo"
                                    Layout.fillWidth: true
                                    Material.roundedScale: theme.radius
                                    textRole: "label"
                                    valueRole: "value"
                                    model: [
                                        { value: "custom", label: qsTr("Custom / OpenAI-compatible (key optional)") },
                                        { value: "local", label: qsTr("Local Model Server (localhost / 127.0.0.1)") },
                                        { value: "openai", label: qsTr("OpenAI") },
                                        { value: "deepseek", label: qsTr("DeepSeek") },
                                        { value: "siliconflow", label: qsTr("SiliconFlow") },
                                        { value: "groq", label: qsTr("Groq") }
                                    ]
                                    currentIndex: win.indexForValue(model, backend.provider)
                                    onActivated: function(idx) { backend.selectProvider(model[idx].value) }
                                }

                                TextField {
                                    id: endpointField
                                    objectName: "endpointField"
                                    Layout.fillWidth: true
                                    Material.roundedScale: theme.radius
                                    text: backend.endpoint
                                    placeholderText: qsTr("Base URL")
                                    onTextEdited: backend.onEndpointEdited(text)
                                }

                                PlainLabel {
                                    objectName: "endpointPreviewLabel"
                                    Layout.fillWidth: true
                                    text: backend.endpointPreview
                                    font.pixelSize: win.captionSize
                                    color: win.mutedColor
                                    wrapMode: Text.Wrap
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    TextField {
                                        id: apiKeyField
                                        objectName: "apiKeyField"
                                        Layout.fillWidth: true
                                        Material.roundedScale: theme.radius
                                        echoMode: win.showApiKey ? TextInput.Normal : TextInput.Password
                                        text: backend.apiKey
                                        placeholderText: qsTr("API Key")
                                        onTextEdited: backend.apiKey = text
                                    }

                                    Button {
                                        objectName: "toggleKeyButton"
                                        text: win.showApiKey ? qsTr("Hide") : qsTr("Show")
                                        Material.roundedScale: theme.radius
                                        onClicked: win.showApiKey = !win.showApiKey
                                    }
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: backend.envApiKeyPresent
                                        ? qsTr("ARONG_API_KEY is set in the environment and takes precedence over the saved key.")
                                        : qsTr("Optional for local, LAN, or custom endpoints")
                                    font.pixelSize: win.captionSize
                                    color: backend.envApiKeyPresent ? theme.accent : win.mutedColor
                                    wrapMode: Text.Wrap
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    TextField {
                                        id: modelField
                                        objectName: "modelField"
                                        Layout.fillWidth: true
                                        Material.roundedScale: theme.radius
                                        text: backend.model
                                        placeholderText: qsTr("Model ID")
                                        onTextEdited: backend.model = text
                                    }

                                    Button {
                                        objectName: "fetchModelsButton"
                                        text: backend.fetchingModels ? qsTr("Cancel") : qsTr("Fetch Models")
                                        Material.roundedScale: theme.radius
                                        onClicked: backend.fetchingModels ? backend.cancelFetchModels() : backend.fetchModels()
                                    }
                                }

                                PlainLabel {
                                    objectName: "fetchStatusLabel"
                                    Layout.fillWidth: true
                                    text: backend.fetchStatusText
                                    font.pixelSize: win.captionSize
                                    color: backend.fetchOk ? win.okColor : win.mutedColor
                                    wrapMode: Text.Wrap
                                }

                                TextField {
                                    id: modelFilterField
                                    objectName: "modelFilterField"
                                    visible: backend.fetchedModels.length > 0
                                    Layout.fillWidth: true
                                    Material.roundedScale: theme.radius
                                    text: backend.modelFilter
                                    placeholderText: qsTr("Filter fetched models…")
                                    onTextEdited: if (!inputMethodComposing) backend.modelFilter = text
                                    onInputMethodComposingChanged: if (!inputMethodComposing && activeFocus) backend.modelFilter = text
                                }

                                Rectangle {
                                    visible: backend.fetchedModels.length > 0
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 156
                                    color: win.surfaceColor
                                    border.color: theme.colors.selection
                                    border.width: 1
                                    radius: Math.min(4, theme.radius)

                                    ListView {
                                        id: modelListView
                                        objectName: "modelListView"
                                        anchors.fill: parent
                                        anchors.margins: 4
                                        clip: true
                                        model: backend.filteredModels
                                        spacing: 2
                                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                        delegate: Rectangle {
                                            required property string modelData
                                            width: ListView.view.width
                                            height: 32
                                            radius: Math.min(4, theme.radius)
                                            color: backend.model === modelData ? theme.colors.selection : "transparent"

                                            PlainLabel {
                                                anchors.fill: parent
                                                anchors.leftMargin: 10
                                                anchors.rightMargin: 10
                                                verticalAlignment: Text.AlignVCenter
                                                text: modelData
                                                font.pixelSize: win.bodySize
                                                color: backend.model === modelData ? theme.accent : theme.foreground
                                                elide: Text.ElideRight
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: backend.selectModel(modelData)
                                            }
                                        }
                                    }

                                    PlainLabel {
                                        anchors.centerIn: parent
                                        visible: backend.filteredModels.length === 0
                                        text: qsTr("No matching models")
                                        font.pixelSize: win.captionSize
                                        color: win.mutedColor
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 1
                                    color: theme.colors.selection
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12

                                    Button {
                                        objectName: "testConnectionButton"
                                        text: backend.testingConnection ? qsTr("Cancel Test") : qsTr("Test Connection")
                                        Material.roundedScale: theme.radius
                                        onClicked: backend.testingConnection ? backend.cancelTestConnection() : backend.testConnection()
                                    }

                                    PlainLabel {
                                        Layout.fillWidth: true
                                        text: qsTr("Sends a live translation check using the current URL, key, and model above.")
                                        font.pixelSize: win.captionSize
                                        color: win.mutedColor
                                        wrapMode: Text.Wrap
                                    }
                                }

                                Rectangle {
                                    visible: backend.testResultText !== ""
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: testResultLabel.implicitHeight + 20
                                    color: win.surfaceColor
                                    border.color: backend.testOk ? win.okColor : (backend.testingConnection ? theme.colors.selection : win.errorColor)
                                    border.width: 1
                                    radius: Math.min(4, theme.radius)

                                    PlainLabel {
                                        id: testResultLabel
                                        objectName: "testResultLabel"
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        text: backend.testResultText
                                        font.pixelSize: win.bodySize
                                        color: backend.testOk ? win.okColor : (backend.testingConnection ? theme.foreground : win.errorColor)
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }
                        }
                    }

                    // Page 1: Input & Translation (lazy-loaded on first visit)
                    Loader {
                        id: inputPageLoader
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        active: win.section === 1 || status === Loader.Ready
                        sourceComponent: Component {
                            Flickable {
                                clip: true
                                contentWidth: width
                                contentHeight: inputCol.implicitHeight + 48
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                ColumnLayout {
                                    id: inputCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 24
                                    spacing: 14

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Input & Translation")
                                    font.pixelSize: win.sectionTitleSize
                                    font.bold: true
                                    color: theme.foreground
                                }

                                CheckBox {
                                    objectName: "sentenceTranslationCheck"
                                    Layout.fillWidth: true
                                    text: qsTr("Enable sentence translation mode")
                                    checked: backend.sentenceTranslation
                                    onToggled: backend.sentenceTranslation = checked
                                }

                                CheckBox {
                                    objectName: "defaultOutputEnglishCheck"
                                    Layout.fillWidth: true
                                    text: qsTr("Default to English translation output (EN)")
                                    checked: backend.defaultOutputEnglish
                                    onToggled: backend.defaultOutputEnglish = checked
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Applies immediately to idle windows on save; press Shift while typing to temporarily switch output for the current window.")
                                    font.pixelSize: win.captionSize
                                    color: win.mutedColor
                                    wrapMode: Text.Wrap
                                }

                                CheckBox {
                                    objectName: "cetVocabularyCheck"
                                    Layout.fillWidth: true
                                    text: qsTr("Show CET-4/6 vocabulary glosses")
                                    checked: backend.sentenceVocabulary
                                    onToggled: backend.sentenceVocabulary = checked
                                }

                                CheckBox {
                                    objectName: "fuzzyPinyinCheck"
                                    Layout.fillWidth: true
                                    text: qsTr("Enable fuzzy pinyin (z/zh, c/ch, s/sh, l/n, an/ang, en/eng, in/ing)")
                                    checked: backend.fuzzyPinyin
                                    onToggled: backend.fuzzyPinyin = checked
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 1
                                    color: theme.colors.selection
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Pinyin Scheme")
                                    font.pixelSize: win.captionSize
                                    color: win.mutedColor
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12

                                    ComboBox {
                                        objectName: "schemaCombo"
                                        Layout.fillWidth: true
                                        Material.roundedScale: theme.radius
                                        textRole: "label"
                                        valueRole: "value"
                                        model: [
                                            { value: "quanpin", label: qsTr("Full Pinyin (Quanpin)") },
                                            { value: "shuangpin", label: qsTr("Double Pinyin (Shuangpin)") }
                                        ]
                                        currentIndex: win.indexForValue(model, backend.schema)
                                        onActivated: function(idx) { backend.schema = model[idx].value }
                                    }

                                    ComboBox {
                                        objectName: "shuangpinCombo"
                                        Layout.fillWidth: true
                                        enabled: backend.schema === "shuangpin"
                                        Material.roundedScale: theme.radius
                                        textRole: "label"
                                        valueRole: "value"
                                        model: [
                                            { value: "xiaohe", label: qsTr("Xiaohe") },
                                            { value: "ziranma", label: qsTr("Ziranma") },
                                            { value: "microsoft", label: qsTr("Microsoft") },
                                            { value: "sogou", label: qsTr("Sogou") },
                                            { value: "ziguang", label: qsTr("Ziguang") },
                                            { value: "zhinengabc", label: qsTr("Smart ABC") },
                                            { value: "zhongwenzhixing", label: qsTr("Zhongwenzhixing") },
                                            { value: "guobiao", label: qsTr("Guobiao") },
                                            { value: "pinyinjiajia", label: qsTr("Pinyin Jiajia") }
                                        ]
                                        currentIndex: win.indexForValue(model, backend.shuangpinSchema)
                                        onActivated: function(idx) { backend.shuangpinSchema = model[idx].value }
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 16

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 6

                                        PlainLabel {
                                            Layout.fillWidth: true
                                            text: qsTr("Candidates per Page")
                                            font.pixelSize: win.captionSize
                                            color: win.mutedColor
                                        }

                                        SpinBox {
                                            objectName: "pageSizeSpin"
                                            Layout.fillWidth: true
                                            from: 3
                                            to: 9
                                            value: backend.pageSize
                                            editable: true
                                            onValueModified: backend.pageSize = value
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 6

                                        PlainLabel {
                                            Layout.fillWidth: true
                                            text: qsTr("Punctuation Style")
                                            font.pixelSize: win.captionSize
                                            color: win.mutedColor
                                        }

                                        ComboBox {
                                            objectName: "punctuationCombo"
                                            Layout.fillWidth: true
                                            Material.roundedScale: theme.radius
                                            textRole: "label"
                                            valueRole: "value"
                                            model: [
                                                { value: "follow", label: qsTr("Follow Output Mode") },
                                                { value: "chinese", label: qsTr("Always Chinese Punctuation") },
                                                { value: "english", label: qsTr("Always English Punctuation") }
                                            ]
                                            currentIndex: win.indexForValue(model, backend.punctuationLock)
                                            onActivated: function(idx) { backend.punctuationLock = model[idx].value }
                                        }
                                    }
                                }
                                }
                            }
                        }
                    }

                    // Page 2: Scene & Custom Prompts (lazy-loaded on first visit)
                    Loader {
                        id: promptPageLoader
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        active: win.section === 2 || status === Loader.Ready
                        sourceComponent: Component {
                            Flickable {
                                clip: true
                                contentWidth: width
                                contentHeight: promptCol.implicitHeight + 48
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                ColumnLayout {
                                    id: promptCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 24
                                    spacing: 14

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Scene & Custom Prompts")
                                    font.pixelSize: win.sectionTitleSize
                                    font.bold: true
                                    color: theme.foreground
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Active Translation Prompt")
                                    font.pixelSize: win.captionSize
                                    color: win.mutedColor
                                }

                                ComboBox {
                                    objectName: "promptPresetCombo"
                                    Layout.fillWidth: true
                                    Material.roundedScale: theme.radius
                                    textRole: "label"
                                    valueRole: "value"
                                    model: [
                                        { value: "daily", label: qsTr("Daily Conversation (daily)") },
                                        { value: "casual", label: qsTr("Casual Chat (casual)") },
                                        { value: "academic", label: qsTr("Academic Research (academic)") },
                                        { value: "creative", label: qsTr("Creative Writing (creative)") },
                                        { value: "custom_1", label: qsTr("Custom Prompt 1 (custom_1)") },
                                        { value: "custom_2", label: qsTr("Custom Prompt 2 (custom_2)") },
                                        { value: "custom_3", label: qsTr("Custom Prompt 3 (custom_3)") }
                                    ]
                                    currentIndex: win.indexForValue(model, backend.promptId)
                                    onActivated: function(idx) { backend.promptId = model[idx].value }
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Leave a custom prompt empty to fall back to the built-in Daily prompt.")
                                    font.pixelSize: win.captionSize
                                    color: win.mutedColor
                                    wrapMode: Text.Wrap
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Custom Prompt 1")
                                    font.pixelSize: win.captionSize
                                    color: backend.promptId === "custom_1" ? theme.accent : win.mutedColor
                                    font.bold: backend.promptId === "custom_1"
                                }

                                ScrollView {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 96

                                    TextArea {
                                        objectName: "promptCustom1Area"
                                        text: backend.promptCustom1
                                        wrapMode: TextEdit.Wrap
                                        placeholderText: qsTr("Enter custom system prompt for slot 1…")
                                        onTextChanged: if (activeFocus && !inputMethodComposing) backend.promptCustom1 = text
                                        onInputMethodComposingChanged: if (!inputMethodComposing && activeFocus) backend.promptCustom1 = text
                                    }
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Custom Prompt 2")
                                    font.pixelSize: win.captionSize
                                    color: backend.promptId === "custom_2" ? theme.accent : win.mutedColor
                                    font.bold: backend.promptId === "custom_2"
                                }

                                ScrollView {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 96

                                    TextArea {
                                        objectName: "promptCustom2Area"
                                        text: backend.promptCustom2
                                        wrapMode: TextEdit.Wrap
                                        placeholderText: qsTr("Enter custom system prompt for slot 2…")
                                        onTextChanged: if (activeFocus && !inputMethodComposing) backend.promptCustom2 = text
                                        onInputMethodComposingChanged: if (!inputMethodComposing && activeFocus) backend.promptCustom2 = text
                                    }
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Custom Prompt 3")
                                    font.pixelSize: win.captionSize
                                    color: backend.promptId === "custom_3" ? theme.accent : win.mutedColor
                                    font.bold: backend.promptId === "custom_3"
                                }

                                ScrollView {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 96

                                    TextArea {
                                        objectName: "promptCustom3Area"
                                        text: backend.promptCustom3
                                        wrapMode: TextEdit.Wrap
                                        placeholderText: qsTr("Enter custom system prompt for slot 3…")
                                        onTextChanged: if (activeFocus && !inputMethodComposing) backend.promptCustom3 = text
                                        onInputMethodComposingChanged: if (!inputMethodComposing && activeFocus) backend.promptCustom3 = text
                                    }
                                }
                                }
                            }
                        }
                    }

                    // Page 3: Network & System (lazy-loaded on first visit)
                    Loader {
                        id: networkPageLoader
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        active: win.section === 3 || status === Loader.Ready
                        sourceComponent: Component {
                            Flickable {
                                clip: true
                                contentWidth: width
                                contentHeight: netCol.implicitHeight + 48
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                ColumnLayout {
                                    id: netCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 24
                                    spacing: 14

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Network & System")
                                    font.pixelSize: win.sectionTitleSize
                                    font.bold: true
                                    color: theme.foreground
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Proxy Mode")
                                    font.pixelSize: win.captionSize
                                    color: win.mutedColor
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12

                                    ComboBox {
                                        objectName: "proxyModeCombo"
                                        Layout.preferredWidth: 276
                                        Material.roundedScale: theme.radius
                                        textRole: "label"
                                        valueRole: "value"
                                        model: [
                                            { value: "system", label: qsTr("System Proxy (bypass localhost)") },
                                            { value: "none", label: qsTr("Direct Connection (No Proxy)") },
                                            { value: "custom", label: qsTr("Custom Proxy") }
                                        ]
                                        currentIndex: win.indexForValue(model, backend.proxyMode)
                                        onActivated: function(idx) { backend.proxyMode = model[idx].value }
                                    }

                                    TextField {
                                        objectName: "proxyServerField"
                                        Layout.fillWidth: true
                                        enabled: backend.proxyMode === "custom"
                                        Material.roundedScale: theme.radius
                                        text: backend.proxyServer
                                        placeholderText: "http://127.0.0.1:7890"
                                        onTextEdited: backend.proxyServer = text
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 1
                                    color: theme.colors.selection
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Timing & Debounce")
                                    font.pixelSize: Math.round(theme.textSize * 1.1)
                                    font.bold: true
                                    color: theme.foreground
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 4

                                        PlainLabel {
                                            Layout.fillWidth: true
                                            text: qsTr("Preview Debounce (ms)")
                                            font.pixelSize: win.captionSize
                                            color: win.mutedColor
                                        }

                                        SpinBox {
                                            objectName: "debounceSpin"
                                            Layout.fillWidth: true
                                            from: 0
                                            to: 2000
                                            stepSize: 50
                                            value: backend.debounceMs
                                            editable: true
                                            onValueModified: backend.debounceMs = value
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 4

                                        PlainLabel {
                                            Layout.fillWidth: true
                                            text: qsTr("Connect Timeout (ms)")
                                            font.pixelSize: win.captionSize
                                            color: win.mutedColor
                                        }

                                        SpinBox {
                                            objectName: "connectTimeoutSpin"
                                            Layout.fillWidth: true
                                            from: 200
                                            to: 30000
                                            stepSize: 250
                                            value: backend.connectTimeoutMs
                                            editable: true
                                            onValueModified: backend.connectTimeoutMs = value
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 4

                                        PlainLabel {
                                            Layout.fillWidth: true
                                            text: qsTr("Request Timeout (ms)")
                                            font.pixelSize: win.captionSize
                                            color: win.mutedColor
                                        }

                                        SpinBox {
                                            objectName: "requestTimeoutSpin"
                                            Layout.fillWidth: true
                                            from: 1000
                                            to: 120000
                                            stepSize: 1000
                                            value: backend.requestTimeoutMs
                                            editable: true
                                            onValueModified: backend.requestTimeoutMs = value
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 1
                                    color: theme.colors.selection
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Fcitx5 Startup Behavior")
                                    font.pixelSize: Math.round(theme.textSize * 1.1)
                                    font.bold: true
                                    color: theme.foreground
                                }

                                CheckBox {
                                    objectName: "fcitxActiveByDefaultCheck"
                                    Layout.fillWidth: true
                                    text: qsTr("Activate input method automatically in new applications (ActiveByDefault)")
                                    checked: backend.fcitxActiveByDefault
                                    onToggled: backend.fcitxActiveByDefault = checked
                                }

                                PlainLabel {
                                    Layout.fillWidth: true
                                    text: qsTr("Controls Fcitx5's global Behavior/ActiveByDefault option. When disabled, new windows start in plain English keyboard layout until you toggle the input method.")
                                    font.pixelSize: win.captionSize
                                    color: win.mutedColor
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }
                    }
                }
            }

            // Bottom action bar
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: theme.colors.selection
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                color: win.surfaceColor

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    spacing: 12

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        PlainLabel {
                            objectName: "saveFeedbackLabel"
                            Layout.fillWidth: true
                            text: backend.saveFeedbackText !== ""
                                ? backend.saveFeedbackText
                                : (backend.dirty ? qsTr("Unsaved changes") : backend.configPath)
                            font.pixelSize: win.captionSize
                            color: backend.saveFeedbackError
                                ? win.errorColor
                                : (backend.dirty ? theme.accent : win.mutedColor)
                            elide: Text.ElideMiddle
                        }
                    }

                    Button {
                        objectName: "reloadButton"
                        text: qsTr("Reload")
                        Material.roundedScale: theme.radius
                        onClicked: backend.reloadFromDisk()
                    }

                    Button {
                        id: saveButton
                        objectName: "saveButton"
                        text: qsTr("Save & Apply")
                        highlighted: true
                        Material.roundedScale: theme.radius
                        onClicked: backend.saveAndApply()
                        contentItem: PlainLabel {
                            text: saveButton.text
                            font: saveButton.font
                            color: theme.accentForeground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }
        }
    }

    ShortcutOverlay {
        id: shortcutOverlay
        rightToLeft: win.rightToLeft
    }

    DiscardDialog {
        id: discardDialog
        rightToLeft: win.rightToLeft
        onSaveAndCloseRequested: {
            if (backend.saveAndApply()) {
                win.forceClosing = true
                win.close()
            }
        }
        onDiscardRequested: {
            win.forceClosing = true
            win.close()
        }
    }
}
