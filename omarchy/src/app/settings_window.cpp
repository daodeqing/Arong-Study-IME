#include "app/settings_window.h"

#include "core/openai_url.h"
#include "core/prompt_presets.h"

#include <cstdlib>
#include <memory>
#include <utility>

#include <systemd/sd-bus.h>

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMetaObject>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QWidget>

#ifndef ARONG_STUDY_VERSION
#define ARONG_STUDY_VERSION "0.9.2"
#endif

namespace arong_study {
namespace {

constexpr const char *kFcitxService = "org.fcitx.Fcitx5";
constexpr const char *kControllerPath = "/controller";
constexpr const char *kControllerIface = "org.fcitx.Fcitx.Controller1";
constexpr const char *kArongPath = "/org/fcitx/Fcitx5/ArongStudy";
constexpr const char *kArongIface = "org.fcitx.Fcitx5.ArongStudy1";

struct ProviderPreset {
    const char *id;
    const char *label;
    const char *defaultEndpoint;
    const char *modelHint;
};

constexpr ProviderPreset kProviderPresets[] = {
    {"custom", "自定义 / 任意 OpenAI 兼容接口（密钥可选）", "", "例如 gpt-4o-mini / qwen3 / deepseek-chat"},
    {"local", "本地模型接口（localhost / 127.0.0.1）", "http://127.0.0.1:8317/v1", "例如 qwen2.5:7b"},
    {"openai", "OpenAI 官方", "https://api.openai.com/v1", "gpt-4o-mini"},
    {"deepseek", "DeepSeek", "https://api.deepseek.com", "deepseek-chat"},
    {"siliconflow", "硅基流动 (SiliconFlow)", "https://api.siliconflow.cn/v1", "Qwen/Qwen3-8B"},
    {"groq", "Groq", "https://api.groq.com/openai/v1", "llama-3.3-70b-versatile"},
};

const ProviderPreset *FindProviderPreset(const std::string &id) {
    for (const auto &preset : kProviderPresets) {
        if (id == preset.id) {
            return &preset;
        }
    }
    return nullptr;
}

bool IsBuiltinDefaultEndpoint(const std::string &endpoint) {
    const std::string norm = openai_url::NormalizeBaseUrl(endpoint);
    if (norm.empty()) {
        return true;
    }
    for (const auto &preset : kProviderPresets) {
        if (preset.defaultEndpoint[0] != '\0' && norm == openai_url::NormalizeBaseUrl(preset.defaultEndpoint)) {
            return true;
        }
    }
    return false;
}

struct BusDeleter {
    void operator()(sd_bus *bus) const noexcept {
        if (bus != nullptr) {
            sd_bus_flush_close_unref(bus);
        }
    }
};
using BusPtr = std::unique_ptr<sd_bus, BusDeleter>;

struct MsgDeleter {
    void operator()(sd_bus_message *msg) const noexcept {
        if (msg != nullptr) {
            sd_bus_message_unref(msg);
        }
    }
};
using MsgPtr = std::unique_ptr<sd_bus_message, MsgDeleter>;

BusPtr OpenUserBus() {
    sd_bus *raw = nullptr;
    if (sd_bus_open_user(&raw) < 0 || raw == nullptr) {
        return nullptr;
    }
    return BusPtr(raw);
}

bool CallVoidDbus(sd_bus *bus, const char *path, const char *iface, const char *method) {
    if (bus == nullptr) {
        return false;
    }
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message *rawReply = nullptr;
    const int r = sd_bus_call_method(bus, kFcitxService, path, iface, method, &err, &rawReply, "");
    MsgPtr reply(rawReply);
    sd_bus_error_free(&err);
    return r >= 0;
}

bool QueryFcitxStatus(bool *fcitxRunning, bool *arongLoaded, std::string *currentIm) {
    *fcitxRunning = false;
    *arongLoaded = false;
    currentIm->clear();

    BusPtr bus = OpenUserBus();
    if (!bus) {
        return false;
    }

    {
        sd_bus_error err = SD_BUS_ERROR_NULL;
        sd_bus_message *rawReply = nullptr;
        if (sd_bus_call_method(bus.get(), kFcitxService, kControllerPath, kControllerIface, "CurrentInputMethod", &err,
                               &rawReply, "") >= 0 &&
            rawReply != nullptr) {
            MsgPtr reply(rawReply);
            const char *im = nullptr;
            if (sd_bus_message_read(reply.get(), "s", &im) >= 0 && im != nullptr) {
                *currentIm = im;
            }
            *fcitxRunning = true;
        }
        sd_bus_error_free(&err);
    }

    {
        sd_bus_error err = SD_BUS_ERROR_NULL;
        sd_bus_message *rawReply = nullptr;
        if (sd_bus_call_method(bus.get(), kFcitxService, kArongPath, kArongIface, "GetStatus", &err, &rawReply, "") >=
                0 &&
            rawReply != nullptr) {
            MsgPtr reply(rawReply);
            *arongLoaded = true;
            *fcitxRunning = true;
        }
        sd_bus_error_free(&err);
    }

    return true;
}

bool HasEnvApiKey() {
    if (const char *envKey = std::getenv("ARONG_API_KEY"); envKey != nullptr) {
        return !openai_url::Trim(envKey).empty();
    }
    return false;
}

} // namespace

SettingsWindow::SettingsWindow(AppOptions options, QWidget *parent)
    : QMainWindow(parent), options_(std::move(options)), configPath_(DefaultConfigPath(options_.config_root)) {
    SetupUi();
    ReloadFromDisk();
    RefreshDbusStatus();
}

SettingsWindow::~SettingsWindow() {
    CancelActiveWorker();
}

void SettingsWindow::SetupUi() {
    setWindowTitle(QStringLiteral("阿龍学习输入法 — 设置"));
    resize(780, 740);
    setMinimumSize(560, 560);

    auto *scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);

    auto *container = new QWidget(scrollArea);
    auto *rootLayout = new QVBoxLayout(container);
    rootLayout->setContentsMargins(18, 16, 18, 16);
    rootLayout->setSpacing(14);

    // 1. Header bar
    auto *headerLayout = new QHBoxLayout();
    headerLayout->setSpacing(10);

