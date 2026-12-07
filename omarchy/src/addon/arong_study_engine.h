#pragma once

#include "core/cet_dictionary.h"
#include "core/config.h"
#include "core/sentence_state.h"
#include "core/translator.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <dbus_public.h>
#include <fcitx-utils/dbus/objectvtable.h>
#include <fcitx-utils/eventloopinterface.h>
#include <fcitx-utils/handlertable.h>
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
    explicit ArongStudyState(ArongStudyEngine *engine);

    libime::PinyinContext pinyin_ctx;
    SentenceState sentence;
    bool english_passthrough = false;
    bool shift_pressed_clean = false;
    std::uint64_t last_translation_revision = 0;
    std::uint64_t expanded_preview_revision = 0;
    std::uint64_t watchdog_request_id = 0;
    std::string transient_notice;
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
    void reloadConfig() override;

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
    void ApplyConfigToIme();
    void InvalidateActiveTranslations();
    void ApplySentenceAction(fcitx::InputContext *ic, ArongStudyState *state, const SentenceAction &action,
                             bool keep_candidates = false);
    void MaybeScheduleSpeculativePreview(fcitx::InputContext *ic, ArongStudyState *state);
    bool FlushRemainingPinyinToSentence(fcitx::InputContext *ic, ArongStudyState *state);
    void ArmWatchdog(fcitx::InputContext *ic, ArongStudyState *state, std::uint64_t request_id);
    void OnWatchdogTimeout(fcitx::InputContext *ic, std::uint64_t request_id);
    void OnAsyncTranslationResult(fcitx::TrackableObjectReference<fcitx::InputContext> ic_ref,
                                  TranslationResult result);
    void UpdateUi(fcitx::InputContext *ic, ArongStudyState *state, bool keep_candidates = false);
    void ResetAll(fcitx::InputContext *ic, ArongStudyState *state);
    bool ShouldUseChinesePunctuation(const ArongStudyState *state) const noexcept;
    void EmitStatusIfChanged(bool force = false);
    fcitx::InputContext *ResolveTargetInputContext();

    fcitx::Instance *instance_;
    std::shared_ptr<std::atomic<bool>> alive_;
    Config config_;
    CetDictionary cet_dict_;
    std::unique_ptr<libime::PinyinIME> ime_;
    SentenceTranslator translator_;
    fcitx::FactoryFor<ArongStudyState> factory_;
    std::unique_ptr<ArongStudyDbusObject> dbus_object_;
    std::vector<std::unique_ptr<fcitx::HandlerTableEntry<fcitx::EventHandler>>> event_handlers_;
    std::string last_emitted_status_;
    bool last_known_active_ = false;
    std::string last_known_im_;

    FCITX_ADDON_DEPENDENCY_LOADER(dbus, instance_->addonManager());
};

class ArongStudyEngineFactory final : public fcitx::AddonFactory {
public:
    fcitx::AddonInstance *create(fcitx::AddonManager *manager) override {
        return new ArongStudyEngine(manager->instance());
    }
};

} // namespace arong_study
