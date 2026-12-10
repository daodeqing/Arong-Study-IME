#pragma once

#include "core/cet_dictionary.h"
#include "core/config.h"
#include "core/sentence_state.h"
#include "core/translator.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <dbus_public.h>
#include <fcitx-utils/dbus/objectvtable.h>
#include <fcitx-utils/eventloopinterface.h>
#include <fcitx-utils/handlertable.h>
#include <fcitx-utils/keysym.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontextproperty.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/instance.h>
#include <libime/pinyin/pinyincontext.h>
#include <libime/pinyin/pinyinime.h>

namespace arong_study {

class ArongStudyEngine;

struct ArongStudyState : public fcitx::InputContextProperty {
    struct ClearedSentenceSnapshot {
        std::string buffer;
        std::size_t cursor_bytes = 0;
        std::uint64_t expires_at_us = 0;
    };

    explicit ArongStudyState(ArongStudyEngine *engine);

    libime::PinyinContext pinyin_ctx;
    SentenceState sentence;
    bool english_passthrough = false;
    bool caps_lock_on = false;
    bool caps_lock_known = false;
    bool shift_pressed_clean = false;
    std::uint64_t shift_press_time_us = 0;
    fcitx::KeySym shift_pressed_sym = FcitxKey_None;
    bool double_quote_open = false;
    bool single_quote_open = false;
    std::uint64_t last_translation_revision = 0;
    std::uint64_t expanded_preview_revision = 0;
    std::uint64_t watchdog_request_id = 0;
    std::string transient_notice;
    std::optional<ClearedSentenceSnapshot> last_cleared_sentence;
    std::unique_ptr<fcitx::EventSourceTime> watchdog_timer;
};

class ArongStudyDbusObject : public fcitx::dbus::ObjectVTable<ArongStudyDbusObject> {
public:
    explicit ArongStudyDbusObject(ArongStudyEngine *engine);

    void EmitStateChanged(const std::string &json_payload);

private:
    std::string getStatus();
    void toggleInput();
    void toggleOutputMode();
    void toggleSentenceTranslation();
    void setPromptPreset(const std::string &preset);
    void reloadConfig();

    ArongStudyEngine *engine_;

    FCITX_OBJECT_VTABLE_METHOD(getStatus, "GetStatus", "", "s");
    FCITX_OBJECT_VTABLE_METHOD(toggleInput, "ToggleInput", "", "");
    FCITX_OBJECT_VTABLE_METHOD(toggleOutputMode, "ToggleOutputMode", "", "");
    FCITX_OBJECT_VTABLE_METHOD(toggleSentenceTranslation, "ToggleSentenceTranslation", "", "");
    FCITX_OBJECT_VTABLE_METHOD(setPromptPreset, "SetPromptPreset", "s", "");
    FCITX_OBJECT_VTABLE_METHOD(reloadConfig, "ReloadConfig", "", "");
    FCITX_OBJECT_VTABLE_SIGNAL(stateChanged, "StateChanged", "s")
};

class ArongStudyEngine final : public fcitx::InputMethodEngineV3 {
public:
    explicit ArongStudyEngine(fcitx::Instance *instance);
    ~ArongStudyEngine() override;

    void activate(const fcitx::InputMethodEntry &entry, fcitx::InputContextEvent &event) override;
    void deactivate(const fcitx::InputMethodEntry &entry, fcitx::InputContextEvent &event) override;
    void reset(const fcitx::InputMethodEntry &entry, fcitx::InputContextEvent &event) override;
    void keyEvent(const fcitx::InputMethodEntry &entry, fcitx::KeyEvent &keyEvent) override;
    void invokeActionImpl(const fcitx::InputMethodEntry &entry, fcitx::InvokeActionEvent &event) override;
    void reloadConfig() override;
    void save() override;

    std::string subModeLabelImpl(const fcitx::InputMethodEntry &entry, fcitx::InputContext &ic) override;
    std::string subModeIconImpl(const fcitx::InputMethodEntry &entry, fcitx::InputContext &ic) override;

    libime::PinyinIME *PinyinIme() noexcept {
        return ime_.get();
    }
    const Config &CurrentConfig() const noexcept {
        return config_;
    }
    bool IsSentenceModeActive() const noexcept {
        return config_.sentence_translation && IsUsableApiConfig(config_);
    }