    auto *titleColumn = new QVBoxLayout();
    titleColumn->setSpacing(2);

    auto *titleRow = new QHBoxLayout();
    titleRow->setSpacing(8);
    auto *titleLabel = new QLabel(QStringLiteral("阿龍学习输入法"), container);
    QFont titleFont = titleLabel->font();
    titleFont.setPointSize(titleFont.pointSize() + 4);
    titleFont.setBold(true);
    titleLabel->setFont(titleFont);
    titleRow->addWidget(titleLabel);

    auto *versionBadge = new QLabel(QStringLiteral("v") + QStringLiteral(ARONG_STUDY_VERSION), container);
    versionBadge->setStyleSheet(
        QStringLiteral("padding: 2px 8px; border-radius: 9px; border: 1px solid palette(mid); font-size: 11px;"));
    titleRow->addWidget(versionBadge);
    titleRow->addStretch(1);
    titleColumn->addLayout(titleRow);

    dbusStatusLabel_ = new QLabel(QStringLiteral("正在检查 Fcitx5 运行状态…"), container);
    dbusStatusLabel_->setObjectName(QStringLiteral("dbusStatusLabel"));
    dbusStatusLabel_->setWordWrap(true);
    titleColumn->addWidget(dbusStatusLabel_);
    headerLayout->addLayout(titleColumn, 1);

    refreshStatusButton_ = new QPushButton(QStringLiteral("刷新状态"), container);
    refreshStatusButton_->setObjectName(QStringLiteral("refreshStatusButton"));
    connect(refreshStatusButton_, &QPushButton::clicked, this, &SettingsWindow::RefreshDbusStatus);
    headerLayout->addWidget(refreshStatusButton_, 0, Qt::AlignTop);
    rootLayout->addLayout(headerLayout);

    // 2. API & Model Selection Card
    auto *apiGroup = new QGroupBox(QStringLiteral("API 接口与模型选择"), container);
    auto *apiLayout = new QVBoxLayout(apiGroup);
    apiLayout->setSpacing(10);

    auto *apiForm = new QFormLayout();
    apiForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    apiForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    apiForm->setHorizontalSpacing(12);
    apiForm->setVerticalSpacing(10);

    providerCombo_ = new QComboBox(apiGroup);
    providerCombo_->setObjectName(QStringLiteral("providerCombo"));
    for (const auto &preset : kProviderPresets) {
        providerCombo_->addItem(QString::fromUtf8(preset.label), QString::fromUtf8(preset.id));
    }
    connect(providerCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &SettingsWindow::OnProviderChanged);
    apiForm->addRow(QStringLiteral("服务商预设"), providerCombo_);

    auto *endpointCol = new QVBoxLayout();
    endpointCol->setSpacing(4);
    endpointEdit_ = new QLineEdit(apiGroup);
    endpointEdit_->setObjectName(QStringLiteral("endpointEdit"));
    endpointEdit_->setPlaceholderText(QStringLiteral(
        "输入 Base URL，例如 http://127.0.0.1:8317/v1、http://192.168.1.10:11434/v1 或 https://api.openai.com/v1"));
    endpointEdit_->setClearButtonEnabled(true);
    connect(endpointEdit_, &QLineEdit::textEdited, this, &SettingsWindow::OnEndpointTextEdited);
    connect(endpointEdit_, &QLineEdit::textChanged, this, &SettingsWindow::UpdateEndpointPreview);
    connect(endpointEdit_, &QLineEdit::textChanged, this, &SettingsWindow::OnMarkDirty);
    endpointCol->addWidget(endpointEdit_);

    endpointPreviewLabel_ = new QLabel(apiGroup);
    endpointPreviewLabel_->setObjectName(QStringLiteral("endpointPreviewLabel"));
    endpointPreviewLabel_->setWordWrap(true);
    QFont smallFont = endpointPreviewLabel_->font();
    if (smallFont.pointSize() > 1) {
        smallFont.setPointSize(smallFont.pointSize() - 1);
    }
    endpointPreviewLabel_->setFont(smallFont);
    endpointCol->addWidget(endpointPreviewLabel_);
    apiForm->addRow(QStringLiteral("接口网址 (URL)"), endpointCol);

    auto *keyCol = new QVBoxLayout();
    keyCol->setSpacing(4);
    auto *keyRow = new QHBoxLayout();
    keyRow->setSpacing(6);
    apiKeyEdit_ = new QLineEdit(apiGroup);
    apiKeyEdit_->setObjectName(QStringLiteral("apiKeyEdit"));
    apiKeyEdit_->setEchoMode(QLineEdit::Password);
    apiKeyEdit_->setPlaceholderText(QStringLiteral("本地 / 局域网 / 自定义接口可留空；远程服务请输入 API Key"));
    connect(apiKeyEdit_, &QLineEdit::textChanged, this, &SettingsWindow::OnMarkDirty);
    keyRow->addWidget(apiKeyEdit_, 1);

    toggleKeyButton_ = new QPushButton(QStringLiteral("显示"), apiGroup);
    toggleKeyButton_->setObjectName(QStringLiteral("toggleKeyButton"));
    toggleKeyButton_->setMinimumWidth(68);
    connect(toggleKeyButton_, &QPushButton::clicked, this, &SettingsWindow::OnToggleKeyVisibility);
    keyRow->addWidget(toggleKeyButton_);
    keyCol->addLayout(keyRow);

    envKeyHintLabel_ = new QLabel(
        QStringLiteral("已检测到环境变量 ARONG_API_KEY：当前会话中环境变量密钥优先于配置文件中的密钥。"), apiGroup);
    envKeyHintLabel_->setObjectName(QStringLiteral("envKeyHintLabel"));
    envKeyHintLabel_->setWordWrap(true);
    envKeyHintLabel_->setFont(smallFont);
    envKeyHintLabel_->setVisible(HasEnvApiKey());
    keyCol->addWidget(envKeyHintLabel_);
    apiForm->addRow(QStringLiteral("API 密钥"), keyCol);

