#include "addon/arong_study_engine.h"

#include "core/prompt_presets.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <exception>
#include <filesystem>
#include <istream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcitx-utils/capabilityflags.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/fdstreambuf.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/keysym.h>
#include <fcitx-utils/log.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/textformatflags.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/text.h>
#include <fcitx/userinterface.h>
#include <libime/core/languagemodel.h>
#include <libime/core/userlanguagemodel.h>
#include <libime/pinyin/pinyindictionary.h>
#include <libime/pinyin/pinyinencoder.h>
#include <libime/pinyin/shuangpinprofile.h>
#include <nlohmann/json.hpp>

namespace arong_study {
namespace {

constexpr const char *kDbusPath = "/org/fcitx/Fcitx5/ArongStudy";
constexpr const char *kDbusInterface = "org.fcitx.Fcitx5.ArongStudy1";
constexpr const char *kInputMethodName = "arongstudy";

class ArongCandidateWord final : public fcitx::CandidateWord {
public:
    ArongCandidateWord(ArongStudyEngine *engine, std::size_t index, fcitx::Text text)
        : fcitx::CandidateWord(std::move(text)), engine_(engine), index_(index) {}

    void select(fcitx::InputContext *ic) const override {
        if (engine_ != nullptr && ic != nullptr) {
            engine_->SelectCandidate(ic, index_);
        }
    }

private:
    ArongStudyEngine *engine_;
    std::size_t index_;
};

libime::ShuangpinBuiltinProfile ResolveShuangpinProfile(std::string_view name) {
    // Verified against libime/pinyin/shuangpinprofile.h:
    // valid values are Ziranma, MS, Ziguang, ABC, Zhongwenzhixing, PinyinJiajia, Xiaohe, GB.
    // "sogou" maps to Ziranma (identical layout in libime).
    if (name == "ziranma" || name == "sogou") {
        return libime::ShuangpinBuiltinProfile::Ziranma;
    }
    if (name == "microsoft" || name == "ms") {
        return libime::ShuangpinBuiltinProfile::MS;
    }
    if (name == "ziguang") {
        return libime::ShuangpinBuiltinProfile::Ziguang;
    }
    if (name == "zhinengabc" || name == "abc") {
        return libime::ShuangpinBuiltinProfile::ABC;
    }
    if (name == "zhongwenzhixing") {
        return libime::ShuangpinBuiltinProfile::Zhongwenzhixing;
    }
    if (name == "pinyinjiajia" || name == "jiajia") {
        return libime::ShuangpinBuiltinProfile::PinyinJiajia;
    }
    if (name == "guobiao" || name == "gb") {
        return libime::ShuangpinBuiltinProfile::GB;
    }
    return libime::ShuangpinBuiltinProfile::Xiaohe;
}

std::string_view MapPunctuation(fcitx::KeySym sym, bool chinese_punctuation) {
    switch (sym) {
    case FcitxKey_comma:
        return chinese_punctuation ? "，" : ",";
    case FcitxKey_period:
        return chinese_punctuation ? "。" : ".";
    case FcitxKey_question:
        return chinese_punctuation ? "？" : "?";
    case FcitxKey_exclam:
        return chinese_punctuation ? "！" : "!";
    case FcitxKey_semicolon:
        return chinese_punctuation ? "；" : ";";
    case FcitxKey_colon:
        return chinese_punctuation ? "：" : ":";
    case FcitxKey_parenleft:
        return chinese_punctuation ? "（" : "(";
    case FcitxKey_parenright:
        return chinese_punctuation ? "）" : ")";
    case FcitxKey_less:
        return chinese_punctuation ? "《" : "<";
    case FcitxKey_greater:
        return chinese_punctuation ? "》" : ">";
    case FcitxKey_backslash:
        return chinese_punctuation ? "、" : "\\";
    default:
        return {};
    }
}

bool IsDigitKey(fcitx::KeySym sym, int &digit_out) {
    if (sym >= FcitxKey_1 && sym <= FcitxKey_9) {
        digit_out = static_cast<int>(sym - FcitxKey_1);
        return true;
    }
    return false;
}

bool IsShiftKey(fcitx::KeySym sym) {
    return sym == FcitxKey_Shift_L || sym == FcitxKey_Shift_R;
}

std::string PreviewLine(std::string_view text, std::size_t max_codepoints) {
    std::size_t end = 0;
    while (end < text.size() && max_codepoints != 0) {
        ++end;
        while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) {
            ++end;
        }
        --max_codepoints;
    }
    std::string line(text.substr(0, end));
    for (char &ch : line) {
        if (ch == '\r' || ch == '\n' || ch == '\t') {
            ch = ' ';
        }
    }
    if (end < text.size()) {
        line += "…";
    }
    return line;
}

std::size_t CountPinyinSyllables(std::string_view preedit) noexcept {
    std::size_t count = 0;
    bool in_token = false;
    for (const char ch : preedit) {
        const bool sep = ch == ' ' || ch == '\'' || ch == '\t';
        if (!sep && !in_token) {
            ++count;
            in_token = true;
        } else if (sep) {
            in_token = false;
        }
    }
    return count;
}

} // namespace

ArongStudyState::ArongStudyState(ArongStudyEngine *engine)
    : pinyin_ctx(engine->PinyinIme()),
      sentence(engine->IsSentenceModeActive(), engine->CurrentConfig().default_output_english) {
    pinyin_ctx.setMaxSentenceLength(35);
    pinyin_ctx.setUseShuangpin(engine->CurrentConfig().schema == "shuangpin");
}

ArongStudyDbusObject::ArongStudyDbusObject(ArongStudyEngine *engine) : engine_(engine) {}

void ArongStudyDbusObject::EmitStateChanged(const std::string &json_payload) {
    if (isRegistered()) {
        stateChanged(json_payload);
    }
}

std::string ArongStudyDbusObject::getStatus() {
    return engine_ != nullptr ? engine_->BuildStatusJson() : std::string("{}");
}

void ArongStudyDbusObject::toggleInput() {
    if (engine_ != nullptr) {
        engine_->DbusToggleInput();
    }
}

void ArongStudyDbusObject::toggleOutputMode() {
    if (engine_ != nullptr) {
        engine_->DbusToggleOutputMode();
    }
}

void ArongStudyDbusObject::toggleSentenceTranslation() {
    if (engine_ != nullptr) {
        engine_->DbusToggleSentenceTranslation();
    }
}

