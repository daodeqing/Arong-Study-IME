#pragma once

#include "core/api_client.h"
#include "core/config.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>

namespace arong_study {

struct AppOptions {
    std::filesystem::path config_root;
    std::filesystem::path state_root;
    bool enable_dbus = true;
};

class SettingsBackend : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(QString configPath READ configPath CONSTANT)

    Q_PROPERTY(bool fcitxRunning READ fcitxRunning NOTIFY dbusStatusChanged)
    Q_PROPERTY(bool arongLoaded READ arongLoaded NOTIFY dbusStatusChanged)
    Q_PROPERTY(QString currentIm READ currentIm NOTIFY dbusStatusChanged)
    Q_PROPERTY(QString dbusStatusText READ dbusStatusText NOTIFY dbusStatusChanged)
    Q_PROPERTY(bool dbusHealthy READ dbusHealthy NOTIFY dbusStatusChanged)

    Q_PROPERTY(QString provider READ provider WRITE setProvider NOTIFY apiConfigChanged)
    Q_PROPERTY(QString endpoint READ endpoint WRITE setEndpoint NOTIFY apiConfigChanged)
    Q_PROPERTY(QString endpointPreview READ endpointPreview NOTIFY apiConfigChanged)
    Q_PROPERTY(QString privacyDisclosureText READ privacyDisclosureText NOTIFY privacyDisclosureChanged)
    Q_PROPERTY(bool proxyBypassActive READ proxyBypassActive NOTIFY apiConfigChanged)
    Q_PROPERTY(QString apiKey READ apiKey WRITE setApiKey NOTIFY apiConfigChanged)
    Q_PROPERTY(bool envApiKeyPresent READ envApiKeyPresent CONSTANT)
    Q_PROPERTY(QString model READ model WRITE setModel NOTIFY apiConfigChanged)

    Q_PROPERTY(QStringList fetchedModels READ fetchedModels NOTIFY modelsChanged)
    Q_PROPERTY(QStringList filteredModels READ filteredModels NOTIFY modelsChanged)
    Q_PROPERTY(QString modelFilter READ modelFilter WRITE setModelFilter NOTIFY modelsChanged)
    Q_PROPERTY(bool fetchingModels READ fetchingModels NOTIFY modelsChanged)
    Q_PROPERTY(QString fetchStatusText READ fetchStatusText NOTIFY modelsChanged)
    Q_PROPERTY(bool fetchOk READ fetchOk NOTIFY modelsChanged)

    Q_PROPERTY(bool testingConnection READ testingConnection NOTIFY testStateChanged)
    Q_PROPERTY(QString testResultText READ testResultText NOTIFY testStateChanged)
    Q_PROPERTY(bool testOk READ testOk NOTIFY testStateChanged)

    Q_PROPERTY(
        bool sentenceTranslation READ sentenceTranslation WRITE setSentenceTranslation NOTIFY inputSettingsChanged)
    Q_PROPERTY(
        bool defaultOutputEnglish READ defaultOutputEnglish WRITE setDefaultOutputEnglish NOTIFY inputSettingsChanged)
    Q_PROPERTY(bool sentenceVocabulary READ sentenceVocabulary WRITE setSentenceVocabulary NOTIFY inputSettingsChanged)
    Q_PROPERTY(bool fuzzyPinyin READ fuzzyPinyin WRITE setFuzzyPinyin NOTIFY inputSettingsChanged)
    Q_PROPERTY(QString schema READ schema WRITE setSchema NOTIFY inputSettingsChanged)
    Q_PROPERTY(QString shuangpinSchema READ shuangpinSchema WRITE setShuangpinSchema NOTIFY inputSettingsChanged)
    Q_PROPERTY(int pageSize READ pageSize WRITE setPageSize NOTIFY inputSettingsChanged)
    Q_PROPERTY(QString punctuationLock READ punctuationLock WRITE setPunctuationLock NOTIFY inputSettingsChanged)

    Q_PROPERTY(QString promptId READ promptId WRITE setPromptId NOTIFY promptsChanged)
    Q_PROPERTY(QString promptCustom1 READ promptCustom1 WRITE setPromptCustom1 NOTIFY promptsChanged)
    Q_PROPERTY(QString promptCustom2 READ promptCustom2 WRITE setPromptCustom2 NOTIFY promptsChanged)
    Q_PROPERTY(QString promptCustom3 READ promptCustom3 WRITE setPromptCustom3 NOTIFY promptsChanged)