    auto *modelCol = new QVBoxLayout();
    modelCol->setSpacing(6);
    auto *modelRow = new QHBoxLayout();
    modelRow->setSpacing(6);
    modelCombo_ = new QComboBox(apiGroup);
    modelCombo_->setObjectName(QStringLiteral("modelCombo"));
    modelCombo_->setEditable(true);
    modelCombo_->setInsertPolicy(QComboBox::NoInsert);
    if (auto *lineEdit = modelCombo_->lineEdit()) {
        lineEdit->setPlaceholderText(QStringLiteral("输入模型 ID，或点击右侧「获取模型」查看并选择"));
        lineEdit->setClearButtonEnabled(true);
    }
    connect(modelCombo_, &QComboBox::currentTextChanged, this, &SettingsWindow::OnMarkDirty);
    modelRow->addWidget(modelCombo_, 1);

    fetchModelsButton_ = new QPushButton(QStringLiteral("获取模型"), apiGroup);
    fetchModelsButton_->setObjectName(QStringLiteral("fetchModelsButton"));
    fetchModelsButton_->setMinimumWidth(104);
    connect(fetchModelsButton_, &QPushButton::clicked, this, [this] {
        if (activeTask_ == TaskKind::FetchModels) {
            CancelActiveWorker();
        } else {
            StartFetchModels();
        }
    });
    modelRow->addWidget(fetchModelsButton_);
    modelCol->addLayout(modelRow);

    fetchStatusLabel_ =
        new QLabel(QStringLiteral("输入接口网址与密钥后，点击「获取模型」即可从 /models 拉取可用模型列表。"), apiGroup);
    fetchStatusLabel_->setObjectName(QStringLiteral("fetchStatusLabel"));
    fetchStatusLabel_->setWordWrap(true);
    fetchStatusLabel_->setFont(smallFont);
    modelCol->addWidget(fetchStatusLabel_);

    modelFilterEdit_ = new QLineEdit(apiGroup);
    modelFilterEdit_->setObjectName(QStringLiteral("modelFilterEdit"));
    modelFilterEdit_->setPlaceholderText(QStringLiteral("搜索筛选模型名（例如 qwen、deepseek、gpt-4o）…"));
    modelFilterEdit_->setClearButtonEnabled(true);
    modelFilterEdit_->setVisible(false);
    connect(modelFilterEdit_, &QLineEdit::textChanged, this, &SettingsWindow::OnModelFilterChanged);
    modelCol->addWidget(modelFilterEdit_);

    modelListWidget_ = new QListWidget(apiGroup);
    modelListWidget_->setObjectName(QStringLiteral("modelListWidget"));
    modelListWidget_->setMinimumHeight(120);
    modelListWidget_->setMaximumHeight(180);
    modelListWidget_->setVisible(false);
    connect(modelListWidget_, &QListWidget::itemClicked, this, &SettingsWindow::OnModelItemActivated);
    connect(modelListWidget_, &QListWidget::itemActivated, this, &SettingsWindow::OnModelItemActivated);
    modelCol->addWidget(modelListWidget_);
    apiForm->addRow(QStringLiteral("模型选择"), modelCol);

    auto *testCol = new QVBoxLayout();
    testCol->setSpacing(6);
    auto *testBar = new QHBoxLayout();
    testConnectionButton_ = new QPushButton(QStringLiteral("测试连通性"), apiGroup);
    testConnectionButton_->setObjectName(QStringLiteral("testConnectionButton"));
    testConnectionButton_->setMinimumWidth(116);
    connect(testConnectionButton_, &QPushButton::clicked, this, [this] {
        if (activeTask_ == TaskKind::TestConnection) {
            CancelActiveWorker();
        } else {
            StartConnectionTest();
        }
    });
    testBar->addWidget(testConnectionButton_);

    auto *testHint =
        new QLabel(QStringLiteral("直接使用上方当前填写的网址、密钥与模型发送一次实测翻译请求。"), apiGroup);
    testHint->setWordWrap(true);
    testHint->setFont(smallFont);
    testBar->addWidget(testHint, 1);
    testCol->addLayout(testBar);

    testResultView_ = new QPlainTextEdit(apiGroup);
    testResultView_->setObjectName(QStringLiteral("testResultView"));
    testResultView_->setReadOnly(true);
    testResultView_->setFixedHeight(78);
    testResultView_->setPlaceholderText(QStringLiteral("点击「测试连通性」后，此处显示 HTTP 状态码、延迟和示例译文。"));
    testCol->addWidget(testResultView_);
    apiForm->addRow(QStringLiteral("连通性测试"), testCol);

    apiLayout->addLayout(apiForm);
    rootLayout->addWidget(apiGroup);

    // 3. Input & Network Preferences Card
    auto *prefGroup = new QGroupBox(QStringLiteral("输入与网络偏好"), container);
    auto *prefLayout = new QVBoxLayout(prefGroup);
    prefLayout->setSpacing(10);

    auto *checkGrid = new QGridLayout();
    checkGrid->setHorizontalSpacing(16);
    checkGrid->setVerticalSpacing(6);

    sentenceTranslationCheck_ = new QCheckBox(QStringLiteral("开启整句英文翻译"), prefGroup);
    sentenceTranslationCheck_->setObjectName(QStringLiteral("sentenceTranslationCheck"));
    connect(sentenceTranslationCheck_, &QCheckBox::toggled, this, &SettingsWindow::OnMarkDirty);
    checkGrid->addWidget(sentenceTranslationCheck_, 0, 0);

    defaultEnglishCheck_ = new QCheckBox(QStringLiteral("默认输出英文译文（EN译）"), prefGroup);
    defaultEnglishCheck_->setObjectName(QStringLiteral("defaultEnglishCheck"));
    connect(defaultEnglishCheck_, &QCheckBox::toggled, this, &SettingsWindow::OnMarkDirty);
    checkGrid->addWidget(defaultEnglishCheck_, 0, 1);

    cetVocabularyCheck_ = new QCheckBox(QStringLiteral("显示 CET-4/6 词汇释义"), prefGroup);
    cetVocabularyCheck_->setObjectName(QStringLiteral("cetVocabularyCheck"));
    connect(cetVocabularyCheck_, &QCheckBox::toggled, this, &SettingsWindow::OnMarkDirty);
    checkGrid->addWidget(cetVocabularyCheck_, 1, 0);