void ArongStudyDbusObject::setPromptPreset(const std::string &preset) {
    if (engine_ != nullptr) {
        engine_->DbusSetPromptPreset(preset);
    }
}

void ArongStudyDbusObject::reloadConfig() {
    if (engine_ != nullptr) {
        engine_->DbusReloadConfig();
    }
}

ArongStudyEngine::ArongStudyEngine(fcitx::Instance *instance)
    : instance_(instance), alive_(std::make_shared<std::atomic<bool>>(true)),
      factory_([this](fcitx::InputContext &) { return new ArongStudyState(this); }) {
    // 1. Load user configuration & zero-copy mmap CET-4/6 binary dictionary
    config_ = LoadConfig(DefaultConfigPath());
    std::string cet_err;
    if (config_.sentence_vocabulary && !cet_dict_.Open(DefaultCetDictPath(), &cet_err)) {
        FCITX_WARN() << "ArongStudy: CET dictionary unavailable (" << cet_err << "); vocabulary glosses disabled.";
    }

    // 2. Initialize LibIME Pinyin engine safely via DefaultLanguageModelResolver + StandardPaths
    std::shared_ptr<const libime::StaticLanguageModelFile> lm_file;
    try {
        lm_file = libime::DefaultLanguageModelResolver::instance().languageModelFileForLanguage("zh_CN");
    } catch (const std::exception &e) {
        FCITX_WARN() << "ArongStudy: failed to load zh_CN language model: " << e.what();
    }

    ime_ = std::make_unique<libime::PinyinIME>(std::make_unique<libime::PinyinDictionary>(),
                                               std::make_unique<libime::UserLanguageModel>(std::move(lm_file)));

    try {
        const auto &standard_paths = fcitx::StandardPaths::global();
        auto sys_dict = standard_paths.open(fcitx::StandardPathsType::Data, "libime/sc.dict");
        if (sys_dict.isValid()) {
            fcitx::IFDStreamBuf buf(sys_dict.fd());
            std::istream in(&buf);
            ime_->dict()->load(libime::PinyinDictionary::SystemDict, in, libime::PinyinDictFormat::Binary);
        } else {
            ime_->dict()->load(libime::PinyinDictionary::SystemDict, LIBIME_INSTALL_PKGDATADIR "/sc.dict",
                               libime::PinyinDictFormat::Binary);
        }
    } catch (const std::exception &e) {
        FCITX_WARN() << "ArongStudy: failed to load libime sc.dict: " << e.what();
    }

    {
        std::error_code dict_ec;
        const auto extra_dict = DefaultDevSpokenDictPath();
        if (std::filesystem::is_regular_file(extra_dict, dict_ec)) {
            try {
                ime_->dict()->addEmptyDict();
                const std::size_t extra_idx = ime_->dict()->dictSize() - 1;
                ime_->dict()->load(extra_idx, extra_dict.string().c_str(), libime::PinyinDictFormat::Binary);
            } catch (const std::exception &e) {
                FCITX_WARN() << "ArongStudy: failed to load supplementary dict " << extra_dict.string() << ": "
                             << e.what();
            }
        }
    }

    // 3. Register per-IC isolated state factory before applying config to existing ICs
    instance_->inputContextManager().registerProperty("arongStudyState", &factory_);

    ApplyConfigToIme();

    // 4. Start bounded background translator worker
    translator_.SetCetDictionary(cet_dict_.IsLoaded() ? &cet_dict_ : nullptr);
    translator_.UpdateConfig(config_);
    translator_.Start();

    // 5. Register event-driven D-Bus ObjectVTable (optional dependency: dbus)
    if (auto *dbus_addon = dbus()) {
        if (auto *bus = dbus_addon->call<fcitx::IDBusModule::bus>()) {
            dbus_object_ = std::make_unique<ArongStudyDbusObject>(this);
            if (!bus->addObjectVTable(kDbusPath, kDbusInterface, *dbus_object_)) {
                FCITX_WARN() << "ArongStudy: failed to register D-Bus object at " << kDbusPath;
                dbus_object_.reset();
            }
        }
    }

    // 6. Watch IM switches & focus events for zero-polling bar updates & safe auto-commit cancel
    event_handlers_.emplace_back(instance_->watchEvent(fcitx::EventType::InputContextSwitchInputMethod,
                                                       fcitx::EventWatcherPhase::Default, [this](fcitx::Event &event) {
                                                           auto &ic_event =
                                                               static_cast<fcitx::InputContextEvent &>(event);
                                                           if (auto *ic = ic_event.inputContext()) {
                                                               last_known_im_ = instance_->inputMethod(ic);
                                                               last_known_active_ =
                                                                   (last_known_im_ == kInputMethodName);
                                                           }
                                                           EmitStatusIfChanged();
                                                       }));

    event_handlers_.emplace_back(instance_->watchEvent(
        fcitx::EventType::InputContextFocusIn, fcitx::EventWatcherPhase::Default, [this](fcitx::Event &event) {
            auto &ic_event = static_cast<fcitx::InputContextEvent &>(event);
            if (auto *ic = ic_event.inputContext()) {
                last_known_im_ = instance_->inputMethod(ic);
                last_known_active_ = (last_known_im_ == kInputMethodName);
                if (last_known_active_ && IsSentenceModeActive()) {
                    if (auto *state = ic->propertyFor(&factory_); state != nullptr && state->sentence.HasSentence() &&
                                                                  state->sentence.IsEnglishOutput() &&
                                                                  state->sentence.Phase() == TranslationPhase::Idle) {
                        const auto act = state->sentence.InvalidateTranslation(true);
                        ApplySentenceAction(ic, state, act);
                    }
                }
            }
            EmitStatusIfChanged();
        }));

    event_handlers_.emplace_back(instance_->watchEvent(
        fcitx::EventType::InputContextFocusOut, fcitx::EventWatcherPhase::Default, [this](fcitx::Event &event) {
            translator_.CancelSpeculative();
            auto &ic_event = static_cast<fcitx::InputContextEvent &>(event);
            if (auto *ic = ic_event.inputContext()) {
                auto *state = ic->propertyFor(&factory_);
                if (state != nullptr && state->sentence.HasSentence()) {
                    const auto cancel_act = state->sentence.DismissTranslation();
                    ApplySentenceAction(ic, state, cancel_act);
                }
            }
            // Deliberately retain last_known_active_/last_known_im_ across transient panel focus loss
            // to prevent Wayland bar-click cn -> en -> cn flicker.
        }));

    EmitStatusIfChanged(true);
}