    void SelectCandidate(fcitx::InputContext *ic, std::size_t index);

    // D-Bus controller entry points (always called on Fcitx5 main thread)
    std::string BuildStatusJson();
    void DbusToggleInput();
    void DbusToggleOutputMode();
    void DbusToggleSentenceTranslation();
    void DbusSetPromptPreset(const std::string &preset);
    void DbusReloadConfig();

private:
    struct StatusSnapshot {
        bool active = false;
        std::string im;
        std::string output_mode;
        bool sentence_translation = false;
        std::string translation_state;
        std::string prompt_preset;
        bool prompt_is_custom = false;
        bool cet_gloss = false;
        std::string schema;
        std::string shuangpin_schema;
        bool fuzzy_pinyin = false;
        bool api_configured = false;
        std::string api_provider;
        std::string api_target_host;
        bool api_is_local = true;
        bool startup_active_by_default = false;

        bool operator==(const StatusSnapshot &) const = default;
    };

    void ApplyConfigToIme();
    void LoadUserData();
    void ScheduleUserDataSave();
    void SaveUserData(bool force = false);
    void JoinUserDataSaveThread();
    void RecordLearnedWord();
    void InvalidateActiveTranslations();
    void ApplySentenceAction(fcitx::InputContext *ic, ArongStudyState *state, const SentenceAction &action,
                             bool keep_candidates = false);
    std::string BuildSafeCommitText(const ArongStudyState *state, bool prefer_pinyin_candidate) const;
    void FlushPinyinAndCommitPlain(fcitx::InputContext *ic, ArongStudyState *state, std::string_view trailing = {});
    bool FlushRemainingPinyinToSentence(fcitx::InputContext *ic, ArongStudyState *state);
    void ArmWatchdog(fcitx::InputContext *ic, ArongStudyState *state, std::uint64_t request_id);
    void OnWatchdogTimeout(fcitx::InputContext *ic, std::uint64_t request_id);
    void OnAsyncTranslationResult(fcitx::TrackableObjectReference<fcitx::InputContext> ic_ref,
                                  TranslationResult result);
    void UpdateUi(fcitx::InputContext *ic, ArongStudyState *state, bool keep_candidates = false);
    void ResetAll(fcitx::InputContext *ic, ArongStudyState *state);
    bool HandleRawLettersOnSwitch(fcitx::InputContext *ic, ArongStudyState *state, bool uppercase);
    void TogglePassthroughMode(fcitx::InputContext *ic, ArongStudyState *state, bool show_osd);
    bool ShouldUseChinesePunctuation(const ArongStudyState *state) const noexcept;
    void RefreshStartupLanguageCache(bool force = false);
    StatusSnapshot CollectStatusSnapshot();
    void EmitStatusIfChanged(bool force = false);
    fcitx::InputContext *ResolveTargetInputContext();

    fcitx::Instance *instance_;
    std::shared_ptr<std::atomic<bool>> alive_;
    Config config_;
    std::shared_ptr<CetDictionary> cet_dict_;
    std::unique_ptr<libime::PinyinIME> ime_;
    SentenceTranslator translator_;
    fcitx::FactoryFor<ArongStudyState> factory_;
    std::unique_ptr<ArongStudyDbusObject> dbus_object_;
    std::vector<std::unique_ptr<fcitx::HandlerTableEntry<fcitx::EventHandler>>> event_handlers_;
    std::unique_ptr<fcitx::EventSourceTime> user_data_save_timer_;
    std::thread user_data_save_thread_;
    std::filesystem::path fcitx_config_path_;
    std::filesystem::file_time_type cached_fcitx_cfg_mtime_{};
    bool has_cached_fcitx_cfg_mtime_ = false;
    bool cached_active_by_default_ = false;
    StatusSnapshot last_emitted_snapshot_;
    bool has_emitted_status_ = false;
    bool last_known_active_ = false;
    std::string last_known_im_;
    std::size_t learned_since_save_ = 0;
    std::chrono::steady_clock::time_point last_user_data_save_{};

    FCITX_ADDON_DEPENDENCY_LOADER(dbus, instance_->addonManager());
};

class ArongStudyEngineFactory final : public fcitx::AddonFactory {
public:
    fcitx::AddonInstance *create(fcitx::AddonManager *manager) override {
        return new ArongStudyEngine(manager->instance());
    }
};

} // namespace arong_study