    fuzzyPinyinCheck_ = new QCheckBox(QStringLiteral("开启模糊音"), prefGroup);
    fuzzyPinyinCheck_->setObjectName(QStringLiteral("fuzzyPinyinCheck"));
    connect(fuzzyPinyinCheck_, &QCheckBox::toggled, this, &SettingsWindow::OnMarkDirty);
    checkGrid->addWidget(fuzzyPinyinCheck_, 1, 1);
    prefLayout->addLayout(checkGrid);

    auto *prefForm = new QFormLayout();
    prefForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    prefForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    prefForm->setHorizontalSpacing(12);
    prefForm->setVerticalSpacing(8);

    promptPresetCombo_ = new QComboBox(prefGroup);
    promptPresetCombo_->setObjectName(QStringLiteral("promptPresetCombo"));
    promptPresetCombo_->addItem(QStringLiteral("日常交流 (daily)"), QStringLiteral("daily"));
    promptPresetCombo_->addItem(QStringLiteral("口语模式 (casual)"), QStringLiteral("casual"));
    promptPresetCombo_->addItem(QStringLiteral("学术科研 (academic)"), QStringLiteral("academic"));
    promptPresetCombo_->addItem(QStringLiteral("写作创作 (creative)"), QStringLiteral("creative"));
    promptPresetCombo_->addItem(QStringLiteral("自定义提示词 1 (custom_1)"), QStringLiteral("custom_1"));
    promptPresetCombo_->addItem(QStringLiteral("自定义提示词 2 (custom_2)"), QStringLiteral("custom_2"));
    promptPresetCombo_->addItem(QStringLiteral("自定义提示词 3 (custom_3)"), QStringLiteral("custom_3"));
    connect(promptPresetCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &SettingsWindow::OnMarkDirty);
    prefForm->addRow(QStringLiteral("翻译场景预设"), promptPresetCombo_);

    auto *schemaRow = new QHBoxLayout();
    schemaRow->setSpacing(8);
    schemaCombo_ = new QComboBox(prefGroup);
    schemaCombo_->setObjectName(QStringLiteral("schemaCombo"));
    schemaCombo_->addItem(QStringLiteral("全拼 (quanpin)"), QStringLiteral("quanpin"));
    schemaCombo_->addItem(QStringLiteral("双拼 (shuangpin)"), QStringLiteral("shuangpin"));
    connect(schemaCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &SettingsWindow::OnSchemaChanged);
    schemaRow->addWidget(schemaCombo_, 1);

    shuangpinLayoutCombo_ = new QComboBox(prefGroup);
    shuangpinLayoutCombo_->setObjectName(QStringLiteral("shuangpinLayoutCombo"));
    shuangpinLayoutCombo_->addItem(QStringLiteral("小鹤双拼"), QStringLiteral("xiaohe"));
    shuangpinLayoutCombo_->addItem(QStringLiteral("自然码"), QStringLiteral("ziranma"));
    shuangpinLayoutCombo_->addItem(QStringLiteral("微软双拼"), QStringLiteral("microsoft"));
    shuangpinLayoutCombo_->addItem(QStringLiteral("搜狗双拼"), QStringLiteral("sogou"));
    shuangpinLayoutCombo_->addItem(QStringLiteral("紫光双拼"), QStringLiteral("ziguang"));
    shuangpinLayoutCombo_->addItem(QStringLiteral("智能ABC"), QStringLiteral("zhinengabc"));
    shuangpinLayoutCombo_->addItem(QStringLiteral("国标双拼"), QStringLiteral("guobiao"));
    shuangpinLayoutCombo_->addItem(QStringLiteral("拼音加加"), QStringLiteral("pinyinjiajia"));
    connect(shuangpinLayoutCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &SettingsWindow::OnMarkDirty);
    schemaRow->addWidget(shuangpinLayoutCombo_, 1);
    prefForm->addRow(QStringLiteral("拼音方案"), schemaRow);

    auto *proxyRow = new QHBoxLayout();
    proxyRow->setSpacing(8);
    proxyModeCombo_ = new QComboBox(prefGroup);
    proxyModeCombo_->setObjectName(QStringLiteral("proxyModeCombo"));
    proxyModeCombo_->addItem(QStringLiteral("跟随系统（环回 / 局域网 / Tailscale 自动直连）"),
                             QStringLiteral("system"));
    proxyModeCombo_->addItem(QStringLiteral("直连（不使用任何代理）"), QStringLiteral("none"));
    proxyModeCombo_->addItem(QStringLiteral("自定义代理服务器"), QStringLiteral("custom"));
    connect(proxyModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &SettingsWindow::OnProxyModeChanged);
    proxyRow->addWidget(proxyModeCombo_, 1);

    proxyServerEdit_ = new QLineEdit(prefGroup);
    proxyServerEdit_->setObjectName(QStringLiteral("proxyServerEdit"));
    proxyServerEdit_->setPlaceholderText(QStringLiteral("http://127.0.0.1:7890"));
    connect(proxyServerEdit_, &QLineEdit::textChanged, this, &SettingsWindow::OnMarkDirty);
    proxyRow->addWidget(proxyServerEdit_, 1);
    prefForm->addRow(QStringLiteral("网络代理"), proxyRow);

    prefLayout->addLayout(prefForm);
    rootLayout->addWidget(prefGroup);

    // 4. Footer bar
    auto *footerLayout = new QVBoxLayout();
    footerLayout->setSpacing(6);

    configPathLabel_ = new QLabel(QStringLiteral("配置文件：") + QString::fromStdString(configPath_.string()) +
                                      QStringLiteral("（权限 0600）"),
                                  container);
    configPathLabel_->setObjectName(QStringLiteral("configPathLabel"));
    configPathLabel_->setWordWrap(true);
    configPathLabel_->setFont(smallFont);
    footerLayout->addWidget(configPathLabel_);

    auto *actionRow = new QHBoxLayout();
    actionRow->setSpacing(8);
    saveStatusLabel_ = new QLabel(container);
    saveStatusLabel_->setObjectName(QStringLiteral("saveStatusLabel"));
    saveStatusLabel_->setWordWrap(true);
    actionRow->addWidget(saveStatusLabel_, 1);