ArongStudyEngine::~ArongStudyEngine() {
    alive_->store(false, std::memory_order_release);
    event_handlers_.clear();
    if (dbus_object_) {
        dbus_object_->releaseSlot();
        dbus_object_.reset();
    }
    translator_.Stop();
}

void ArongStudyEngine::ApplyConfigToIme() {
    if (!ime_) {
        return;
    }
    ime_->setNBest(2);
    ime_->setBeamSize(20);
    ime_->setFrameSize(12);
    ime_->setPreeditMode(libime::PinyinPreeditMode::Pinyin);

    if (config_.fuzzy_pinyin) {
        ime_->setFuzzyFlags(libime::PinyinFuzzyFlags{
            libime::PinyinFuzzyFlag::CommonTypo,
            libime::PinyinFuzzyFlag::Inner,
            libime::PinyinFuzzyFlag::Z_ZH,
            libime::PinyinFuzzyFlag::C_CH,
            libime::PinyinFuzzyFlag::S_SH,
            libime::PinyinFuzzyFlag::L_N,
            libime::PinyinFuzzyFlag::AN_ANG,
            libime::PinyinFuzzyFlag::EN_ENG,
            libime::PinyinFuzzyFlag::IN_ING,
        });
    } else {
        ime_->setFuzzyFlags(libime::PinyinFuzzyFlag::None);
    }

    if (config_.schema == "shuangpin") {
        ime_->setShuangpinProfile(
            std::make_shared<libime::ShuangpinProfile>(ResolveShuangpinProfile(config_.shuangpin_schema)));
    } else {
        ime_->setShuangpinProfile(nullptr);
    }

    const bool active_sentence = IsSentenceModeActive();
    instance_->inputContextManager().foreach ([this, active_sentence](fcitx::InputContext *ic) {
        if (auto *state = ic->propertyFor(&factory_)) {
            state->pinyin_ctx.setUseShuangpin(config_.schema == "shuangpin");
            const bool disabling_sentence = state->sentence.SentenceModeEnabled() && !active_sentence;
            if (disabling_sentence && state->sentence.HasSentence()) {
                const std::string pending_cn = state->sentence.Buffer();
                state->watchdog_timer.reset();
                const auto reset_act = state->sentence.Reset();
                if (reset_act.cancel_translation) {
                    if (state->last_translation_revision != 0) {
                        translator_.Cancel(state->last_translation_revision);
                    }
                }
                state->sentence.SetSentenceModeEnabled(false);
                ic->commitString(pending_cn);
                UpdateUi(ic, state);
            } else {
                state->sentence.SetSentenceModeEnabled(active_sentence);
            }
        }
        return true;
    });
}

void ArongStudyEngine::InvalidateActiveTranslations() {
    fcitx::InputContext *focused_ic = instance_->lastFocusedInputContext();
    translator_.Cancel();

    // First invalidate all non-focused contexts into clean Idle state without queuing competing
    // translator jobs (since translator_ owns a single pending slot).
    instance_->inputContextManager().foreach ([this, focused_ic](fcitx::InputContext *ic) {
        if (ic == focused_ic) {
            return true;
        }
        if (auto *state = ic->propertyFor(&factory_)) {
            if (state->sentence.HasSentence()) {
                const auto act = state->sentence.InvalidateTranslation(false);
                if (act.cancel_watchdog) {
                    state->watchdog_timer.reset();
                }
                UpdateUi(ic, state);
            }
        }
        return true;
    });

    // Only schedule a fresh translation request for the currently focused context.
    if (focused_ic != nullptr) {
        if (auto *state = focused_ic->propertyFor(&factory_); state != nullptr && state->sentence.HasSentence()) {
            const auto act = state->sentence.InvalidateTranslation(true);
            ApplySentenceAction(focused_ic, state, act);
        }
    }
}

void ArongStudyEngine::reloadConfig() {
    DbusReloadConfig();
}

void ArongStudyEngine::activate(const fcitx::InputMethodEntry & /*entry*/, fcitx::InputContextEvent &event) {
    last_known_im_ = kInputMethodName;
    last_known_active_ = true;
    if (auto *ic = event.inputContext()) {
        if (auto *state = ic->propertyFor(&factory_)) {
            state->sentence.SetSentenceModeEnabled(IsSentenceModeActive());
            state->pinyin_ctx.setUseShuangpin(config_.schema == "shuangpin");
            state->shift_pressed_clean = false;
        }
    }
    EmitStatusIfChanged();
}

void ArongStudyEngine::deactivate(const fcitx::InputMethodEntry &entry, fcitx::InputContextEvent &event) {
    reset(entry, event);
    if (auto *ic = event.inputContext()) {
        last_known_im_ = instance_->inputMethod(ic);
        last_known_active_ = (last_known_im_ == kInputMethodName);
    } else {
        last_known_active_ = false;
    }
    EmitStatusIfChanged();
}

void ArongStudyEngine::reset(const fcitx::InputMethodEntry & /*entry*/, fcitx::InputContextEvent &event) {
    if (auto *ic = event.inputContext()) {
        if (auto *state = ic->propertyFor(&factory_)) {
            ResetAll(ic, state);
        }
    }
}

void ArongStudyEngine::ResetAll(fcitx::InputContext *ic, ArongStudyState *state) {
    state->pinyin_ctx.clear();
    state->transient_notice.clear();
    state->shift_pressed_clean = false;
    state->watchdog_timer.reset();
    const auto act = state->sentence.Reset();
    translator_.CancelSpeculative();
    if (act.cancel_translation && state->last_translation_revision != 0) {
        translator_.Cancel(state->last_translation_revision);
    }
    ic->inputPanel().reset();
    ic->updatePreedit();
    ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
    EmitStatusIfChanged();
}

bool ArongStudyEngine::ShouldUseChinesePunctuation(const ArongStudyState *state) const noexcept {
    if (config_.punctuation_lock == "chinese") {
        return true;
    }
    if (config_.punctuation_lock == "english") {
        return false;
    }
    if (state == nullptr) {
        return true;
    }
    if (IsSentenceModeActive()) {
        // In sentence translation mode, Shift toggles English/Chinese output AND punctuation.
        return !state->sentence.IsEnglishOutput();
    }
    return !state->english_passthrough;
}