    Q_PROPERTY(QString proxyMode READ proxyMode WRITE setProxyMode NOTIFY networkSettingsChanged)
    Q_PROPERTY(QString proxyServer READ proxyServer WRITE setProxyServer NOTIFY networkSettingsChanged)
    Q_PROPERTY(int debounceMs READ debounceMs WRITE setDebounceMs NOTIFY networkSettingsChanged)
    Q_PROPERTY(int connectTimeoutMs READ connectTimeoutMs WRITE setConnectTimeoutMs NOTIFY networkSettingsChanged)
    Q_PROPERTY(int requestTimeoutMs READ requestTimeoutMs WRITE setRequestTimeoutMs NOTIFY networkSettingsChanged)

    Q_PROPERTY(
        bool fcitxActiveByDefault READ fcitxActiveByDefault WRITE setFcitxActiveByDefault NOTIFY inputSettingsChanged)

    Q_PROPERTY(bool dirty READ dirty NOTIFY dirtyChanged)
    Q_PROPERTY(QString saveFeedbackText READ saveFeedbackText NOTIFY saveFeedbackChanged)
    Q_PROPERTY(bool saveFeedbackError READ saveFeedbackError NOTIFY saveFeedbackChanged)

public:
    explicit SettingsBackend(AppOptions options = {}, QObject *parent = nullptr);
    ~SettingsBackend() override;

    QString appVersion() const;
    QString configPath() const;

    bool fcitxRunning() const {
        return fcitxRunning_;
    }
    bool arongLoaded() const {
        return arongLoaded_;
    }
    QString currentIm() const {
        return currentIm_;
    }
    QString dbusStatusText() const {
        return dbusStatusText_;
    }
    bool dbusHealthy() const {
        return fcitxRunning_ && arongLoaded_;
    }

    QString provider() const;
    void setProvider(const QString &value);
    QString endpoint() const;
    void setEndpoint(const QString &value);
    QString endpointPreview() const;
    QString privacyDisclosureText() const;
    bool proxyBypassActive() const;
    QString apiKey() const;
    void setApiKey(const QString &value);
    bool envApiKeyPresent() const {
        return envApiKeyPresent_;
    }
    QString model() const;
    void setModel(const QString &value);

    QStringList fetchedModels() const {
        return fetchedModels_;
    }
    QStringList filteredModels() const {
        return filteredModels_;
    }
    QString modelFilter() const {
        return modelFilter_;
    }
    void setModelFilter(const QString &value);
    bool fetchingModels() const {
        return fetchingModels_;
    }
    QString fetchStatusText() const {
        return fetchStatusText_;
    }
    bool fetchOk() const {
        return fetchOk_;
    }

    bool testingConnection() const {
        return testingConnection_;
    }
    QString testResultText() const {
        return testResultText_;
    }
    bool testOk() const {
        return testOk_;
    }

    bool sentenceTranslation() const {
        return draft_.sentence_translation;
    }
    void setSentenceTranslation(bool value);
    bool defaultOutputEnglish() const {
        return draft_.default_output_english;
    }
    void setDefaultOutputEnglish(bool value);
    bool sentenceVocabulary() const {
        return draft_.sentence_vocabulary;
    }
    void setSentenceVocabulary(bool value);
    bool fuzzyPinyin() const {
        return draft_.fuzzy_pinyin;
    }
    void setFuzzyPinyin(bool value);
    QString schema() const;
    void setSchema(const QString &value);
    QString shuangpinSchema() const;
    void setShuangpinSchema(const QString &value);
    int pageSize() const {
        return draft_.page_size;
    }
    void setPageSize(int value);
    QString punctuationLock() const;
    void setPunctuationLock(const QString &value);

    QString promptId() const;
    void setPromptId(const QString &value);
    QString promptCustom1() const;
    void setPromptCustom1(const QString &value);
    QString promptCustom2() const;
    void setPromptCustom2(const QString &value);
    QString promptCustom3() const;
    void setPromptCustom3(const QString &value);

    QString proxyMode() const;
    void setProxyMode(const QString &value);
    QString proxyServer() const;
    void setProxyServer(const QString &value);
    int debounceMs() const {
        return draft_.debounce_ms;
    }
    void setDebounceMs(int value);
    int connectTimeoutMs() const {
        return draft_.connect_timeout_ms;
    }
    void setConnectTimeoutMs(int value);
    int requestTimeoutMs() const {
        return draft_.request_timeout_ms;
    }
    void setRequestTimeoutMs(int value);