    reloadButton_ = new QPushButton(QStringLiteral("重新加载"), container);
    reloadButton_->setObjectName(QStringLiteral("reloadButton"));
    connect(reloadButton_, &QPushButton::clicked, this, &SettingsWindow::ReloadFromDisk);
    actionRow->addWidget(reloadButton_);

    saveButton_ = new QPushButton(QStringLiteral("保存并应用"), container);
    saveButton_->setObjectName(QStringLiteral("saveButton"));
    connect(saveButton_, &QPushButton::clicked, this, &SettingsWindow::SaveAndApply);
    actionRow->addWidget(saveButton_);

    footerLayout->addLayout(actionRow);
    rootLayout->addLayout(footerLayout);
    rootLayout->addStretch(1);

    scrollArea->setWidget(container);
    setCentralWidget(scrollArea);
}

void SettingsWindow::ApplyConfigToForm(const Config &cfg) {
    loadingForm_ = true;
    const QSignalBlocker b1(providerCombo_);
    const QSignalBlocker b2(endpointEdit_);
    const QSignalBlocker b3(apiKeyEdit_);
    const QSignalBlocker b4(modelCombo_);
    const QSignalBlocker b5(sentenceTranslationCheck_);
    const QSignalBlocker b6(defaultEnglishCheck_);
    const QSignalBlocker b7(cetVocabularyCheck_);
    const QSignalBlocker b8(fuzzyPinyinCheck_);
    const QSignalBlocker b9(promptPresetCombo_);
    const QSignalBlocker b10(schemaCombo_);
    const QSignalBlocker b11(shuangpinLayoutCombo_);
    const QSignalBlocker b12(proxyModeCombo_);
    const QSignalBlocker b13(proxyServerEdit_);

    const std::string provider = openai_url::ToLower(openai_url::Trim(cfg.provider));
    int providerIdx = providerCombo_->findData(QString::fromStdString(provider));
    if (providerIdx < 0 && !provider.empty()) {
        providerCombo_->addItem(QString::fromStdString(provider), QString::fromStdString(provider));
        providerIdx = providerCombo_->count() - 1;
    }
    if (providerIdx >= 0) {
        providerCombo_->setCurrentIndex(providerIdx);
    }

    endpointEdit_->setText(QString::fromStdString(cfg.endpoint));
    apiKeyEdit_->setText(QString::fromStdString(cfg.token));
    modelCombo_->setCurrentText(QString::fromStdString(cfg.model));

    sentenceTranslationCheck_->setChecked(cfg.sentence_translation);
    defaultEnglishCheck_->setChecked(cfg.default_output_english);
    cetVocabularyCheck_->setChecked(cfg.sentence_vocabulary);
    fuzzyPinyinCheck_->setChecked(cfg.fuzzy_pinyin);

    const int promptIdx = promptPresetCombo_->findData(QString::fromStdString(cfg.prompt_id));
    promptPresetCombo_->setCurrentIndex(promptIdx >= 0 ? promptIdx : 0);

    const int schemaIdx = schemaCombo_->findData(QString::fromStdString(cfg.schema));
    schemaCombo_->setCurrentIndex(schemaIdx >= 0 ? schemaIdx : 0);

    int spIdx = shuangpinLayoutCombo_->findData(QString::fromStdString(cfg.shuangpin_schema));
    if (spIdx < 0 && !cfg.shuangpin_schema.empty()) {
        shuangpinLayoutCombo_->addItem(QString::fromStdString(cfg.shuangpin_schema),
                                       QString::fromStdString(cfg.shuangpin_schema));
        spIdx = shuangpinLayoutCombo_->count() - 1;
    }
    shuangpinLayoutCombo_->setCurrentIndex(spIdx >= 0 ? spIdx : 0);

    const int proxyIdx = proxyModeCombo_->findData(QString::fromStdString(cfg.proxy_mode));
    proxyModeCombo_->setCurrentIndex(proxyIdx >= 0 ? proxyIdx : 0);
    proxyServerEdit_->setText(QString::fromStdString(cfg.proxy_server));

    loadingForm_ = false;
    dirty_ = false;

    UpdateSchemaControls();
    UpdateProxyControls();
    UpdateEndpointPreview();
    UpdateDirtyUi();
}

Config SettingsWindow::BuildConfigFromForm() const {
    Config cfg = loadedConfig_;
    cfg.provider = providerCombo_->currentData().toString().toStdString();
    if (cfg.provider.empty()) {
        cfg.provider = "custom";
    }
    const std::string rawEndpoint = endpointEdit_->text().toStdString();
    const std::string normEndpoint = openai_url::NormalizeBaseUrl(rawEndpoint);
    cfg.endpoint = normEndpoint;
    cfg.token = openai_url::Trim(apiKeyEdit_->text().toStdString());
    cfg.model = openai_url::Trim(modelCombo_->currentText().toStdString());

    cfg.sentence_translation = sentenceTranslationCheck_->isChecked();
    cfg.default_output_english = defaultEnglishCheck_->isChecked();
    cfg.sentence_vocabulary = cetVocabularyCheck_->isChecked();
    cfg.fuzzy_pinyin = fuzzyPinyinCheck_->isChecked();

    cfg.prompt_id = promptPresetCombo_->currentData().toString().toStdString();
    if (cfg.prompt_id.empty()) {
        cfg.prompt_id = "daily";
    }
    cfg.schema = schemaCombo_->currentData().toString().toStdString();
    if (cfg.schema.empty()) {
        cfg.schema = "quanpin";
    }
    cfg.shuangpin_schema = shuangpinLayoutCombo_->currentData().toString().toStdString();
    if (cfg.shuangpin_schema.empty()) {
        cfg.shuangpin_schema = "xiaohe";
    }
    cfg.proxy_mode = proxyModeCombo_->currentData().toString().toStdString();
    if (cfg.proxy_mode.empty()) {
        cfg.proxy_mode = "system";
    }
    cfg.proxy_server = openai_url::Trim(proxyServerEdit_->text().toStdString());
    return cfg;
}