void ArongStudyEngine::ArmWatchdog(fcitx::InputContext *ic, ArongStudyState *state, std::uint64_t request_id) {
    state->watchdog_timer.reset();
    const uint64_t deadline_us = fcitx::now(CLOCK_MONOTONIC) + SentenceState::kAutoCommitWaitMs * 1000ULL;
    state->watchdog_request_id = request_id;
    auto ic_ref = ic->watch();
    auto alive = alive_;

    state->watchdog_timer = instance_->eventLoop().addTimeEvent(
        CLOCK_MONOTONIC, deadline_us, 100000ULL,
        [this, alive = std::move(alive), ic_ref = std::move(ic_ref), request_id](fcitx::EventSourceTime *, uint64_t) {
            if (!alive->load(std::memory_order_acquire)) {
                return false;
            }
            if (auto *target = ic_ref.get()) {
                OnWatchdogTimeout(target, request_id);
            }
            return true;
        });
    if (state->watchdog_timer) {
        state->watchdog_timer->setOneShot();
    }
}

void ArongStudyEngine::OnWatchdogTimeout(fcitx::InputContext *ic, std::uint64_t request_id) {
    auto *state = ic->propertyFor(&factory_);
    if (state == nullptr) {
        return;
    }
    state->watchdog_timer.reset();
    ApplySentenceAction(ic, state, state->sentence.OnWatchdogTimeout(request_id));
}

void ArongStudyEngine::OnAsyncTranslationResult(fcitx::TrackableObjectReference<fcitx::InputContext> ic_ref,
                                                TranslationResult result) {
    auto *ic = ic_ref.get();
    if (ic == nullptr) {
        return;
    }
    auto *state = ic->propertyFor(&factory_);
    if (state == nullptr) {
        return;
    }
    if (!ic->hasFocus() || ic->capabilityFlags().testAny(fcitx::CapabilityFlag::PasswordOrSensitive)) {
        const auto cancel_act = state->sentence.DismissTranslation();
        ApplySentenceAction(ic, state, cancel_act);
        return;
    }

    if (state->sentence.Revision() != result.revision || state->sentence.Buffer() != result.source) {
        return;
    }
    if (state->watchdog_timer && fcitx::now(CLOCK_MONOTONIC) >= state->watchdog_timer->time()) {
        OnWatchdogTimeout(ic, state->watchdog_request_id);
        return;
    }
    const auto action = state->sentence.OnTranslationResult(
        result.revision, result.source, result.phase, std::move(result.translation), std::move(result.vocabulary));
    ApplySentenceAction(ic, state, action, true);
}

void ArongStudyEngine::ApplySentenceAction(fcitx::InputContext *ic, ArongStudyState *state,
                                           const SentenceAction &action, bool keep_candidates) {
    if (action.cancel_watchdog) {
        state->watchdog_timer.reset();
    }
    if (action.cancel_translation && state->last_translation_revision != 0) {
        translator_.Cancel(state->last_translation_revision);
    }
    if (!action.restore_pinyin.empty()) {
        state->pinyin_ctx.type(action.restore_pinyin);
    }
    if (!action.notice.empty()) {
        state->transient_notice = action.notice;
    } else if (action.commit_now || action.request_translation) {
        state->transient_notice.clear();
    }

    if (action.commit_now && !action.commit_text.empty()) {
        state->pinyin_ctx.clear();
        ic->inputPanel().reset();
        ic->updatePreedit();
        ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
        ic->commitString(action.commit_text);
        EmitStatusIfChanged();
        return;
    }

    if (action.clear_composition && state->pinyin_ctx.empty() && !state->sentence.HasSentence()) {
        ic->inputPanel().reset();
        ic->updatePreedit();
        ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
        EmitStatusIfChanged();
        return;
    }

    if (action.arm_watchdog) {
        ArmWatchdog(ic, state, action.watchdog_request_id);
    }

    if (action.request_translation && !action.translation_source.empty() && ic->hasFocus() &&
        !ic->capabilityFlags().testAny(fcitx::CapabilityFlag::PasswordOrSensitive)) {
        auto ic_ref = ic->watch();
        auto alive = alive_;
        const std::uint64_t rev = state->sentence.Revision();
        state->last_translation_revision = rev;
        translator_.Request(rev, action.translation_source, action.request_immediate, action.request_retry,
                            [this, ic_ref = std::move(ic_ref), alive = std::move(alive)](TranslationResult res) {
                                if (!alive->load(std::memory_order_acquire)) {
                                    return;
                                }
                                instance_->eventDispatcher().scheduleWithContext(
                                    ic_ref, [this, ic_ref, alive, res = std::move(res)]() mutable {
                                        if (alive->load(std::memory_order_acquire)) {
                                            OnAsyncTranslationResult(ic_ref, std::move(res));
                                        }
                                    });
                            });
    }

    UpdateUi(ic, state, keep_candidates);
    EmitStatusIfChanged();
}

bool ArongStudyEngine::FlushRemainingPinyinToSentence(fcitx::InputContext *ic, ArongStudyState *state) {
    for (int step = 0; step < 64 && !state->pinyin_ctx.empty(); ++step) {
        const auto &cands = state->pinyin_ctx.candidates();
        if (cands.empty()) {
            const std::string raw(state->pinyin_ctx.userInput());
            if (!raw.empty()) {
                const auto act = state->sentence.AddSelection(raw, raw);
                if (act.rejected) {
                    ApplySentenceAction(ic, state, act);
                    return false;
                }
                state->pinyin_ctx.clear();
                ApplySentenceAction(ic, state, act);
            } else {
                state->pinyin_ctx.clear();
            }
            break;
        }
        const std::size_t prev_selected_len = state->pinyin_ctx.selectedLength();
        state->pinyin_ctx.select(0);
        if (state->pinyin_ctx.selected()) {
            const std::string chosen = state->pinyin_ctx.selectedSentence();
            const auto act = state->sentence.AddSelection(chosen, state->pinyin_ctx.userInput());
            if (act.rejected) {
                state->pinyin_ctx.cancelTill(prev_selected_len);
                ApplySentenceAction(ic, state, act);
                return false;
            }
            state->pinyin_ctx.clear();
            ApplySentenceAction(ic, state, act);
        }
    }
    return true;
}

