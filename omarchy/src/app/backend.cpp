#include "app/backend.h"

#include "core/dbus_client.h"
#include "core/fcitx_ini.h"
#include "core/openai_url.h"
#include "core/paths.h"
#include "core/prompt_presets.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <thread>
#include <utility>

#include <QLocale>
#include <QMetaObject>
#include <QPointer>

#ifndef ARONG_STUDY_VERSION
#define ARONG_STUDY_VERSION "0.9.2"
#endif

namespace arong_study {
namespace {

struct ProviderDefault {
    const char *id;
    const char *defaultEndpoint;
};

constexpr std::array<ProviderDefault, 6> kProviderDefaults = {{
    {"custom", ""},
    {"local", "http://127.0.0.1:8317/v1"},
    {"openai", "https://api.openai.com/v1"},
    {"deepseek", "https://api.deepseek.com"},
    {"siliconflow", "https://api.siliconflow.cn/v1"},
    {"groq", "https://api.groq.com/openai/v1"},
}};

const ProviderDefault *FindProviderDefault(const std::string &id) {
    for (const auto &entry : kProviderDefaults) {
        if (id == entry.id) {
            return &entry;
        }
    }
    return nullptr;
}

bool IsBuiltinDefaultEndpoint(const std::string &endpoint) {
    const std::string norm = openai_url::NormalizeBaseUrl(endpoint);
    if (norm.empty()) {
        return true;
    }
    for (const auto &entry : kProviderDefaults) {
        if (entry.defaultEndpoint[0] != '\0' && norm == openai_url::NormalizeBaseUrl(entry.defaultEndpoint)) {
            return true;
        }
    }
    return false;
}

bool HasEnvApiKey() {
    if (const char *envKey = std::getenv("ARONG_API_KEY"); envKey != nullptr) {
        return !openai_url::Trim(envKey).empty();
    }
    return false;
}

Config NormalizedForComparison(Config cfg) {
    cfg.endpoint = openai_url::NormalizeBaseUrl(cfg.endpoint);
    cfg.token = openai_url::Trim(cfg.token);
    cfg.model = openai_url::Trim(cfg.model);
    cfg.proxy_server = openai_url::Trim(cfg.proxy_server);
    cfg.page_size = std::clamp(cfg.page_size, 3, 9);
    cfg.debounce_ms = std::clamp(cfg.debounce_ms, 0, 2000);
    cfg.connect_timeout_ms = std::clamp(cfg.connect_timeout_ms, 200, 30000);
    cfg.request_timeout_ms = std::clamp(cfg.request_timeout_ms, 1000, 120000);
    return cfg;
}

} // namespace

SettingsBackend::SettingsBackend(AppOptions options, QObject *parent)
    : QObject(parent), options_(std::move(options)), configPath_(DefaultConfigPath(options_.config_root)),
      fcitxConfigPath_(ResolveFcitxConfigDir(options_.config_root) / "config"), envApiKeyPresent_(HasEnvApiKey()) {
    reloadFromDisk();
    refreshDbusStatus();
    rebuildFetchStatusText();
    rebuildTestResultText();
}

SettingsBackend::~SettingsBackend() {
    cancelFetchToken();
    cancelTestToken();
    joinFetchThread();
    joinTestThread();
}

void SettingsBackend::emitAllConfigSignals() {
    emit apiConfigChanged();
    emit privacyDisclosureChanged();
    emit inputSettingsChanged();
    emit promptsChanged();
    emit networkSettingsChanged();
    emit configFieldsChanged();
}

void SettingsBackend::joinFetchThread() {
    if (fetchThread_.joinable()) {
        fetchThread_.join();
    }
}

void SettingsBackend::joinTestThread() {
    if (testThread_.joinable()) {
        testThread_.join();
    }
}

QString SettingsBackend::appVersion() const {
    return QStringLiteral(ARONG_STUDY_VERSION);
}

QString SettingsBackend::configPath() const {
    return QString::fromStdString(configPath_.string());
}

QString SettingsBackend::provider() const {
    return QString::fromStdString(draft_.provider);
}

void SettingsBackend::setProvider(const QString &value) {
    const std::string next = value.trimmed().toLower().toStdString();
    if (next.empty() || next == draft_.provider) {
        return;
    }
    draft_.provider = next;
    emit apiConfigChanged();
    emit privacyDisclosureChanged();
    updateDirtyState();
}

void SettingsBackend::selectProvider(const QString &providerId) {
    const std::string next = providerId.trimmed().toLower().toStdString();
    if (next.empty()) {
        return;
    }
    bool changed = false;
    if (draft_.provider != next) {
        draft_.provider = next;
        changed = true;
    }
    if (const auto *preset = FindProviderDefault(next);
        preset != nullptr && preset->defaultEndpoint[0] != '\0' && IsBuiltinDefaultEndpoint(draft_.endpoint)) {
        if (draft_.endpoint != preset->defaultEndpoint) {
            draft_.endpoint = preset->defaultEndpoint;
            changed = true;
        }
    }
    if (changed) {
        emit apiConfigChanged();
        emit privacyDisclosureChanged();
        updateDirtyState();
    }
}

QString SettingsBackend::endpoint() const {
    return QString::fromStdString(draft_.endpoint);
}

void SettingsBackend::setEndpoint(const QString &value) {
    const std::string next = value.toStdString();
    if (next == draft_.endpoint) {
        return;
    }
    draft_.endpoint = next;
    emit apiConfigChanged();
    emit privacyDisclosureChanged();
    updateDirtyState();
}

void SettingsBackend::onEndpointEdited(const QString &value) {
    const std::string next = value.toStdString();
    bool changed = (draft_.endpoint != next);
    draft_.endpoint = next;

    const std::string norm = openai_url::NormalizeBaseUrl(next);
    if (openai_url::IsHttpOrHttpsUrl(norm) && draft_.provider == "local" && !openai_url::IsLoopbackUrl(norm)) {
        const std::string inferred = openai_url::InferProviderFromBaseUrl(norm);
        if (inferred != draft_.provider) {
            draft_.provider = inferred;
            changed = true;
        }
    }
    if (changed) {
        emit apiConfigChanged();
        emit privacyDisclosureChanged();
        updateDirtyState();
    }
}

QString SettingsBackend::endpointPreview() const {
    const std::string raw = openai_url::Trim(draft_.endpoint);
    if (raw.empty()) {
        return tr("Enter an OpenAI-compatible Base URL (for example http://127.0.0.1:8317/v1)");
    }
    if (openai_url::HasControlChars(raw)) {
        return tr("Invalid URL: control characters are not allowed");
    }
    const std::string chatUrl = openai_url::ChatCompletionsEndpoint(raw);
    if (!openai_url::IsHttpOrHttpsUrl(chatUrl)) {
        return tr("URL must start with http:// or https:// without embedded credentials");
    }
    if (!openai_url::IsAllowedEndpointUrl(chatUrl)) {
        return tr("Public remote endpoints must use https:// (http:// is allowed only for local/LAN/Tailscale hosts)");
    }
    const std::string display = openai_url::StripQueryForDisplay(chatUrl);
    if (proxyBypassActive()) {
        return tr("Request URL: %1 (direct local connection, proxy bypassed)").arg(QString::fromStdString(display));
    }
    return tr("Request URL: %1").arg(QString::fromStdString(display));
}

QString SettingsBackend::privacyDisclosureText() const {
    if (!draft_.sentence_translation) {
        return tr("Sentence translation is OFF (local-only mode). No typed text leaves your machine.");
    }
    std::string host;
    const std::string chatUrl = openai_url::ChatCompletionsEndpoint(draft_.endpoint);
    if (!openai_url::ParseHttpHost(chatUrl, host)) {
        return tr("Opt-in enabled, but no valid target endpoint is configured. Only committed Chinese clauses are sent "
                  "once configured.");
    }
    const QString hostStr = QString::fromStdString(host);
    if (openai_url::IsDirectLocalUrl(chatUrl)) {
        return tr("Opt-in target: %1 (local/LAN). Sends only committed Chinese clauses and the active system prompt; "
                  "password fields, raw pinyin, and dictionaries are never sent.")
            .arg(hostStr);
    }
    return tr("Opt-in target: %1 (remote HTTPS · provider: %2). Sends only committed Chinese clauses and the active "
              "system prompt; password fields, raw pinyin, and dictionaries are never sent.")
        .arg(hostStr, QString::fromStdString(draft_.provider));
}

bool SettingsBackend::proxyBypassActive() const {
    const std::string chatUrl = openai_url::ChatCompletionsEndpoint(draft_.endpoint);
    return openai_url::IsHttpOrHttpsUrl(chatUrl) && openai_url::ShouldBypassProxy(chatUrl, draft_.proxy_mode);
}

QString SettingsBackend::apiKey() const {
    return QString::fromStdString(draft_.token);
}

void SettingsBackend::setApiKey(const QString &value) {
    const std::string next = value.toStdString();
    if (next == draft_.token) {
        return;
    }
    draft_.token = next;
    emit apiConfigChanged();
    updateDirtyState();
}

QString SettingsBackend::model() const {
    return QString::fromStdString(draft_.model);
}

void SettingsBackend::setModel(const QString &value) {
    const std::string next = value.toStdString();
    if (next == draft_.model) {
        return;
    }
    draft_.model = next;
    emit apiConfigChanged();
    updateDirtyState();
}

void SettingsBackend::selectModel(const QString &modelId) {
    setModel(modelId.trimmed());
}

void SettingsBackend::setModelFilter(const QString &value) {
    if (value == modelFilter_) {
        return;
    }
    modelFilter_ = value;
    rebuildFilteredModels();
    emit modelsChanged();
}

void SettingsBackend::setSentenceTranslation(bool value) {
    if (draft_.sentence_translation == value) {
        return;
    }
    draft_.sentence_translation = value;
    emit inputSettingsChanged();
    emit privacyDisclosureChanged();
    updateDirtyState();
}

void SettingsBackend::setDefaultOutputEnglish(bool value) {
    if (draft_.default_output_english == value) {
        return;
    }
    draft_.default_output_english = value;
    emit inputSettingsChanged();
    updateDirtyState();
}

void SettingsBackend::setSentenceVocabulary(bool value) {
    if (draft_.sentence_vocabulary == value) {
        return;
    }
    draft_.sentence_vocabulary = value;
    emit inputSettingsChanged();
    updateDirtyState();
}

void SettingsBackend::setFuzzyPinyin(bool value) {
    if (draft_.fuzzy_pinyin == value) {
        return;
    }
    draft_.fuzzy_pinyin = value;
    emit inputSettingsChanged();
    updateDirtyState();
}

QString SettingsBackend::schema() const {
    return QString::fromStdString(draft_.schema);
}

void SettingsBackend::setSchema(const QString &value) {
    const std::string next = value.trimmed().toLower().toStdString();
    if ((next != "quanpin" && next != "shuangpin") || next == draft_.schema) {
        return;
    }
    draft_.schema = next;
    emit inputSettingsChanged();
    updateDirtyState();
}

QString SettingsBackend::shuangpinSchema() const {
    return QString::fromStdString(draft_.shuangpin_schema);
}

void SettingsBackend::setShuangpinSchema(const QString &value) {
    const std::string next = value.trimmed().toLower().toStdString();
    if (next.empty() || next == draft_.shuangpin_schema) {
        return;
    }
    draft_.shuangpin_schema = next;
    emit inputSettingsChanged();
    updateDirtyState();
}

void SettingsBackend::setPageSize(int value) {
    const int clamped = std::clamp(value, 3, 9);
    if (draft_.page_size == clamped) {
        return;
    }
    draft_.page_size = clamped;
    emit inputSettingsChanged();
    updateDirtyState();
}

QString SettingsBackend::punctuationLock() const {
    return QString::fromStdString(draft_.punctuation_lock);
}

void SettingsBackend::setPunctuationLock(const QString &value) {
    const std::string next = value.trimmed().toLower().toStdString();
    if ((next != "follow" && next != "chinese" && next != "english") || next == draft_.punctuation_lock) {
        return;
    }
    draft_.punctuation_lock = next;
    emit inputSettingsChanged();
    updateDirtyState();
}

QString SettingsBackend::promptId() const {
    return QString::fromStdString(draft_.prompt_id);
}

void SettingsBackend::setPromptId(const QString &value) {
    const std::string next = value.trimmed().toLower().toStdString();
    if (!prompts::IsValidPromptId(next) || next == draft_.prompt_id) {
        return;
    }
    draft_.prompt_id = next;
    emit promptsChanged();
    updateDirtyState();
}

QString SettingsBackend::promptCustom1() const {
    return QString::fromStdString(draft_.prompt_custom_1);
}

void SettingsBackend::setPromptCustom1(const QString &value) {
    const std::string next = value.toStdString();
    if (next == draft_.prompt_custom_1) {
        return;
    }
    draft_.prompt_custom_1 = next;
    emit promptsChanged();
    updateDirtyState();
}

QString SettingsBackend::promptCustom2() const {
    return QString::fromStdString(draft_.prompt_custom_2);
}

void SettingsBackend::setPromptCustom2(const QString &value) {
    const std::string next = value.toStdString();
    if (next == draft_.prompt_custom_2) {
        return;
    }
    draft_.prompt_custom_2 = next;
    emit promptsChanged();
    updateDirtyState();
}

QString SettingsBackend::promptCustom3() const {
    return QString::fromStdString(draft_.prompt_custom_3);
}

void SettingsBackend::setPromptCustom3(const QString &value) {
    const std::string next = value.toStdString();
    if (next == draft_.prompt_custom_3) {
        return;
    }
    draft_.prompt_custom_3 = next;
    emit promptsChanged();
    updateDirtyState();
}

QString SettingsBackend::proxyMode() const {
    return QString::fromStdString(draft_.proxy_mode);
}

void SettingsBackend::setProxyMode(const QString &value) {
    const std::string next = value.trimmed().toLower().toStdString();
    if ((next != "system" && next != "none" && next != "custom") || next == draft_.proxy_mode) {
        return;
    }
    draft_.proxy_mode = next;
    emit networkSettingsChanged();
    emit apiConfigChanged();
    updateDirtyState();
}

QString SettingsBackend::proxyServer() const {
    return QString::fromStdString(draft_.proxy_server);
}

void SettingsBackend::setProxyServer(const QString &value) {
    const std::string next = value.toStdString();
    if (next == draft_.proxy_server) {
        return;
    }
    draft_.proxy_server = next;
    emit networkSettingsChanged();
    updateDirtyState();
}

void SettingsBackend::setDebounceMs(int value) {
    const int clamped = std::clamp(value, 0, 2000);
    if (draft_.debounce_ms == clamped) {
        return;
    }
    draft_.debounce_ms = clamped;
    emit networkSettingsChanged();
    updateDirtyState();
}

void SettingsBackend::setConnectTimeoutMs(int value) {
    const int clamped = std::clamp(value, 200, 30000);
    if (draft_.connect_timeout_ms == clamped) {
        return;
    }
    draft_.connect_timeout_ms = clamped;
    emit networkSettingsChanged();
    updateDirtyState();
}

void SettingsBackend::setRequestTimeoutMs(int value) {
    const int clamped = std::clamp(value, 1000, 120000);
    if (draft_.request_timeout_ms == clamped) {
        return;
    }
    draft_.request_timeout_ms = clamped;
    emit networkSettingsChanged();
    updateDirtyState();
}

void SettingsBackend::setFcitxActiveByDefault(bool value) {
    if (draftActiveByDefault_ == value) {
        return;
    }
    draftActiveByDefault_ = value;
    emit inputSettingsChanged();
    updateDirtyState();
}

void SettingsBackend::updateDirtyState() {
    const bool nextDirty = (NormalizedForComparison(draft_) != loadedConfigNormalized_) ||
                           (draftActiveByDefault_ != loadedActiveByDefault_);
    if (nextDirty != dirty_) {
        dirty_ = nextDirty;
        emit dirtyChanged();
    }
}

void SettingsBackend::rebuildFilteredModels() {
    filteredModels_.clear();
    const QString query = modelFilter_.trimmed();
    for (const QString &id : fetchedModels_) {
        if (query.isEmpty() || id.contains(query, Qt::CaseInsensitive)) {
            filteredModels_.append(id);
        }
    }
}

void SettingsBackend::reloadFromDisk() {
    Config loaded;
    std::string err;
    const ConfigLoadStatus status = LoadConfigStrict(configPath_, &loaded, &err);
    if (status == ConfigLoadStatus::Error) {
        saveStateKind_ = SaveStateKind::LoadError;
        saveErrorDetail_ = QString::fromStdString(err);
        rebuildSaveFeedbackText();
        return;
    }

    loadedConfig_ = loaded;
    loadedConfigNormalized_ = NormalizedForComparison(loadedConfig_);
    draft_ = loaded;
    loadedActiveByDefault_ = ReadFcitxActiveByDefault(fcitxConfigPath_);
    draftActiveByDefault_ = loadedActiveByDefault_;

    saveStateKind_ = (status == ConfigLoadStatus::Loaded) ? SaveStateKind::Reloaded : SaveStateKind::None;
    saveErrorDetail_.clear();
    rebuildSaveFeedbackText();
    emitAllConfigSignals();
    updateDirtyState();
}

bool SettingsBackend::saveAndApply() {
    Config toSave = NormalizedForComparison(draft_);
    if (!toSave.endpoint.empty() &&
        (openai_url::HasControlChars(toSave.endpoint) || !openai_url::IsHttpOrHttpsUrl(toSave.endpoint))) {
        saveStateKind_ = SaveStateKind::ErrorInvalidUrl;
        saveErrorDetail_.clear();
        rebuildSaveFeedbackText();
        return false;
    }
    if (!toSave.endpoint.empty() && !openai_url::IsAllowedEndpointUrl(toSave.endpoint)) {
        saveStateKind_ = SaveStateKind::ErrorInsecureUrl;
        saveErrorDetail_.clear();
        rebuildSaveFeedbackText();
        return false;
    }

    std::string err;
    if (!SaveConfigAtomic(configPath_, toSave, &err)) {
        saveStateKind_ = SaveStateKind::ErrorWrite;
        saveErrorDetail_ = QString::fromStdString(err);
        rebuildSaveFeedbackText();
        return false;
    }

    const bool activeByDefaultChanged = (draftActiveByDefault_ != loadedActiveByDefault_);
    if (activeByDefaultChanged) {
        if (!SetFcitxActiveByDefault(fcitxConfigPath_, draftActiveByDefault_, &err)) {
            saveStateKind_ = SaveStateKind::ErrorWrite;
            saveErrorDetail_ = QString::fromStdString(err);
            rebuildSaveFeedbackText();
            return false;
        }
    }

    loadedConfig_ = toSave;
    loadedConfigNormalized_ = toSave;
    draft_ = toSave;
    loadedActiveByDefault_ = draftActiveByDefault_;
    emitAllConfigSignals();
    updateDirtyState();

    if (!options_.enable_dbus) {
        saveStateKind_ = SaveStateKind::SavedOffline;
        rebuildSaveFeedbackText();
        return true;
    }

    bool reloaded = false;
    if (dbus::BusPtr bus = dbus::OpenUserBus()) {
        if (activeByDefaultChanged) {
            dbus::CallControllerVoid(bus.get(), "ReloadConfig");
        }
        reloaded = dbus::CallArongStudyVoid(bus.get(), "ReloadConfig");
    }
    refreshDbusStatus();
    saveStateKind_ = reloaded ? SaveStateKind::SavedAndReloaded : SaveStateKind::SavedConfigOnly;
    rebuildSaveFeedbackText();
    return true;
}

void SettingsBackend::refreshDbusStatus() {
    fcitxRunning_ = false;
    arongLoaded_ = false;
    currentIm_.clear();

    if (!options_.enable_dbus) {
        dbusStateKind_ = DbusStateKind::Disabled;
        rebuildDbusStatusText();
        return;
    }

    dbus::BusPtr bus = dbus::OpenUserBus();
    if (!bus) {
        dbusStateKind_ = DbusStateKind::NoBus;
        rebuildDbusStatusText();
        return;
    }

    int state = 0;
    std::string im;
    if (dbus::QueryControllerStateAndIm(bus.get(), &state, &im)) {
        fcitxRunning_ = true;
        currentIm_ = QString::fromStdString(im);
    }

    nlohmann::json engineJson;
    if (dbus::QueryArongStudyStatus(bus.get(), &engineJson)) {
        arongLoaded_ = true;
        fcitxRunning_ = true;
        if (currentIm_.isEmpty() && engineJson.contains("im") && engineJson["im"].is_string()) {
            currentIm_ = QString::fromStdString(engineJson["im"].get<std::string>());
        }
    }

    if (!fcitxRunning_) {
        dbusStateKind_ = DbusStateKind::FcitxStopped;
    } else if (arongLoaded_) {
        dbusStateKind_ = DbusStateKind::Loaded;
    } else {
        dbusStateKind_ = DbusStateKind::NotLoaded;
    }
    rebuildDbusStatusText();
}

void SettingsBackend::cancelFetchToken() {
    if (fetchCancel_) {
        fetchCancel_->store(true, std::memory_order_release);
        fetchCancel_.reset();
    }
}

void SettingsBackend::cancelTestToken() {
    if (testCancel_) {
        testCancel_->store(true, std::memory_order_release);
        testCancel_.reset();
    }
}

void SettingsBackend::cancelFetchModels() {
    cancelFetchToken();
    if (fetchingModels_) {
        fetchingModels_ = false;
        fetchOk_ = false;
        fetchStateKind_ = FetchStateKind::Cancelled;
        rebuildFetchStatusText();
        emit modelsChanged();
    }
}

void SettingsBackend::cancelTestConnection() {
    cancelTestToken();
    if (testingConnection_) {
        testingConnection_ = false;
        testOk_ = false;
        testStateKind_ = TestStateKind::Cancelled;
        rebuildTestResultText();
        emit testStateChanged();
    }
}

void SettingsBackend::fetchModels() {
    cancelFetchToken();
    joinFetchThread();
    const Config snapshot = NormalizedForComparison(draft_);
    const std::uint64_t gen = ++fetchGen_;
    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    fetchCancel_ = cancelToken;

    fetchingModels_ = true;
    fetchOk_ = false;
    fetchStateKind_ = FetchStateKind::Running;
    fetchErrorDetail_.clear();
    rebuildFetchStatusText();
    emit modelsChanged();

    QPointer<SettingsBackend> self(this);
    fetchThread_ = std::thread([self, snapshot, gen, cancelToken]() {
        const ModelListResult result =
            FetchModels(snapshot, [cancelToken]() { return cancelToken->load(std::memory_order_acquire); });
        QMetaObject::invokeMethod(
            self,
            [self, gen, result]() {
                if (!self || self->fetchGen_ != gen) {
                    return;
                }
                self->fetchingModels_ = false;
                if (result.cancelled) {
                    self->fetchOk_ = false;
                    self->fetchStateKind_ = FetchStateKind::Cancelled;
                } else if (result.ok) {
                    self->fetchedModels_.clear();
                    self->fetchedModels_.reserve(static_cast<qsizetype>(result.models.size()));
                    for (const std::string &id : result.models) {
                        self->fetchedModels_.append(QString::fromStdString(id));
                    }
                    self->rebuildFilteredModels();
                    self->fetchOk_ = true;
                    self->fetchCount_ = static_cast<int>(result.models.size());
                    self->fetchLatencyMs_ = result.latency_ms;
                    self->fetchStateKind_ = result.models.empty() ? FetchStateKind::Empty : FetchStateKind::Success;
                } else {
                    self->fetchOk_ = false;
                    self->fetchHttpCode_ = result.http_code;
                    self->fetchErrorDetail_ = QString::fromStdString(result.error);
                    self->fetchStateKind_ = FetchStateKind::Error;
                }
                self->rebuildFetchStatusText();
                emit self->modelsChanged();
            },
            Qt::QueuedConnection);
    });
}

void SettingsBackend::testConnection() {
    cancelTestToken();
    joinTestThread();
    const Config snapshot = NormalizedForComparison(draft_);
    if (snapshot.endpoint.empty()) {
        testOk_ = false;
        testStateKind_ = TestStateKind::MissingEndpoint;
        rebuildTestResultText();
        emit testStateChanged();
        return;
    }
    if (snapshot.model.empty()) {
        testOk_ = false;
        testStateKind_ = TestStateKind::MissingModel;
        rebuildTestResultText();
        emit testStateChanged();
        return;
    }

    const std::uint64_t gen = ++testGen_;
    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    testCancel_ = cancelToken;

    testingConnection_ = true;
    testOk_ = false;
    testStateKind_ = TestStateKind::Running;
    testSample_.clear();
    testErrorDetail_.clear();
    rebuildTestResultText();
    emit testStateChanged();

    QPointer<SettingsBackend> self(this);
    testThread_ = std::thread([self, snapshot, gen, cancelToken]() {
        const ApiConnectionResult result =
            TestChatConnection(snapshot, [cancelToken]() { return cancelToken->load(std::memory_order_acquire); });
        QMetaObject::invokeMethod(
            self,
            [self, gen, result]() {
                if (!self || self->testGen_ != gen) {
                    return;
                }
                self->testingConnection_ = false;
                if (result.cancelled) {
                    self->testOk_ = false;
                    self->testStateKind_ = TestStateKind::Cancelled;
                } else if (result.ok) {
                    self->testOk_ = true;
                    self->testHttpCode_ = result.http_code;
                    self->testLatencyMs_ = result.latency_ms;
                    self->testSample_ = QString::fromStdString(result.sample);
                    self->testStateKind_ = TestStateKind::Success;
                } else {
                    self->testOk_ = false;
                    self->testHttpCode_ = result.http_code;
                    self->testLatencyMs_ = result.latency_ms;
                    self->testErrorDetail_ = QString::fromStdString(result.error);
                    self->testStateKind_ = TestStateKind::Error;
                }
                self->rebuildTestResultText();
                emit self->testStateChanged();
            },
            Qt::QueuedConnection);
    });
}

void SettingsBackend::retranslateDynamicText() {
    rebuildDbusStatusText();
    rebuildFetchStatusText();
    rebuildTestResultText();
    rebuildSaveFeedbackText();
    emitAllConfigSignals();
}

void SettingsBackend::rebuildDbusStatusText() {
    switch (dbusStateKind_) {
    case DbusStateKind::Disabled:
        dbusStatusText_ = tr("Offline mode (D-Bus disabled)");
        break;
    case DbusStateKind::NoBus:
        dbusStatusText_ = tr("D-Bus session unavailable");
        break;
    case DbusStateKind::FcitxStopped:
        dbusStatusText_ = tr("Fcitx5 is not running");
        break;
    case DbusStateKind::Loaded:
        dbusStatusText_ = currentIm_.isEmpty() ? tr("Fcitx5 active · Arong Study addon loaded")
                                               : tr("Fcitx5 active (%1) · Addon loaded").arg(currentIm_);
        break;
    case DbusStateKind::NotLoaded:
        dbusStatusText_ = tr("Fcitx5 running · Addon not loaded");
        break;
    }
    emit dbusStatusChanged();
}

void SettingsBackend::rebuildFetchStatusText() {
    switch (fetchStateKind_) {
    case FetchStateKind::Idle:
        fetchStatusText_ = tr("Click Fetch Models to query available models from /models.");
        break;
    case FetchStateKind::Running:
        fetchStatusText_ = tr("Fetching models from /models…");
        break;
    case FetchStateKind::Success:
        fetchStatusText_ = tr("Loaded %Ln models (%1 ms)", "", fetchCount_).arg(QLocale().toString(fetchLatencyMs_));
        break;
    case FetchStateKind::Empty:
        fetchStatusText_ = tr("Endpoint responded (%1 ms) with no models.").arg(QLocale().toString(fetchLatencyMs_));
        break;
    case FetchStateKind::Cancelled:
        fetchStatusText_ = tr("Model fetch cancelled.");
        break;
    case FetchStateKind::Error:
        if (fetchHttpCode_ > 0) {
            fetchStatusText_ = tr("Failed (HTTP %1): %2").arg(fetchHttpCode_).arg(fetchErrorDetail_);
        } else {
            fetchStatusText_ = tr("Failed: %1").arg(fetchErrorDetail_);
        }
        break;
    }
}

void SettingsBackend::rebuildTestResultText() {
    switch (testStateKind_) {
    case TestStateKind::Idle:
        testResultText_.clear();
        break;
    case TestStateKind::Running:
        testResultText_ = tr("Sending test translation request…");
        break;
    case TestStateKind::Success:
        if (testSample_.isEmpty()) {
            testResultText_ = tr("OK · HTTP %1 · %2 ms").arg(testHttpCode_).arg(QLocale().toString(testLatencyMs_));
        } else {
            testResultText_ = tr("OK · HTTP %1 · %2 ms\nSample: %3")
                                  .arg(testHttpCode_)
                                  .arg(QLocale().toString(testLatencyMs_))
                                  .arg(testSample_);
        }
        break;
    case TestStateKind::Cancelled:
        testResultText_ = tr("Connection test cancelled.");
        break;
    case TestStateKind::MissingEndpoint:
        testResultText_ = tr("Enter an endpoint URL before testing.");
        break;
    case TestStateKind::MissingModel:
        testResultText_ = tr("Select or enter a model ID before testing.");
        break;
    case TestStateKind::Error:
        if (testHttpCode_ > 0) {
            testResultText_ = tr("Failed (HTTP %1, %2 ms): %3")
                                  .arg(testHttpCode_)
                                  .arg(QLocale().toString(testLatencyMs_))
                                  .arg(testErrorDetail_);
        } else {
            testResultText_ = tr("Failed: %1").arg(testErrorDetail_);
        }
        break;
    }
}

void SettingsBackend::rebuildSaveFeedbackText() {
    saveFeedbackError_ = false;
    switch (saveStateKind_) {
    case SaveStateKind::None:
        saveFeedbackText_.clear();
        break;
    case SaveStateKind::SavedAndReloaded:
        saveFeedbackText_ = tr("Saved and applied to Fcitx5.");
        break;
    case SaveStateKind::SavedOffline:
        saveFeedbackText_ = tr("Saved to disk.");
        break;
    case SaveStateKind::SavedConfigOnly:
        saveFeedbackText_ = tr("Saved (Fcitx5 reload will apply on next start).");
        break;
    case SaveStateKind::ErrorInvalidUrl:
        saveFeedbackError_ = true;
        saveFeedbackText_ = tr("Invalid Base URL: must start with http:// or https://.");
        break;
    case SaveStateKind::ErrorInsecureUrl:
        saveFeedbackError_ = true;
        saveFeedbackText_ = tr(
            "Public remote endpoints must use https:// (plaintext http:// is allowed only for local/LAN/Tailscale).");
        break;
    case SaveStateKind::ErrorWrite:
        saveFeedbackError_ = true;
        saveFeedbackText_ = tr("Save failed: %1").arg(saveErrorDetail_);
        break;
    case SaveStateKind::Reloaded:
        saveFeedbackText_ = tr("Reloaded from disk.");
        break;
    case SaveStateKind::LoadError:
        saveFeedbackError_ = true;
        saveFeedbackText_ = tr("Could not read config: %1").arg(saveErrorDetail_);
        break;
    }
    emit saveFeedbackChanged();
}

} // namespace arong_study