    bool fcitxActiveByDefault() const {
        return draftActiveByDefault_;
    }
    void setFcitxActiveByDefault(bool value);

    bool dirty() const {
        return dirty_;
    }
    QString saveFeedbackText() const {
        return saveFeedbackText_;
    }
    bool saveFeedbackError() const {
        return saveFeedbackError_;
    }

    Q_INVOKABLE void selectProvider(const QString &providerId);
    Q_INVOKABLE void onEndpointEdited(const QString &value);
    Q_INVOKABLE void selectModel(const QString &modelId);
    Q_INVOKABLE void reloadFromDisk();
    Q_INVOKABLE bool saveAndApply();
    Q_INVOKABLE void refreshDbusStatus();
    Q_INVOKABLE void fetchModels();
    Q_INVOKABLE void cancelFetchModels();
    Q_INVOKABLE void testConnection();
    Q_INVOKABLE void cancelTestConnection();
    Q_INVOKABLE void retranslateDynamicText();

    // Accessors for unit tests
    Config currentDraft() const {
        return draft_;
    }
    std::filesystem::path resolvedConfigPath() const {
        return configPath_;
    }
    std::filesystem::path resolvedFcitxConfigPath() const {
        return fcitxConfigPath_;
    }

signals:
    void dbusStatusChanged();
    void configFieldsChanged();
    void apiConfigChanged();
    void privacyDisclosureChanged();
    void inputSettingsChanged();
    void promptsChanged();
    void networkSettingsChanged();
    void modelsChanged();
    void testStateChanged();
    void dirtyChanged();
    void saveFeedbackChanged();

private:
    enum class DbusStateKind { Disabled, NoBus, FcitxStopped, Loaded, NotLoaded };
    enum class FetchStateKind { Idle, Running, Success, Empty, Cancelled, Error };
    enum class TestStateKind { Idle, Running, Success, Cancelled, MissingEndpoint, MissingModel, Error };
    enum class SaveStateKind {
        None,
        SavedAndReloaded,
        SavedOffline,
        SavedConfigOnly,
        ErrorInvalidUrl,
        ErrorInsecureUrl,
        ErrorWrite,
        Reloaded,
        LoadError,
    };

    void emitAllConfigSignals();
    void updateDirtyState();
    void rebuildFilteredModels();
    void rebuildDbusStatusText();
    void rebuildFetchStatusText();
    void rebuildTestResultText();
    void rebuildSaveFeedbackText();
    void cancelFetchToken();
    void cancelTestToken();
    void joinFetchThread();
    void joinTestThread();

    AppOptions options_;
    std::filesystem::path configPath_;
    std::filesystem::path fcitxConfigPath_;

    Config loadedConfig_;
    Config loadedConfigNormalized_;
    Config draft_;
    bool loadedActiveByDefault_ = false;
    bool draftActiveByDefault_ = false;
    bool dirty_ = false;
    bool envApiKeyPresent_ = false;

    bool fcitxRunning_ = false;
    bool arongLoaded_ = false;
    QString currentIm_;
    DbusStateKind dbusStateKind_ = DbusStateKind::Disabled;
    QString dbusStatusText_;

    QStringList fetchedModels_;
    QStringList filteredModels_;
    QString modelFilter_;
    bool fetchingModels_ = false;
    bool fetchOk_ = false;
    FetchStateKind fetchStateKind_ = FetchStateKind::Idle;
    int fetchCount_ = 0;
    long long fetchLatencyMs_ = 0;
    long fetchHttpCode_ = 0;
    QString fetchErrorDetail_;
    QString fetchStatusText_;

    bool testingConnection_ = false;
    bool testOk_ = false;
    TestStateKind testStateKind_ = TestStateKind::Idle;
    long testHttpCode_ = 0;
    long long testLatencyMs_ = 0;
    QString testSample_;
    QString testErrorDetail_;
    QString testResultText_;

    SaveStateKind saveStateKind_ = SaveStateKind::None;
    QString saveErrorDetail_;
    QString saveFeedbackText_;
    bool saveFeedbackError_ = false;

    std::uint64_t fetchGen_ = 0;
    std::uint64_t testGen_ = 0;
    std::shared_ptr<std::atomic<bool>> fetchCancel_;
    std::shared_ptr<std::atomic<bool>> testCancel_;
    std::thread fetchThread_;
    std::thread testThread_;
};

} // namespace arong_study