void ArongStudyEngine::MaybeScheduleSpeculativePreview(fcitx::InputContext *ic, ArongStudyState *state) {
    if (ic == nullptr || state == nullptr || !IsSentenceModeActive() || !state->sentence.IsEnglishOutput() ||
        !ic->hasFocus() || ic->capabilityFlags().testAny(fcitx::CapabilityFlag::PasswordOrSensitive) ||
        state->pinyin_ctx.empty()) {
        translator_.CancelSpeculative();
        return;
    }
    const auto [py_text, py_cursor] = state->pinyin_ctx.preeditWithCursor();
    (void)py_cursor;
    if (CountPinyinSyllables(py_text) < 4) {
        translator_.CancelSpeculative();
        return;
    }
    const auto &cands = state->pinyin_ctx.candidates();
    if (cands.empty()) {
        translator_.CancelSpeculative();
        return;
    }
    const std::string spec = state->sentence.Buffer() + state->pinyin_ctx.selectedSentence() + cands[0].toString();
    if (SentenceState::CountHanCodepoints(spec) >= SentenceState::kMinAutoPreviewHanChars) {
        translator_.RequestSpeculative(spec, std::chrono::milliseconds(300));
    } else {
        translator_.CancelSpeculative();
    }
}

void ArongStudyEngine::SelectCandidate(fcitx::InputContext *ic, std::size_t index) {
    auto *state = ic->propertyFor(&factory_);
    if (state == nullptr) {
        return;
    }
    const auto &cands = state->pinyin_ctx.candidates();
    if (index >= cands.size()) {
        return;
    }

    if (state->sentence.IsPendingAutoCommit()) {
        ApplySentenceAction(ic, state, state->sentence.CancelPending());
    }

    const std::size_t prev_selected_len = state->pinyin_ctx.selectedLength();
    state->pinyin_ctx.select(index);
    if (state->pinyin_ctx.selected()) {
        const std::string chosen = state->pinyin_ctx.selectedSentence();
        const auto action = state->sentence.AddSelection(chosen, state->pinyin_ctx.userInput());
        if (action.rejected) {
            state->pinyin_ctx.cancelTill(prev_selected_len);
            ApplySentenceAction(ic, state, action);
            return;
        }
        if (!IsSentenceModeActive()) {
            state->pinyin_ctx.learn();
        }
        translator_.CancelSpeculative();
        state->pinyin_ctx.clear();
        ApplySentenceAction(ic, state, action);
    } else {
        UpdateUi(ic, state);
        MaybeScheduleSpeculativePreview(ic, state);
    }
}

void ArongStudyEngine::UpdateUi(fcitx::InputContext *ic, ArongStudyState *state, bool keep_candidates) {
    auto &panel = ic->inputPanel();
    const bool has_pinyin = !state->pinyin_ctx.empty();
    const bool has_sentence = state->sentence.HasSentence();

    if (keep_candidates && (has_pinyin || has_sentence)) {
        panel.setAuxUp(fcitx::Text());
        panel.setAuxDown(fcitx::Text());
    } else {
        panel.reset();
        keep_candidates = false;
    }

    if (!has_pinyin && !has_sentence) {
        ic->updatePreedit();
        ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
        return;
    }

    // 1. Preedit = accumulated Chinese sentence + active libime segmented pinyin
    fcitx::Text preedit;
    if (has_sentence) {
        preedit.append(state->sentence.Buffer(), fcitx::TextFormatFlag::Underline);
    }
    if (has_pinyin) {
        const auto [py_text, py_cursor] = state->pinyin_ctx.preeditWithCursor();
        if (has_sentence && !py_text.empty()) {
            preedit.append(" ");
        }
        const std::size_t base_len = preedit.textLength();
        preedit.append(py_text, fcitx::TextFormatFlag::Underline);
        preedit.setCursor(static_cast<int>(base_len + py_cursor));
    } else {
        preedit.setCursor(static_cast<int>(preedit.textLength()));
    }

    if (ic->capabilityFlags().test(fcitx::CapabilityFlag::Preedit)) {
        panel.setClientPreedit(preedit);
    } else {
        panel.setPreedit(preedit);
    }

    const bool active_sentence = IsSentenceModeActive();

    // 2. AuxUp = live English sentence preview / stable prefix width when sentence translation is active
    if (active_sentence && has_sentence) {
        std::string aux_up;
        if (!state->sentence.IsEnglishOutput()) {
            aux_up = "[中文] " + state->sentence.Buffer();
        } else if (state->sentence.Phase() == TranslationPhase::Ready && !state->sentence.Translation().empty()) {
            const auto &translation = state->sentence.Translation();
            aux_up = "[EN译] " + (state->expanded_preview_revision == state->sentence.Revision()
                                      ? translation
                                      : PreviewLine(translation, 64));
        } else if (state->sentence.Phase() == TranslationPhase::Offline) {
            aux_up = "[离线] " + state->sentence.StatusLine(true);
        } else if (state->sentence.IsPendingAutoCommit() || state->sentence.Phase() == TranslationPhase::Pending) {
            aux_up = "[译…] 正在翻译…";
        } else {
            aux_up = "[EN译] " + state->sentence.StatusLine(true);
        }
        panel.setAuxUp(fcitx::Text(aux_up));
    }

    // 3. CandidateList = libime Pinyin candidates or sentence action hint
    if (has_pinyin && !keep_candidates) {
        const auto &cands = state->pinyin_ctx.candidates();
        if (!cands.empty()) {
            auto list = std::make_unique<fcitx::CommonCandidateList>();
            list->setPageSize(std::clamp(config_.page_size, 3, 9));
            list->setLayoutHint(fcitx::CandidateLayoutHint::Horizontal);

            std::vector<std::string> labels;
            for (int i = 1; i <= 9; ++i) {
                labels.push_back(std::to_string(i) + ". ");
            }
            list->setLabels(labels);

            const std::size_t max_cands = std::min<std::size_t>(cands.size(), 90);
            for (std::size_t i = 0; i < max_cands; ++i) {
                list->append<ArongCandidateWord>(this, i, fcitx::Text(cands[i].toString()));
            }
            list->setGlobalCursorIndex(0);
            panel.setCandidateList(std::move(list));
        }
    } else if (!has_pinyin && has_sentence) {
        auto list = std::make_unique<fcitx::DisplayOnlyCandidateList>();
        list->setLayoutHint(fcitx::CandidateLayoutHint::Horizontal);
        const std::string hint =
            !state->transient_notice.empty() ? state->transient_notice
            : state->sentence.Phase() == TranslationPhase::Ready && state->sentence.Translation().size() > 64
                ? "Tab 展开译文 · Enter 提交英文 · Ctrl+Enter 提交中文"
                : state->sentence.StatusLine(true);
        list->setContent(std::vector<std::string>{hint});
        panel.setCandidateList(std::move(list));
    }

    // 4. AuxDown = CET-4/6 vocabulary glosses (with stable slot placeholder) or transient hint
    if (active_sentence && has_sentence) {
        std::string aux_down;
        if (config_.sentence_vocabulary && state->sentence.Phase() == TranslationPhase::Ready &&
            !state->sentence.Vocabulary().empty()) {
            aux_down = CetDictionary::Format(state->sentence.Vocabulary());
        } else if (!state->transient_notice.empty() && has_pinyin) {
            aux_down = state->transient_notice;
        } else if (has_pinyin) {
            aux_down = state->sentence.StatusLine(true);
        } else if (config_.sentence_vocabulary) {
            aux_down = state->sentence.Phase() == TranslationPhase::Ready ? "四六级词卡：当前译文无重点词"
                                                                          : "四六级词卡：等待译文…";
        }
        if (!aux_down.empty()) {
            panel.setAuxDown(fcitx::Text(aux_down));
        }
    }

    ic->updatePreedit();
    ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
}

