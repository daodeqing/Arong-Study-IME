#pragma once

#include "core/api_client.h"
#include "core/config.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <QMainWindow>
#include <QString>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QPushButton;

namespace arong_study {

struct AppOptions {
    std::filesystem::path config_root;
    std::filesystem::path state_root;
    bool enable_dbus = true;
};

class SettingsWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit SettingsWindow(AppOptions options = {}, QWidget *parent = nullptr);
    ~SettingsWindow() override;

    SettingsWindow(const SettingsWindow &) = delete;
    SettingsWindow &operator=(const SettingsWindow &) = delete;

    Config BuildConfigFromForm() const;
    const std::filesystem::path &ConfigPath() const noexcept {
        return configPath_;
    }

    // Programmatic triggers for tests & keyboard shortcuts
    void ReloadFromDisk();
    bool SaveAndApply();
    void StartFetchModels();
    void StartConnectionTest();
    void CancelActiveWorker();

    bool IsWorkerBusy() const noexcept {
        return activeTask_ != TaskKind::None;
    }

private slots:
    void OnProviderChanged(int index);
    void OnEndpointTextEdited(const QString &text);
    void OnToggleKeyVisibility();
    void OnModelFilterChanged(const QString &text);
    void OnModelItemActivated(QListWidgetItem *item);
    void OnSchemaChanged(int index);
    void OnProxyModeChanged(int index);
    void OnMarkDirty();

private:
    enum class TaskKind {
        None,
        FetchModels,
        TestConnection,
    };

    void SetupUi();
    void ApplyConfigToForm(const Config &cfg);
    void UpdateEndpointPreview();
    void UpdateModelListFilter();
    void UpdateSchemaControls();
    void UpdateProxyControls();
    void UpdateBusyUi();
    void UpdateDirtyUi();
    void RefreshDbusStatus();
    void HandleFetchModelsFinished(std::uint64_t requestId, const ModelListResult &result);
    void HandleConnectionTestFinished(std::uint64_t requestId, const ApiConnectionResult &result);
    bool NotifyFcitxReload(std::string *detailOut) const;

    AppOptions options_;
    std::filesystem::path configPath_;
    Config loadedConfig_;
    bool dirty_ = false;
    bool loadingForm_ = false;
    bool apiKeyVisible_ = false;

    TaskKind activeTask_ = TaskKind::None;
    std::uint64_t activeRequestId_ = 0;
    std::shared_ptr<std::atomic<bool>> cancelFlag_;
    std::thread workerThread_;
    std::vector<std::string> fetchedModels_;

    // Top status header
    QLabel *dbusStatusLabel_ = nullptr;
    QPushButton *refreshStatusButton_ = nullptr;

    // API & model selection card
    QComboBox *providerCombo_ = nullptr;
    QLineEdit *endpointEdit_ = nullptr;
    QLabel *endpointPreviewLabel_ = nullptr;
    QLineEdit *apiKeyEdit_ = nullptr;
    QPushButton *toggleKeyButton_ = nullptr;
    QLabel *envKeyHintLabel_ = nullptr;
    QComboBox *modelCombo_ = nullptr;
    QPushButton *fetchModelsButton_ = nullptr;
    QLabel *fetchStatusLabel_ = nullptr;
    QLineEdit *modelFilterEdit_ = nullptr;
    QListWidget *modelListWidget_ = nullptr;
    QPushButton *testConnectionButton_ = nullptr;
    QPlainTextEdit *testResultView_ = nullptr;

    // Input & network preferences card
    QCheckBox *sentenceTranslationCheck_ = nullptr;
    QCheckBox *defaultEnglishCheck_ = nullptr;
    QCheckBox *cetVocabularyCheck_ = nullptr;
    QCheckBox *fuzzyPinyinCheck_ = nullptr;
    QComboBox *promptPresetCombo_ = nullptr;
    QComboBox *schemaCombo_ = nullptr;
    QComboBox *shuangpinLayoutCombo_ = nullptr;
    QComboBox *proxyModeCombo_ = nullptr;
    QLineEdit *proxyServerEdit_ = nullptr;

    // Footer action bar
    QLabel *configPathLabel_ = nullptr;
    QLabel *saveStatusLabel_ = nullptr;
    QPushButton *reloadButton_ = nullptr;
    QPushButton *saveButton_ = nullptr;
};

} // namespace arong_study