void SettingsWindow::ReloadFromDisk() {
    Config diskCfg;
    std::string err;
    const ConfigLoadStatus status = LoadConfigStrict(configPath_, &diskCfg, &err);
    if (status == ConfigLoadStatus::Error) {
        saveStatusLabel_->setText(QStringLiteral("读取配置失败：") + QString::fromStdString(err));
        return;
    }
    loadedConfig_ = diskCfg;
    ApplyConfigToForm(loadedConfig_);
    if (status == ConfigLoadStatus::NotFound) {
        saveStatusLabel_->setText(QStringLiteral("当前使用默认配置（尚未生成 config.toml，保存后将创建）。"));
    } else {
        saveStatusLabel_->setText(QStringLiteral("已从磁盘加载最新配置。"));
    }
}

bool SettingsWindow::SaveAndApply() {
    const std::string rawEndpoint = openai_url::Trim(endpointEdit_->text().toStdString());
    if (!rawEndpoint.empty()) {
        const std::string normalized = openai_url::NormalizeBaseUrl(rawEndpoint);
        if (openai_url::HasControlChars(rawEndpoint) || !openai_url::IsHttpOrHttpsUrl(normalized)) {
            QMessageBox::warning(
                this, QStringLiteral("接口地址无效"),
                QStringLiteral(
                    "请输入有效的 http:// 或 https:// OpenAI 兼容接口地址（不支持嵌入用户名/密码或控制字符）。"));
            endpointEdit_->setFocus();
            return false;
        }
    }

    const std::string rawToken = openai_url::Trim(apiKeyEdit_->text().toStdString());
    if (openai_url::HasControlChars(rawToken)) {
        QMessageBox::warning(this, QStringLiteral("API 密钥无效"),
                             QStringLiteral("API 密钥包含非法控制字符，请检查后重试。"));
        apiKeyEdit_->setFocus();
        return false;
    }

    Config latestDisk;
    std::string loadErr;
    if (LoadConfigStrict(configPath_, &latestDisk, &loadErr) == ConfigLoadStatus::Error) {
        QMessageBox::critical(this, QStringLiteral("无法覆盖配置文件"),
                              QStringLiteral("配置文件不可读，已拒绝覆盖：\n") + QString::fromStdString(loadErr));
        return false;
    }

    // Re-base onto latest disk snapshot so unexposed fields (page_size, custom prompts, timeouts) stay intact.
    loadedConfig_ = latestDisk;
    Config nextCfg = BuildConfigFromForm();

    std::string saveErr;
    if (!SaveConfigAtomic(configPath_, nextCfg, &saveErr)) {
        QMessageBox::critical(this, QStringLiteral("保存失败"),
                              QStringLiteral("保存配置失败：\n") + QString::fromStdString(saveErr));
        return false;
    }

    loadedConfig_ = nextCfg;
    {
        const QSignalBlocker blocker(endpointEdit_);
        endpointEdit_->setText(QString::fromStdString(nextCfg.endpoint));
    }
    dirty_ = false;
    UpdateEndpointPreview();
    UpdateDirtyUi();

    std::string dbusDetail;
    if (NotifyFcitxReload(&dbusDetail)) {
        saveStatusLabel_->setText(QStringLiteral("已原子保存（0600）并热重载 Fcitx5 配置。"));
    } else if (options_.enable_dbus && !dbusDetail.empty()) {
        saveStatusLabel_->setText(QStringLiteral("已原子保存（0600）：") + QString::fromStdString(dbusDetail));
    } else {
        saveStatusLabel_->setText(QStringLiteral("已原子保存配置（0600）。"));
    }
    RefreshDbusStatus();
    return true;
}

void SettingsWindow::StartFetchModels() {
    CancelActiveWorker();

    const Config snapshot = BuildConfigFromForm();
    const std::string targetUrl = openai_url::StripQueryForDisplay(openai_url::ModelsEndpoint(snapshot.endpoint));

    activeTask_ = TaskKind::FetchModels;
    const std::uint64_t reqId = ++activeRequestId_;
    cancelFlag_ = std::make_shared<std::atomic<bool>>(false);
    auto token = cancelFlag_;

    fetchStatusLabel_->setText(QStringLiteral("正在请求 ") + QString::fromStdString(targetUrl) + QStringLiteral(" …"));
    UpdateBusyUi();

    QPointer<SettingsWindow> self(this);
    workerThread_ = std::thread([self, reqId, snapshot, token]() {
        const ModelListResult res = FetchModels(snapshot, [token]() { return token->load(std::memory_order_acquire); });
        if (auto *target = self.data()) {
            QMetaObject::invokeMethod(
                target,
                [self, reqId, res]() {
                    if (auto *win = self.data()) {
                        win->HandleFetchModelsFinished(reqId, res);
                    }
                },
                Qt::QueuedConnection);
        }
    });
}

void SettingsWindow::StartConnectionTest() {
    CancelActiveWorker();

    const Config snapshot = BuildConfigFromForm();
    activeTask_ = TaskKind::TestConnection;
    const std::uint64_t reqId = ++activeRequestId_;
    cancelFlag_ = std::make_shared<std::atomic<bool>>(false);
    auto token = cancelFlag_;

    testResultView_->setPlainText(QStringLiteral("正在测试连通性：\n接口：") +
                                  QString::fromStdString(openai_url::StripQueryForDisplay(
                                      openai_url::ChatCompletionsEndpoint(snapshot.endpoint))) +
                                  QStringLiteral("\n模型：") + QString::fromStdString(snapshot.model));
    UpdateBusyUi();

    QPointer<SettingsWindow> self(this);
    workerThread_ = std::thread([self, reqId, snapshot, token]() {
        const ApiConnectionResult res =
            TestChatConnection(snapshot, [token]() { return token->load(std::memory_order_acquire); });
        if (auto *target = self.data()) {
            QMetaObject::invokeMethod(
                target,
                [self, reqId, res]() {
                    if (auto *win = self.data()) {
                        win->HandleConnectionTestFinished(reqId, res);
                    }
                },
                Qt::QueuedConnection);
        }
    });
}