void ArongStudyEngine::keyEvent(const fcitx::InputMethodEntry & /*entry*/, fcitx::KeyEvent &keyEvent) {
    auto *ic = keyEvent.inputContext();
    if (ic == nullptr) {
        return;
    }
    auto *state = ic->propertyFor(&factory_);
    if (state == nullptr) {
        return;
    }

    if (ic->capabilityFlags().testAny(fcitx::CapabilityFlag::PasswordOrSensitive)) {
        if (!state->pinyin_ctx.empty() || state->sentence.HasSentence()) {
            ResetAll(ic, state);
        }
        return;
    }

    const auto key = keyEvent.key();
    const auto sym = key.sym();
    const auto states = key.states();
    const bool active_sentence = IsSentenceModeActive();

    // 1. Clean Shift-tap detection (never triggers on Shift+Letter combos!)
    if (IsShiftKey(sym)) {
        if (keyEvent.isRelease()) {
            if (state->shift_pressed_clean) {
                state->shift_pressed_clean = false;
                if (active_sentence) {
                    const auto act = state->sentence.ToggleShift();
                    ApplySentenceAction(ic, state, act);
                    instance_->showCustomInputMethodInformation(
                        ic, state->sentence.IsEnglishOutput() ? "EN译 · 英文输出" : "中 · 中文输出");
                } else {
                    if (!state->pinyin_ctx.empty()) {
                        const std::string raw(state->pinyin_ctx.userInput());
                        ResetAll(ic, state);
                        if (!raw.empty()) {
                            ic->commitString(raw);
                        }
                    }
                    state->english_passthrough = !state->english_passthrough;
                    instance_->showCustomInputMethodInformation(ic, state->english_passthrough ? "EN" : "中");
                }
                ic->updateUserInterface(fcitx::UserInterfaceComponent::StatusArea);
                EmitStatusIfChanged();
            }
        } else {
            const bool other_mods =
                states.testAny(fcitx::KeyStates{fcitx::KeyState::Ctrl, fcitx::KeyState::Alt, fcitx::KeyState::Super});
            state->shift_pressed_clean = !other_mods;
        }
        return;
    }

    if (!keyEvent.isRelease()) {
        state->shift_pressed_clean = false;
    }

    if (keyEvent.isRelease()) {
        return;
    }

    const bool has_pinyin = !state->pinyin_ctx.empty();
    const bool has_sentence = state->sentence.HasSentence();
    const bool composing = has_pinyin || has_sentence;
    if (!has_pinyin && has_sentence && sym == FcitxKey_Tab && states == fcitx::KeyStates{} &&
        state->sentence.Phase() == TranslationPhase::Ready) {
        keyEvent.filterAndAccept();
        state->expanded_preview_revision =
            state->expanded_preview_revision == state->sentence.Revision() ? 0 : state->sentence.Revision();
        UpdateUi(ic, state, true);
        return;
    }

    // 2. Plain English passthrough when sentence translation is off or unconfigured
    if (!active_sentence && state->english_passthrough) {
        return;
    }

    // 3. Ctrl+Enter: immediate Chinese sentence commit (works during pinyin or pending auto-commit)
    if (composing && sym == FcitxKey_Return && states == fcitx::KeyState::Ctrl) {
        keyEvent.filterAndAccept();
        if (has_pinyin && !FlushRemainingPinyinToSentence(ic, state)) {
            return;
        }
        const auto act = state->sentence.HandleCtrlEnter();
        ApplySentenceAction(ic, state, act);
        return;
    }

    // Pass through other Ctrl / Alt / Super shortcuts unmodified
    if (states.testAny(fcitx::KeyStates{fcitx::KeyState::Ctrl, fcitx::KeyState::Alt, fcitx::KeyState::Super})) {
        if (state->sentence.IsPendingAutoCommit()) {
            ApplySentenceAction(ic, state, state->sentence.CancelPending());
        }
        return;
    }

    // 4. Esc first dismisses the translation, leaving the source editable.
    if (composing && sym == FcitxKey_Escape) {
        keyEvent.filterAndAccept();
        if (state->sentence.Phase() != TranslationPhase::Idle) {
            ApplySentenceAction(ic, state, state->sentence.DismissTranslation());
        } else {
            ResetAll(ic, state);
        }
        return;
    }

    // 5. Backspace: deletes pinyin char first; if pinyin empty, undoes last selected Chinese chunk
    if (composing && sym == FcitxKey_BackSpace) {
        keyEvent.filterAndAccept();
        if (state->sentence.IsPendingAutoCommit()) {
            ApplySentenceAction(ic, state, state->sentence.CancelPending());
        }
        if (has_pinyin) {
            state->pinyin_ctx.backspace();
            UpdateUi(ic, state);
            MaybeScheduleSpeculativePreview(ic, state);
        } else if (has_sentence) {
            const auto act = state->sentence.BackspaceUndo();
            ApplySentenceAction(ic, state, act);
        }
        return;
    }

    // 6. Enter: flush remaining pinyin & confirm (English wait-and-auto-commit or Chinese)
    if (composing && (sym == FcitxKey_Return || sym == FcitxKey_KP_Enter)) {
        keyEvent.filterAndAccept();
        if (active_sentence) {
            if (has_pinyin && !FlushRemainingPinyinToSentence(ic, state)) {
                return;
            }
            const auto act = state->sentence.HandleEnter(true);
            ApplySentenceAction(ic, state, act);
        } else {
            // In plain pinyin mode, Enter commits any residual sentence buffer plus raw Latin text
            const std::string raw = state->sentence.Buffer() + state->pinyin_ctx.userInput();
            ResetAll(ic, state);
            if (!raw.empty()) {
                ic->commitString(raw);
            }
        }
        return;
    }

    // 7. Candidate navigation & paging while pinyin buffer is active
    if (has_pinyin) {
        auto cand_list = ic->inputPanel().candidateList();
        if (sym == FcitxKey_space) {
            keyEvent.filterAndAccept();
            int idx = 0;
            if (cand_list) {
                if (auto *common = dynamic_cast<fcitx::CommonCandidateList *>(cand_list.get())) {
                    if (common->globalCursorIndex() >= 0) {
                        idx = common->globalCursorIndex();
                    }
                }
            }
            SelectCandidate(ic, static_cast<std::size_t>(idx));
            return;
        }

        int digit = -1;
        if (IsDigitKey(sym, digit) && !states.test(fcitx::KeyState::Shift)) {
            if (cand_list && digit < cand_list->size()) {
                keyEvent.filterAndAccept();
                cand_list->candidate(digit).select(ic);
                return;
            }
        }

        if (sym == FcitxKey_Page_Down || sym == FcitxKey_equal || sym == FcitxKey_Down) {
            if (cand_list) {
                if (sym == FcitxKey_Down) {
                    if (auto *movable = cand_list->toCursorMovable()) {
                        keyEvent.filterAndAccept();
                        movable->nextCandidate();
                        ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
                        return;
                    }
                } else if (auto *pageable = cand_list->toPageable(); pageable != nullptr && pageable->hasNext()) {
                    keyEvent.filterAndAccept();
                    pageable->next();
                    ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
                    return;
                }
            }
        }

        if (sym == FcitxKey_Page_Up || sym == FcitxKey_minus || sym == FcitxKey_Up) {
            if (cand_list) {
                if (sym == FcitxKey_Up) {
                    if (auto *movable = cand_list->toCursorMovable()) {
                        keyEvent.filterAndAccept();
                        movable->prevCandidate();
                        ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
                        return;
                    }
                } else if (auto *pageable = cand_list->toPageable(); pageable != nullptr && pageable->hasPrev()) {
                    keyEvent.filterAndAccept();
                    pageable->prev();
                    ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
                    return;
                }
            }
        }

        if (sym == FcitxKey_Left) {
            keyEvent.filterAndAccept();
            if (state->pinyin_ctx.cursor() > 0) {
                state->pinyin_ctx.setCursor(state->pinyin_ctx.cursor() - 1);
                UpdateUi(ic, state);
            }
            return;
        }

        if (sym == FcitxKey_Right) {
            keyEvent.filterAndAccept();
            if (state->pinyin_ctx.cursor() < state->pinyin_ctx.size()) {
                state->pinyin_ctx.setCursor(state->pinyin_ctx.cursor() + 1);
                UpdateUi(ic, state);
            }
            return;
        }
    } else if (has_sentence && sym == FcitxKey_space) {
        // Holding sentence buffer with no active pinyin: swallow Space so it doesn't accidentally commit
        keyEvent.filterAndAccept();
        return;
    }

    // 8. Letters (a-z, plus separator apostrophe inside pinyin) feed libime::PinyinContext
    if ((sym >= FcitxKey_a && sym <= FcitxKey_z && !states.test(fcitx::KeyState::Shift)) ||
        (sym == FcitxKey_apostrophe && has_pinyin)) {
        keyEvent.filterAndAccept();
        if (state->sentence.IsPendingAutoCommit()) {
            ApplySentenceAction(ic, state, state->sentence.CancelPending());
        }
        const char ch = static_cast<char>(sym);
        state->pinyin_ctx.type(std::string_view(&ch, 1));
        UpdateUi(ic, state);
        MaybeScheduleSpeculativePreview(ic, state);
        return;
    }

    // 9. Digits while holding sentence buffer with no active pinyin append directly to sentence
    if (active_sentence && has_sentence && !has_pinyin && sym >= FcitxKey_0 && sym <= FcitxKey_9 &&
        !states.test(fcitx::KeyState::Shift)) {
        keyEvent.filterAndAccept();
        const char ch = static_cast<char>(sym);
        const auto act = state->sentence.AddSelection(std::string_view(&ch, 1));
        ApplySentenceAction(ic, state, act);
        return;
    }

    // 10. Punctuation handling (synced with Shift output mode / punctuation_lock)
    const bool use_cn_punc = ShouldUseChinesePunctuation(state);
    const std::string_view punc = MapPunctuation(sym, use_cn_punc);
    if (!punc.empty()) {
        if (active_sentence && composing) {
            keyEvent.filterAndAccept();
            if (has_pinyin && !FlushRemainingPinyinToSentence(ic, state)) {
                return;
            }
            const auto act = state->sentence.AppendPunctuation(punc);
            ApplySentenceAction(ic, state, act);
            return;
        }
        if (has_pinyin) {
            keyEvent.filterAndAccept();
            SelectCandidate(ic, 0);
            ic->commitString(std::string(punc));
            return;
        }
        if (use_cn_punc) {
            keyEvent.filterAndAccept();
            ic->commitString(std::string(punc));
            return;
        }
    }
}