void SettingsWindow::CancelActiveWorker() {
    ++activeRequestId_;
    if (cancelFlag_) {
        cancelFlag_->store(true, std::memory_order_release);
    }
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
    if (activeTask_ != TaskKind::None) {
        if (activeTask_ == TaskKind::FetchModels && fetchStatusLabel_ != nullptr) {
            fetchStatusLabel_->setText(QStringLiteral("已取消获取模型列表。"));
        } else if (activeTask_ == TaskKind::TestConnection && testResultView_ != nullptr) {
            testResultView_->setPlainText(QStringLiteral("已取消连通性测试。"));
        }
        activeTask_ = TaskKind::None;
        UpdateBusyUi();
    }
    cancelFlag_.reset();
}

void SettingsWindow::HandleFetchModelsFinished(std::uint64_t requestId, const ModelListResult &result) {
    if (requestId != activeRequestId_) {
        return;
    }
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
    cancelFlag_.reset();
    activeTask_ = TaskKind::None;
    UpdateBusyUi();

    if (result.cancelled) {
        fetchStatusLabel_->setText(QStringLiteral("已取消获取模型列表。"));
        return;
    }
    if (!result.ok) {
        fetchStatusLabel_->setText(QStringLiteral("获取失败：") + QString::fromStdString(result.error));
        return;
    }

    fetchedModels_ = result.models;
    {
        const QSignalBlocker blocker(modelCombo_);
        const QString currentText = modelCombo_->currentText();
        modelCombo_->clear();
        for (const std::string &model : fetchedModels_) {
            modelCombo_->addItem(QString::fromStdString(model));
        }
        if (!currentText.trimmed().isEmpty()) {
            modelCombo_->setCurrentText(currentText);
        } else if (!fetchedModels_.empty()) {
            modelCombo_->setCurrentText(QString::fromStdString(fetchedModels_.front()));
        }
    }
    if (modelCombo_->currentText().trimmed().toStdString() != loadedConfig_.model) {
        OnMarkDirty();
    }

    modelFilterEdit_->setVisible(true);
    modelListWidget_->setVisible(true);
    UpdateModelListFilter();

    fetchStatusLabel_->setText(QStringLiteral("已获取 ") + QString::number(fetchedModels_.size()) +
                               QStringLiteral(" 个模型（HTTP ") + QString::number(result.http_code) +
                               QStringLiteral(" · ") + QString::number(result.latency_ms) +
                               QStringLiteral(" ms），可在下方搜索或点击选中。"));
}

void SettingsWindow::HandleConnectionTestFinished(std::uint64_t requestId, const ApiConnectionResult &result) {
    if (requestId != activeRequestId_) {
        return;
    }
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
    cancelFlag_.reset();
    activeTask_ = TaskKind::None;
    UpdateBusyUi();

    if (result.cancelled) {
        testResultView_->setPlainText(QStringLiteral("已取消连通性测试。"));
        return;
    }

    if (result.ok) {
        QString summary = QStringLiteral("连接成功：HTTP ") + QString::number(result.http_code) +
                          QStringLiteral(" · ") + QString::number(result.latency_ms) + QStringLiteral(" ms\n接口：") +
                          QString::fromStdString(result.endpoint) + QStringLiteral("\n模型：") +
                          QString::fromStdString(result.model);
        if (!result.sample.empty()) {
            summary += QStringLiteral("\n示例译文：") + QString::fromStdString(result.sample);
        }
        testResultView_->setPlainText(summary);
    } else {
        QString summary = QStringLiteral("测试失败");
        if (result.http_code > 0 || result.latency_ms > 0) {
            summary += QStringLiteral("（");
            if (result.http_code > 0) {
                summary += QStringLiteral("HTTP ") + QString::number(result.http_code);
                if (result.latency_ms > 0) {
                    summary += QStringLiteral(" · ");
                }
            }
            if (result.latency_ms > 0) {
                summary += QString::number(result.latency_ms) + QStringLiteral(" ms");
            }
            summary += QStringLiteral("）");
        }
        summary += QStringLiteral("：") + QString::fromStdString(result.error);
        if (!result.endpoint.empty()) {
            summary += QStringLiteral("\n接口：") + QString::fromStdString(result.endpoint);
        }
        testResultView_->setPlainText(summary);
    }
}

void SettingsWindow::OnProviderChanged(int /*index*/) {
    if (loadingForm_) {
        return;
    }
    const std::string provider = providerCombo_->currentData().toString().toStdString();
    const ProviderPreset *preset = FindProviderPreset(provider);
    if (preset != nullptr) {
        const std::string currentUrl = endpointEdit_->text().toStdString();
        if (IsBuiltinDefaultEndpoint(currentUrl)) {
            const QSignalBlocker blocker(endpointEdit_);
            endpointEdit_->setText(QString::fromUtf8(preset->defaultEndpoint));
        }
        if (auto *lineEdit = modelCombo_->lineEdit()) {
            lineEdit->setPlaceholderText(QString::fromUtf8(preset->modelHint));
        }
    }
    UpdateEndpointPreview();
    OnMarkDirty();
}

void SettingsWindow::OnEndpointTextEdited(const QString &text) {
    if (loadingForm_) {
        return;
    }
    const std::string raw = text.toStdString();
    const std::string currentProvider = providerCombo_->currentData().toString().toStdString();
    if (currentProvider == "local" && openai_url::IsHttpOrHttpsUrl(raw) && !openai_url::IsLoopbackUrl(raw)) {
        const std::string inferred = openai_url::InferProviderFromBaseUrl(raw);
        const int idx = providerCombo_->findData(QString::fromStdString(inferred));
        if (idx >= 0) {
            const QSignalBlocker blocker(providerCombo_);
            providerCombo_->setCurrentIndex(idx);
        }
    }
}

void SettingsWindow::OnToggleKeyVisibility() {
    apiKeyVisible_ = !apiKeyVisible_;
    apiKeyEdit_->setEchoMode(apiKeyVisible_ ? QLineEdit::Normal : QLineEdit::Password);
    toggleKeyButton_->setText(apiKeyVisible_ ? QStringLiteral("隐藏") : QStringLiteral("显示"));
}

void SettingsWindow::OnModelFilterChanged(const QString & /*text*/) {
    UpdateModelListFilter();
}

void SettingsWindow::OnModelItemActivated(QListWidgetItem *item) {
    if (item == nullptr) {
        return;
    }
    modelCombo_->setCurrentText(item->text());
    OnMarkDirty();
}

void SettingsWindow::OnSchemaChanged(int /*index*/) {
    UpdateSchemaControls();
    OnMarkDirty();
}

void SettingsWindow::OnProxyModeChanged(int /*index*/) {
    UpdateProxyControls();
    UpdateEndpointPreview();
    OnMarkDirty();
}

void SettingsWindow::OnMarkDirty() {
    if (loadingForm_) {
        return;
    }
    dirty_ = true;
    UpdateDirtyUi();
}

void SettingsWindow::UpdateEndpointPreview() {
    const std::string raw = openai_url::Trim(endpointEdit_->text().toStdString());
    if (raw.empty()) {
        endpointPreviewLabel_->setText(QStringLiteral(
            "支持输入 Base URL（如 http://127.0.0.1:8317/v1）或完整 /chat/completions 地址，保存时自动规范化。"));
        return;
    }
    if (openai_url::HasControlChars(raw) || !openai_url::IsHttpOrHttpsUrl(raw)) {
        endpointPreviewLabel_->setText(
            QStringLiteral("请输入合法的 http:// 或 https:// 网址（不含控制字符或嵌入账号密码）。"));
        return;
    }

    const std::string modelsEp = openai_url::StripQueryForDisplay(openai_url::ModelsEndpoint(raw));
    const std::string chatEp = openai_url::StripQueryForDisplay(openai_url::ChatCompletionsEndpoint(raw));
    const std::string proxyMode = proxyModeCombo_->currentData().toString().toStdString();

    QString preview = QStringLiteral("模型列表：") + QString::fromStdString(modelsEp) +
                      QStringLiteral("  |  对话测试：") + QString::fromStdString(chatEp);
    if (openai_url::ShouldBypassProxy(chatEp, proxyMode) && proxyMode != "none") {
        preview += QStringLiteral("\n已启用直连绕过系统代理（环回 / 局域网 / 单标签主机 / Tailscale）。");
    }
    endpointPreviewLabel_->setText(preview);
}

void SettingsWindow::UpdateModelListFilter() {
    const QString needle = modelFilterEdit_->text().trimmed();
    const QString selectedModel = modelCombo_->currentText().trimmed();
    modelListWidget_->clear();

    for (const std::string &model : fetchedModels_) {
        const QString qModel = QString::fromStdString(model);
        if (!needle.isEmpty() && !qModel.contains(needle, Qt::CaseInsensitive)) {
            continue;
        }
        auto *item = new QListWidgetItem(qModel, modelListWidget_);
        if (!selectedModel.isEmpty() && qModel == selectedModel) {
            modelListWidget_->setCurrentItem(item);
        }
    }
}

void SettingsWindow::UpdateSchemaControls() {
    const bool isShuangpin = (schemaCombo_->currentData().toString() == QStringLiteral("shuangpin"));
    shuangpinLayoutCombo_->setEnabled(isShuangpin);
}

void SettingsWindow::UpdateProxyControls() {
    const bool isCustom = (proxyModeCombo_->currentData().toString() == QStringLiteral("custom"));
    proxyServerEdit_->setEnabled(isCustom);
}

void SettingsWindow::UpdateBusyUi() {
    const bool busy = (activeTask_ != TaskKind::None);
    fetchModelsButton_->setEnabled(!busy || activeTask_ == TaskKind::FetchModels);
    fetchModelsButton_->setText(activeTask_ == TaskKind::FetchModels ? QStringLiteral("取消")
                                                                     : QStringLiteral("获取模型"));

    testConnectionButton_->setEnabled(!busy || activeTask_ == TaskKind::TestConnection);
    testConnectionButton_->setText(activeTask_ == TaskKind::TestConnection ? QStringLiteral("取消")
                                                                           : QStringLiteral("测试连通性"));
}

void SettingsWindow::UpdateDirtyUi() {
    const QString prefix = dirty_ ? QStringLiteral("[有未保存修改] ") : QStringLiteral("");
    if (dirty_) {
        saveStatusLabel_->setText(prefix + QStringLiteral("修改后请点击「保存并应用」使配置在输入法中生效。"));
    }
    saveButton_->setText(dirty_ ? QStringLiteral("保存并应用 *") : QStringLiteral("保存并应用"));
}

void SettingsWindow::RefreshDbusStatus() {
    if (!options_.enable_dbus) {
        dbusStatusLabel_->setText(QStringLiteral("独立配置模式（未连接 D-Bus）"));
        return;
    }

    bool fcitxRunning = false;
    bool arongLoaded = false;
    std::string currentIm;
    if (!QueryFcitxStatus(&fcitxRunning, &arongLoaded, &currentIm)) {
        dbusStatusLabel_->setText(QStringLiteral("未连接到用户 D-Bus 会话，保存后将在下次启动 Fcitx5 时生效。"));
        return;
    }
    if (arongLoaded) {
        const QString imStr = currentIm.empty() ? QStringLiteral("未激活") : QString::fromStdString(currentIm);
        dbusStatusLabel_->setText(QStringLiteral("Fcitx5 已运行 · ArongStudy1 插件已就绪（当前输入法：") + imStr +
                                  QStringLiteral("）"));
    } else if (fcitxRunning) {
        dbusStatusLabel_->setText(
            QStringLiteral("Fcitx5 已运行，但尚未加载 ArongStudy1（请先执行 arong-studyctl --enable）"));
    } else {
        dbusStatusLabel_->setText(QStringLiteral("Fcitx5 当前未运行；保存配置后，启动 Fcitx5 即可生效。"));
    }
}

bool SettingsWindow::NotifyFcitxReload(std::string *detailOut) const {
    if (!options_.enable_dbus) {
        return false;
    }
    BusPtr bus = OpenUserBus();
    if (!bus) {
        if (detailOut != nullptr) {
            *detailOut = "D-Bus 不可用";
        }
        return false;
    }
    const bool reloadedArong = CallVoidDbus(bus.get(), kArongPath, kArongIface, "ReloadConfig");
    CallVoidDbus(bus.get(), kControllerPath, kControllerIface, "ReloadConfig");
    if (!reloadedArong && detailOut != nullptr) {
        *detailOut = "Fcitx5 未加载 ArongStudy1（下次启用输入法时生效）";
    }
    return reloadedArong;
}

} // namespace arong_study