std::string ArongStudyEngine::subModeLabelImpl(const fcitx::InputMethodEntry & /*entry*/, fcitx::InputContext &ic) {
    const auto *state = ic.propertyFor(&factory_);
    if (state == nullptr) {
        return (config_.sentence_translation && !IsUsableApiConfig(config_)) ? "未配置" : "中";
    }
    if (!IsSentenceModeActive()) {
        if (state->english_passthrough) {
            return "EN";
        }
        return config_.sentence_translation ? "未配置" : "中";
    }
    return state->sentence.BarLabel(true);
}

std::string ArongStudyEngine::subModeIconImpl(const fcitx::InputMethodEntry & /*entry*/, fcitx::InputContext & /*ic*/) {
    return "fcitx-pinyin";
}

fcitx::InputContext *ArongStudyEngine::ResolveTargetInputContext() {
    if (auto *ic = instance_->lastFocusedInputContext()) {
        return ic;
    }
    return instance_->mostRecentInputContext();
}

std::string ArongStudyEngine::BuildStatusJson() {
    auto *ic = ResolveTargetInputContext();
    std::string im = last_known_im_;
    bool active = last_known_active_;
    if (ic != nullptr && ic->hasFocus()) {
        im = instance_->inputMethod(ic);
        active = (im == kInputMethodName);
        last_known_im_ = im;
        last_known_active_ = active;
    }
    if (im.empty()) {
        im = instance_->currentInputMethod();
        if (!im.empty()) {
            active = (im == kInputMethodName);
        }
    }

    const ArongStudyState *state = ic != nullptr ? ic->propertyFor(&factory_) : nullptr;
    const bool api_ok = IsUsableApiConfig(config_);
    const bool active_sentence = config_.sentence_translation && api_ok;
    std::string output_mode = "en";
    std::string translation_state = "idle";
    std::string label = "en";

    if (active) {
        if (active_sentence) {
            const bool is_en = state != nullptr ? state->sentence.IsEnglishOutput() : config_.default_output_english;
            output_mode = is_en ? "en" : "cn";
            translation_state = state != nullptr ? state->sentence.TranslationStateString() : "idle";
            label = state != nullptr ? state->sentence.BarLabel(true) : (is_en ? "EN译" : "cn");
        } else if (config_.sentence_translation && !api_ok) {
            const bool en_pass = state != nullptr && state->english_passthrough;
            output_mode = en_pass ? "en" : "cn";
            translation_state = "unconfigured";
            label = en_pass ? "en" : "未配置";
        } else {
            const bool en_pass = state != nullptr && state->english_passthrough;
            output_mode = en_pass ? "en" : "cn";
            label = en_pass ? "en" : "cn";
        }
    }

    std::string tooltip = "Arong Study IME";
    if (!active) {
        tooltip += " (English)\nLeft click to switch\nRight click for settings";
    } else if (active_sentence) {
        tooltip += " · " + label + " (" + config_.prompt_id + ")" +
                   "\nShift: EN/CN output · Enter: EN · Ctrl+Enter: CN" + "\nRight click for settings";
    } else if (config_.sentence_translation && !api_ok) {
        tooltip += " · 未配置 API（当前按中文拼音输出）\nRight click for settings";
    } else {
        tooltip += " · " + label + "\nLeft click to switch\nRight click for settings";
    }

    const nlohmann::json j = {
        {"active", active},
        {"im", im.empty() ? "keyboard-us" : im},
        {"output_mode", output_mode},
        {"sentence_translation", config_.sentence_translation},
        {"translation_state", translation_state},
        {"prompt_preset", config_.prompt_id},
        {"cet_gloss", config_.sentence_vocabulary},
        {"schema", config_.schema},
        {"shuangpin_schema", config_.shuangpin_schema},
        {"fuzzy_pinyin", config_.fuzzy_pinyin},
        {"api_configured", api_ok},
        {"label", label},
        {"tooltip", tooltip},
    };
    return j.dump();
}

void ArongStudyEngine::EmitStatusIfChanged(bool force) {
    if (!dbus_object_ || !dbus_object_->isRegistered()) {
        return;
    }
    const std::string status = BuildStatusJson();
    if (force || status != last_emitted_status_) {
        last_emitted_status_ = status;
        dbus_object_->EmitStateChanged(status);
    }
}

void ArongStudyEngine::DbusToggleInput() {
    auto *ic = ResolveTargetInputContext();
    if (ic != nullptr) {
        const std::string cur = instance_->inputMethod(ic);
        if (cur == kInputMethodName) {
            instance_->deactivate();
            last_known_active_ = false;
        } else {
            instance_->setCurrentInputMethod(ic, kInputMethodName, false);
            last_known_im_ = kInputMethodName;
            last_known_active_ = true;
        }
    } else {
        instance_->toggle();
    }
    EmitStatusIfChanged(true);
}

void ArongStudyEngine::DbusToggleOutputMode() {
    if (auto *ic = ResolveTargetInputContext()) {
        if (auto *state = ic->propertyFor(&factory_)) {
            if (IsSentenceModeActive()) {
                const auto act = state->sentence.ToggleShift();
                ApplySentenceAction(ic, state, act);
            } else {
                state->english_passthrough = !state->english_passthrough;
            }
            ic->updateUserInterface(fcitx::UserInterfaceComponent::StatusArea);
        }
    }
    EmitStatusIfChanged(true);
}

void ArongStudyEngine::DbusToggleSentenceTranslation() {
    config_.sentence_translation = !config_.sentence_translation;
    SaveConfigAtomic(DefaultConfigPath(), config_);
    ApplyConfigToIme();
    translator_.UpdateConfig(config_);
    EmitStatusIfChanged(true);
}

void ArongStudyEngine::DbusSetPromptPreset(const std::string &preset) {
    if (!prompts::IsValidPromptId(preset)) {
        return;
    }
    const bool changed = (config_.prompt_id != preset);
    config_.prompt_id = preset;
    SaveConfigAtomic(DefaultConfigPath(), config_);
    translator_.UpdateConfig(config_);
    if (changed) {
        InvalidateActiveTranslations();
    }
    EmitStatusIfChanged(true);
}

void ArongStudyEngine::DbusReloadConfig() {
    const Config prev = config_;
    config_ = LoadConfig(DefaultConfigPath());
    if (config_.sentence_vocabulary && !cet_dict_.IsLoaded()) {
        cet_dict_.Open(DefaultCetDictPath());
    }
    ApplyConfigToIme();
    translator_.SetCetDictionary(cet_dict_.IsLoaded() ? &cet_dict_ : nullptr);
    translator_.UpdateConfig(config_);
    const bool translation_cfg_changed =
        prev.provider != config_.provider || prev.endpoint != config_.endpoint || prev.token != config_.token ||
        prev.proxy_mode != config_.proxy_mode || prev.proxy_server != config_.proxy_server ||
        prev.model != config_.model || prev.prompt_id != config_.prompt_id ||
        prev.prompt_custom_1 != config_.prompt_custom_1 || prev.prompt_custom_2 != config_.prompt_custom_2 ||
        prev.prompt_custom_3 != config_.prompt_custom_3 || prev.sentence_vocabulary != config_.sentence_vocabulary;
    if (translation_cfg_changed) {
        InvalidateActiveTranslations();
    }
    EmitStatusIfChanged(true);
}

} // namespace arong_study

FCITX_ADDON_FACTORY_V2(arongstudy, arong_study::ArongStudyEngineFactory)
