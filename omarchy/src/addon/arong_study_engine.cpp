#include "addon/arong_study_engine.h"

#include "core/dbus_contract.h"
#include "core/fcitx_ini.h"
#include "core/openai_url.h"
#include "core/paths.h"
#include "core/prompt_presets.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <istream>
#include <sstream>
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

constexpr std::size_t kUserDataSaveThreshold = 20;
constexpr auto kUserDataSaveMinInterval = std::chrono::seconds(60);
constexpr std::uint64_t kUserDataIdleSaveDelayUs = 2000000ULL;
constexpr std::uint64_t kClearedSentenceUndoWindowUs = 5000000ULL;
constexpr std::size_t kMaxDisplayedCandidates = 45;

bool UseCandidatesToCursor(const libime::PinyinContext &ctx) {
    return ctx.cursor() > ctx.selectedLength() && ctx.cursor() < ctx.size() && !ctx.candidatesToCursor().empty();
}

void DisarmShiftTap(ArongStudyState *state) noexcept {
    if (state != nullptr) {
        state->shift_pressed_clean = false;
        state->shift_press_time_us = 0;
        state->shift_pressed_sym = FcitxKey_None;
    }
}

bool IsPureLowerAsciiLetters(std::string_view text) noexcept {
    if (text.empty()) {
        return false;
    }
    return std::all_of(text.begin(), text.end(), [](unsigned char c) { return c >= 'a' && c <= 'z'; });
}

std::string ToUpperAscii(std::string_view text) {
    std::string out(text);
    for (char &ch : out) {
        if (ch >= 'a' && ch <= 'z') {
            ch = static_cast<char>(ch - 'a' + 'A');
        }
    }
    return out;
}

std::string InsertCaretIntoUtf8(std::string_view text, std::size_t byte_pos) {
    std::size_t clamped = std::min(byte_pos, text.size());
    while (clamped > 0 && clamped < text.size() && (static_cast<unsigned char>(text[clamped]) & 0xC0U) == 0x80U) {
        --clamped;
    }
    std::string out;
    out.reserve(text.size() + 3);
    out.append(text.substr(0, clamped));
    out.append("│");
    out.append(text.substr(clamped));
    return out;
}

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

struct MappedPunctuation {
    std::string_view text;
    bool toggle_double_quote = false;
    bool toggle_single_quote = false;
};

MappedPunctuation MapPunctuation(fcitx::KeySym sym, bool chinese_punctuation, const ArongStudyState *state) {
    switch (sym) {
    case FcitxKey_comma:
        return {chinese_punctuation ? "，" : ","};
    case FcitxKey_period:
        return {chinese_punctuation ? "。" : "."};
    case FcitxKey_question:
        return {chinese_punctuation ? "？" : "?"};
    case FcitxKey_exclam:
        return {chinese_punctuation ? "！" : "!"};
    case FcitxKey_semicolon:
        return {chinese_punctuation ? "；" : ";"};
    case FcitxKey_colon:
        return {chinese_punctuation ? "：" : ":"};
    case FcitxKey_parenleft:
        return {chinese_punctuation ? "（" : "("};
    case FcitxKey_parenright:
        return {chinese_punctuation ? "）" : ")"};
    case FcitxKey_bracketleft:
        return {chinese_punctuation ? "【" : "["};
    case FcitxKey_bracketright:
        return {chinese_punctuation ? "】" : "]"};
    case FcitxKey_less:
        return {chinese_punctuation ? "《" : "<"};
    case FcitxKey_greater:
        return {chinese_punctuation ? "》" : ">"};
    case FcitxKey_backslash:
        return {chinese_punctuation ? "、" : "\\"};
    case FcitxKey_quotedbl:
        if (!chinese_punctuation) {
            return {"\""};
        }
        return {(state != nullptr && state->double_quote_open) ? "”" : "“", true, false};
    case FcitxKey_apostrophe:
        if (!chinese_punctuation) {
            return {"'"};
        }
        return {(state != nullptr && state->single_quote_open) ? "’" : "‘", false, true};
    case FcitxKey_underscore:
        return {chinese_punctuation ? "——" : "_"};
    case FcitxKey_asciicircum:
        return {chinese_punctuation ? "……" : "^"};
    case FcitxKey_dollar:
        return {chinese_punctuation ? "￥" : "$"};
    case FcitxKey_asciitilde:
        return {chinese_punctuation ? "～" : "~"};
    default:
        return {};
    }
}

void ApplyPunctuationQuoteState(ArongStudyState *state, const MappedPunctuation &punc) {
    if (state == nullptr) {
        return;
    }
    if (punc.toggle_double_quote) {
        state->double_quote_open = !state->double_quote_open;
    }
    if (punc.toggle_single_quote) {
        state->single_quote_open = !state->single_quote_open;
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

} // namespace

ArongStudyState::ArongStudyState(ArongStudyEngine *engine)
    : pinyin_ctx(engine->PinyinIme()), sentence(engine->IsSentenceModeActive()) {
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
    fcitx_config_path_ = ResolveFcitxConfigDir() / "config";
    RefreshStartupLanguageCache(true);
    config_ = LoadConfig(DefaultConfigPath());
    std::string cet_err;
    if (config_.sentence_vocabulary) {
        auto dict = std::make_shared<CetDictionary>();
        if (dict->Open(DefaultCetDictPath(), &cet_err)) {
            cet_dict_ = std::move(dict);
        } else {
            FCITX_WARN() << "ArongStudy: CET dictionary unavailable (" << cet_err << "); vocabulary glosses disabled.";
        }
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
        constexpr std::uintmax_t kMaxSupplementaryDictBytes = 16ULL * 1024ULL * 1024ULL;
        std::error_code dict_ec;
        const auto extra_dict = DefaultDevSpokenDictPath();
        if (std::filesystem::is_regular_file(extra_dict, dict_ec) && !dict_ec) {
            const auto extra_bytes = std::filesystem::file_size(extra_dict, dict_ec);
            if (!dict_ec && extra_bytes <= kMaxSupplementaryDictBytes) {
                try {
                    ime_->dict()->addEmptyDict();
                    const std::size_t extra_idx = ime_->dict()->dictSize() - 1;
                    ime_->dict()->load(extra_idx, extra_dict.string().c_str(), libime::PinyinDictFormat::Binary);
                } catch (const std::exception &e) {
                    FCITX_WARN() << "ArongStudy: failed to load supplementary dict " << extra_dict.string() << ": "
                                 << e.what();
                }
            } else if (!dict_ec) {
                FCITX_WARN() << "ArongStudy: skipping oversized supplementary dict " << extra_dict.string() << " ("
                             << extra_bytes << " bytes)";
            }
        }
    }

    LoadUserData();

    // 3. Register per-IC isolated state factory before applying config to existing ICs
    instance_->inputContextManager().registerProperty("arongStudyState", &factory_);

    ApplyConfigToIme();

    // 4. Start bounded background translator worker
    translator_.SetCetDictionary(cet_dict_);
    translator_.UpdateConfig(config_);
    translator_.Start();

    // 5. Register event-driven D-Bus ObjectVTable (optional dependency: dbus)
    if (auto *dbus_addon = dbus()) {
        if (auto *bus = dbus_addon->call<fcitx::IDBusModule::bus>()) {
            dbus_object_ = std::make_unique<ArongStudyDbusObject>(this);
            if (!bus->addObjectVTable(dbus_contract::kArongPath, dbus_contract::kArongIface, *dbus_object_)) {
                FCITX_WARN() << "ArongStudy: failed to register D-Bus object at " << dbus_contract::kArongPath;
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
                                                                   (last_known_im_ == dbus_contract::kInputMethodName);
                                                           }
                                                           EmitStatusIfChanged();
                                                       }));

    event_handlers_.emplace_back(instance_->watchEvent(
        fcitx::EventType::InputContextFocusIn, fcitx::EventWatcherPhase::Default, [this](fcitx::Event &event) {
            auto &ic_event = static_cast<fcitx::InputContextEvent &>(event);
            if (auto *ic = ic_event.inputContext()) {
                last_known_im_ = instance_->inputMethod(ic);
                last_known_active_ = (last_known_im_ == dbus_contract::kInputMethodName);
                if (auto *state = ic->propertyFor(&factory_)) {
                    state->caps_lock_known = false;
                    if (last_known_active_ && IsSentenceModeActive() && !state->english_passthrough &&
                        state->sentence.HasSentence() && state->sentence.Phase() == TranslationPhase::Idle) {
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
                if (state != nullptr) {
                    DisarmShiftTap(state);
                    if (state->sentence.HasSentence()) {
                        const auto cancel_act = state->sentence.DismissTranslation();
                        ApplySentenceAction(ic, state, cancel_act);
                    }
                }
            }
            // Deliberately retain last_known_active_/last_known_im_ across transient panel focus loss
            // to prevent Wayland bar-click cn -> en -> cn flicker.
        }));

    EmitStatusIfChanged(true);
}

ArongStudyEngine::~ArongStudyEngine() {
    user_data_save_timer_.reset();
    SaveUserData(true);
    JoinUserDataSaveThread();
    alive_->store(false, std::memory_order_release);
    event_handlers_.clear();
    if (dbus_object_) {
        dbus_object_->releaseSlot();
        dbus_object_.reset();
    }
    translator_.Stop();
}

void ArongStudyEngine::LoadUserData() {
    if (!ime_) {
        return;
    }
    constexpr std::uintmax_t kMaxUserDataBytes = 16ULL * 1024ULL * 1024ULL;
    std::error_code ec;
    const auto history_path = DefaultUserHistoryPath();
    if (std::filesystem::is_regular_file(history_path, ec) && !ec) {
        const auto history_bytes = std::filesystem::file_size(history_path, ec);
        if (!ec && history_bytes <= kMaxUserDataBytes) {
            try {
                std::ifstream in(history_path, std::ios::in | std::ios::binary);
                if (in && ime_->model() != nullptr) {
                    ime_->model()->load(in);
                }
            } catch (const std::exception &e) {
                FCITX_WARN() << "ArongStudy: failed to load user history " << history_path.string() << ": " << e.what();
            }
        } else if (!ec) {
            FCITX_WARN() << "ArongStudy: skipping oversized user history " << history_path.string() << " ("
                         << history_bytes << " bytes)";
        }
    }

    ec.clear();
    const auto dict_path = DefaultUserDictPath();
    if (std::filesystem::is_regular_file(dict_path, ec) && !ec) {
        const auto dict_bytes = std::filesystem::file_size(dict_path, ec);
        if (!ec && dict_bytes <= kMaxUserDataBytes) {
            try {
                std::ifstream in(dict_path, std::ios::in | std::ios::binary);
                if (in && ime_->dict() != nullptr) {
                    ime_->dict()->load(libime::PinyinDictionary::UserDict, in, libime::PinyinDictFormat::Binary);
                }
            } catch (const std::exception &e) {
                FCITX_WARN() << "ArongStudy: failed to load user dict " << dict_path.string() << ": " << e.what();
            }
        } else if (!ec) {
            FCITX_WARN() << "ArongStudy: skipping oversized user dict " << dict_path.string() << " (" << dict_bytes
                         << " bytes)";
        }
    }
    last_user_data_save_ = std::chrono::steady_clock::now();
}

void ArongStudyEngine::JoinUserDataSaveThread() {
    if (user_data_save_thread_.joinable()) {
        user_data_save_thread_.join();
    }
}

void ArongStudyEngine::ScheduleUserDataSave() {
    if (!ime_ || learned_since_save_ == 0 || user_data_save_timer_) {
        return;
    }
    const uint64_t fire_us = fcitx::now(CLOCK_MONOTONIC) + kUserDataIdleSaveDelayUs;
    auto alive = alive_;
    user_data_save_timer_ = instance_->eventLoop().addTimeEvent(
        CLOCK_MONOTONIC, fire_us, 250000ULL, [this, alive = std::move(alive)](fcitx::EventSourceTime *, uint64_t) {
            if (!alive->load(std::memory_order_acquire)) {
                return false;
            }
            user_data_save_timer_.reset();
            // Never serialize user data mid-composition; defer again if the user is typing pinyin.
            if (auto *ic = instance_->lastFocusedInputContext()) {
                if (auto *state = ic->propertyFor(&factory_); state != nullptr && !state->pinyin_ctx.empty()) {
                    ScheduleUserDataSave();
                    return true;
                }
            }
            SaveUserData(false);
            return true;
        });
    if (user_data_save_timer_) {
        user_data_save_timer_->setOneShot();
    }
}

void ArongStudyEngine::SaveUserData(bool force) {
    if (!ime_ || learned_since_save_ == 0) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!force && learned_since_save_ < kUserDataSaveThreshold &&
        (now - last_user_data_save_) < kUserDataSaveMinInterval) {
        return;
    }

    std::string hist_bytes;
    bool has_hist = false;
    try {
        if (ime_->model() != nullptr) {
            std::ostringstream hist_out(std::ios::out | std::ios::binary);
            ime_->model()->save(hist_out);
            hist_bytes = hist_out.str();
            has_hist = true;
        }
    } catch (const std::exception &e) {
        FCITX_WARN() << "ArongStudy: exception serializing user history: " << e.what();
    }

    std::string dict_bytes;
    bool has_dict = false;
    try {
        if (ime_->dict() != nullptr) {
            std::ostringstream dict_out(std::ios::out | std::ios::binary);
            ime_->dict()->save(libime::PinyinDictionary::UserDict, dict_out, libime::PinyinDictFormat::Binary);
            dict_bytes = dict_out.str();
            has_dict = true;
        }
    } catch (const std::exception &e) {
        FCITX_WARN() << "ArongStudy: exception serializing user dict: " << e.what();
    }

    if (!has_hist && !has_dict) {
        return;
    }

    learned_since_save_ = 0;
    last_user_data_save_ = now;
    const auto hist_path = DefaultUserHistoryPath();
    const auto dict_path = DefaultUserDictPath();

    auto write_blobs = [has_hist, has_dict, hist_path, dict_path, hist_bytes = std::move(hist_bytes),
                        dict_bytes = std::move(dict_bytes)]() {
        if (has_hist) {
            std::string err;
            if (!WriteBytesAtomic(hist_path, hist_bytes, 0600U, &err)) {
                FCITX_WARN() << "ArongStudy: failed saving user history: " << err;
            }
        }
        if (has_dict) {
            std::string err;
            if (!WriteBytesAtomic(dict_path, dict_bytes, 0600U, &err)) {
                FCITX_WARN() << "ArongStudy: failed saving user dict: " << err;
            }
        }
    };

    JoinUserDataSaveThread();
    if (force) {
        write_blobs();
    } else {
        // Offload fsync + atomic rename off the Fcitx5 keystroke/event thread.
        user_data_save_thread_ = std::thread(std::move(write_blobs));
    }
}

void ArongStudyEngine::RecordLearnedWord() {
    ++learned_since_save_;
    if (learned_since_save_ >= kUserDataSaveThreshold) {
        ScheduleUserDataSave();
    }
}

void ArongStudyEngine::save() {
    user_data_save_timer_.reset();
    SaveUserData(true);
    JoinUserDataSaveThread();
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
    last_known_im_ = dbus_contract::kInputMethodName;
    last_known_active_ = true;
    if (auto *ic = event.inputContext()) {
        if (auto *state = ic->propertyFor(&factory_)) {
            state->sentence.SetSentenceModeEnabled(IsSentenceModeActive());
            state->pinyin_ctx.setUseShuangpin(config_.schema == "shuangpin");
            DisarmShiftTap(state);
        }
    }
    EmitStatusIfChanged();
}

void ArongStudyEngine::deactivate(const fcitx::InputMethodEntry & /*entry*/, fcitx::InputContextEvent &event) {
    if (auto *ic = event.inputContext()) {
        if (auto *state = ic->propertyFor(&factory_)) {
            const bool sensitive = ic->capabilityFlags().testAny(fcitx::CapabilityFlag::PasswordOrSensitive);
            std::string commit_text;
            if (!sensitive) {
                if (!state->pinyin_ctx.empty()) {
                    state->pinyin_ctx.setCursor(state->pinyin_ctx.size());
                    for (int step = 0; step < 64 && !state->pinyin_ctx.empty(); ++step) {
                        const auto &cands = state->pinyin_ctx.candidates();
                        if (cands.empty()) {
                            break;
                        }
                        state->pinyin_ctx.select(0);
                        if (state->pinyin_ctx.selected()) {
                            break;
                        }
                    }
                }
                commit_text = BuildSafeCommitText(state, /*prefer_pinyin_candidate=*/false);
            }
            ResetAll(ic, state);
            if (!commit_text.empty()) {
                state->last_cleared_sentence.reset();
                ic->commitString(commit_text);
            }
        }
        last_known_im_ = instance_->inputMethod(ic);
        last_known_active_ = (last_known_im_ == dbus_contract::kInputMethodName);
    } else {
        last_known_active_ = false;
    }
    SaveUserData(false);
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
    state->last_cleared_sentence.reset();
    DisarmShiftTap(state);
    state->double_quote_open = false;
    state->single_quote_open = false;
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
        state->last_cleared_sentence.reset();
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
        if (!action.request_immediate && !state->pinyin_ctx.empty()) {
            // Never trigger auto-debounced translation while Chinese IME composition is uncommitted.
            if (state->last_translation_revision != 0) {
                translator_.Cancel(state->last_translation_revision);
            }
            state->sentence.DismissTranslation();
        } else {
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
    }

    UpdateUi(ic, state, keep_candidates);
    EmitStatusIfChanged();
}

std::string ArongStudyEngine::BuildSafeCommitText(const ArongStudyState *state, bool prefer_pinyin_candidate) const {
    if (state == nullptr) {
        return {};
    }
    std::string middle;
    if (!state->pinyin_ctx.empty()) {
        const std::string selected = state->pinyin_ctx.selectedSentence();
        const std::string &raw_input = state->pinyin_ctx.userInput();
        const std::size_t sel_len = std::min(state->pinyin_ctx.selectedLength(), raw_input.size());
        const std::string_view remaining_raw = std::string_view(raw_input).substr(sel_len);
        if (prefer_pinyin_candidate) {
            const auto &cands = state->pinyin_ctx.candidates();
            if (!cands.empty()) {
                middle = selected + cands[0].toString();
            } else {
                middle = selected + std::string(remaining_raw);
            }
        } else {
            middle = selected + std::string(remaining_raw);
        }
    }
    const std::string_view prefix = state->sentence.Prefix();
    const std::string_view suffix = state->sentence.Suffix();
    std::string out;
    out.reserve(prefix.size() + middle.size() + suffix.size());
    out.append(prefix);
    out.append(middle);
    out.append(suffix);
    return out;
}

void ArongStudyEngine::FlushPinyinAndCommitPlain(fcitx::InputContext *ic, ArongStudyState *state,
                                                 std::string_view trailing) {
    if (!state->pinyin_ctx.empty()) {
        state->pinyin_ctx.setCursor(state->pinyin_ctx.size());
        for (int step = 0; step < 64 && !state->pinyin_ctx.empty(); ++step) {
            const auto &cands = state->pinyin_ctx.candidates();
            if (cands.empty()) {
                break;
            }
            state->pinyin_ctx.select(0);
            if (state->pinyin_ctx.selected()) {
                state->pinyin_ctx.learn();
                RecordLearnedWord();
                break;
            }
        }
    }
    std::string out = BuildSafeCommitText(state, /*prefer_pinyin_candidate=*/false);
    out.append(trailing);
    const bool keep_double_quote = state->double_quote_open;
    const bool keep_single_quote = state->single_quote_open;
    ResetAll(ic, state);
    state->double_quote_open = keep_double_quote;
    state->single_quote_open = keep_single_quote;
    if (!out.empty()) {
        ic->commitString(out);
    }
}

bool ArongStudyEngine::FlushRemainingPinyinToSentence(fcitx::InputContext *ic, ArongStudyState *state) {
    if (!state->pinyin_ctx.empty()) {
        state->pinyin_ctx.setCursor(state->pinyin_ctx.size());
    }
    for (int step = 0; step < 64 && !state->pinyin_ctx.empty(); ++step) {
        const auto &cands = state->pinyin_ctx.candidates();
        if (cands.empty()) {
            const std::string selected = state->pinyin_ctx.selectedSentence();
            const std::string &raw_input = state->pinyin_ctx.userInput();
            const std::size_t sel_len = std::min(state->pinyin_ctx.selectedLength(), raw_input.size());
            const std::string fallback = selected + raw_input.substr(sel_len);
            if (!fallback.empty()) {
                const auto act = state->sentence.InsertAtCursor(fallback, raw_input);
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
            const auto act = state->sentence.InsertAtCursor(chosen, state->pinyin_ctx.userInput());
            if (act.rejected) {
                state->pinyin_ctx.cancelTill(prev_selected_len);
                ApplySentenceAction(ic, state, act);
                return false;
            }
            state->pinyin_ctx.learn();
            RecordLearnedWord();
            state->pinyin_ctx.clear();
            ApplySentenceAction(ic, state, act);
        }
    }
    return true;
}

void ArongStudyEngine::SelectCandidate(fcitx::InputContext *ic, std::size_t index) {
    auto *state = ic->propertyFor(&factory_);
    if (state == nullptr) {
        return;
    }
    const bool to_cursor = UseCandidatesToCursor(state->pinyin_ctx);
    const auto &cands = to_cursor ? state->pinyin_ctx.candidatesToCursor() : state->pinyin_ctx.candidates();
    if (index >= cands.size()) {
        return;
    }

    if (state->sentence.IsPendingAutoCommit()) {
        ApplySentenceAction(ic, state, state->sentence.CancelPending());
    }

    const std::size_t prev_selected_len = state->pinyin_ctx.selectedLength();
    if (to_cursor) {
        state->pinyin_ctx.selectCandidatesToCursor(index);
    } else {
        state->pinyin_ctx.select(index);
    }
    if (state->pinyin_ctx.selected()) {
        const std::string chosen = state->pinyin_ctx.selectedSentence();
        const auto action = state->sentence.InsertAtCursor(chosen, state->pinyin_ctx.userInput());
        if (action.rejected) {
            state->pinyin_ctx.cancelTill(prev_selected_len);
            ApplySentenceAction(ic, state, action);
            return;
        }
        state->pinyin_ctx.learn();
        RecordLearnedWord();
        state->pinyin_ctx.clear();
        ApplySentenceAction(ic, state, action);
    } else {
        UpdateUi(ic, state);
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

    // 1. Preedit = Prefix + [sep] + active libime segmented pinyin + [sep] + Suffix
    const std::string_view prefix = state->sentence.Prefix();
    const std::string_view suffix = state->sentence.Suffix();
    const bool mid_sentence = has_sentence && !state->sentence.IsCursorAtEnd();
    fcitx::Text preedit;
    std::string py_text;
    std::size_t py_cursor = 0;

    if (has_pinyin) {
        std::tie(py_text, py_cursor) = state->pinyin_ctx.preeditWithCursor();
        py_cursor = std::min(py_cursor, py_text.size());
        if (!prefix.empty()) {
            preedit.append(std::string(prefix), fcitx::TextFormatFlag::Underline);
            if (!py_text.empty()) {
                preedit.append(" ");
            }
        }
        const std::size_t py_base = preedit.textLength();
        preedit.append(py_text, fcitx::TextFormatFlag::Underline);
        const std::size_t caret_pos = py_base + py_cursor;
        if (!suffix.empty()) {
            if (!py_text.empty()) {
                preedit.append(" ");
            }
            preedit.append(std::string(suffix), fcitx::TextFormatFlag::Underline);
        }
        preedit.setCursor(static_cast<int>(caret_pos));
    } else {
        if (!prefix.empty()) {
            preedit.append(std::string(prefix), fcitx::TextFormatFlag::Underline);
        }
        const std::size_t caret_pos = preedit.textLength();
        if (!suffix.empty()) {
            preedit.append(std::string(suffix), fcitx::TextFormatFlag::Underline);
        }
        preedit.setCursor(static_cast<int>(caret_pos));
    }

    if (ic->capabilityFlags().test(fcitx::CapabilityFlag::Preedit)) {
        panel.setClientPreedit(preedit);
    } else {
        panel.setPreedit(preedit);
    }

    const bool active_sentence = IsSentenceModeActive();

    // 2. AuxUp = live English sentence preview / mid-sentence caret indicator
    if (has_sentence && (active_sentence || mid_sentence)) {
        std::string edit_line;
        if (mid_sentence) {
            if (has_pinyin && !py_text.empty()) {
                edit_line = std::string(prefix);
                if (!prefix.empty()) {
                    edit_line += ' ';
                }
                edit_line += InsertCaretIntoUtf8(py_text, py_cursor);
                if (!suffix.empty()) {
                    edit_line += ' ';
                    edit_line.append(suffix);
                }
            } else {
                edit_line = std::string(prefix) + "│" + std::string(suffix);
            }
        }

        std::string aux_up;
        if (!active_sentence) {
            aux_up = "[编辑] " + edit_line;
        } else if (state->sentence.Phase() == TranslationPhase::Ready && !state->sentence.Translation().empty()) {
            const auto &translation = state->sentence.Translation();
            const std::string preview = state->expanded_preview_revision == state->sentence.Revision()
                                            ? translation
                                            : PreviewLine(translation, mid_sentence ? 48 : 64);
            aux_up = mid_sentence ? ("[编辑] " + edit_line + "  ·  [EN译] " + preview) : ("[EN译] " + preview);
        } else if (state->sentence.Phase() == TranslationPhase::Offline) {
            aux_up =
                mid_sentence ? ("[编辑] " + edit_line + "  ·  [离线]") : ("[离线] " + state->sentence.StatusLine(true));
        } else if (state->sentence.IsPendingAutoCommit() || state->sentence.Phase() == TranslationPhase::Pending) {
            aux_up = mid_sentence ? ("[编辑] " + edit_line + "  ·  [译…]") : std::string("[译…] 正在翻译…");
        } else {
            aux_up = mid_sentence ? ("[编辑] " + edit_line) : ("[EN译] " + state->sentence.StatusLine(true));
        }
        panel.setAuxUp(fcitx::Text(aux_up));
    }

    // 3. CandidateList = libime Pinyin candidates or sentence action hint
    if (has_pinyin && !keep_candidates) {
        const auto &cands = UseCandidatesToCursor(state->pinyin_ctx) ? state->pinyin_ctx.candidatesToCursor()
                                                                     : state->pinyin_ctx.candidates();
        if (!cands.empty()) {
            auto list = std::make_unique<fcitx::CommonCandidateList>();
            list->setPageSize(std::clamp(config_.page_size, 3, 9));
            list->setLayoutHint(fcitx::CandidateLayoutHint::Horizontal);

            static const std::vector<std::string> kLabels = {
                "1. ", "2. ", "3. ", "4. ", "5. ", "6. ", "7. ", "8. ", "9. ",
            };
            list->setLabels(kLabels);

            const std::size_t max_cands = std::min<std::size_t>(cands.size(), kMaxDisplayedCandidates);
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
        state->last_cleared_sentence.reset();
        if (!state->pinyin_ctx.empty() || state->sentence.HasSentence()) {
            ResetAll(ic, state);
        }
        return;
    }

    const auto key = keyEvent.key();
    const auto sym = key.sym();
    const auto states = key.states();
    const bool active_sentence = IsSentenceModeActive();

    if (!keyEvent.isRelease() && sym != FcitxKey_Caps_Lock) {
        state->caps_lock_known = true;
        state->caps_lock_on = keyEvent.rawKey().states().test(fcitx::KeyState::CapsLock);
    }

    // 1. Clean Shift-tap detection (never triggers on Shift+Letter combos or long holds!)
    if (IsShiftKey(sym)) {
        if (keyEvent.isRelease()) {
            const bool armed = state->shift_pressed_clean && state->shift_pressed_sym == sym;
            const std::uint64_t press_time = state->shift_press_time_us;
            DisarmShiftTap(state);
            if (armed && instance_->globalConfig().checkModifierOnlyKeyTimeout(press_time)) {
                keyEvent.filterAndAccept();
                TogglePassthroughMode(ic, state, /*show_osd=*/true);
            }
        } else {
            const bool other_mods =
                states.testAny(fcitx::KeyStates{fcitx::KeyState::Ctrl, fcitx::KeyState::Alt, fcitx::KeyState::Super});
            if (other_mods) {
                DisarmShiftTap(state);
            } else if (state->shift_pressed_clean) {
                // Keep original press timestamp on key repeat of the same Shift key; disarm if the other Shift is
                // pressed.
                if (state->shift_pressed_sym != sym) {
                    DisarmShiftTap(state);
                }
            } else {
                state->shift_pressed_clean = true;
                state->shift_press_time_us = fcitx::now(CLOCK_MONOTONIC);
                state->shift_pressed_sym = sym;
            }
        }
        return;
    }

    if (!keyEvent.isRelease()) {
        DisarmShiftTap(state);
        if (!key.isModifier()) {
            state->transient_notice.clear();
        }
    }

    if (keyEvent.isRelease()) {
        return;
    }

    // 1b. CapsLock off->on edge converts unselected pure lowercase raw pinyin into uppercase English
    //     without absorbing the CapsLock key itself (so OS CapsLock state toggles normally).
    if (sym == FcitxKey_Caps_Lock) {
        const bool raw_caps = keyEvent.rawKey().states().test(fcitx::KeyState::CapsLock);
        const bool was_on = state->caps_lock_known ? state->caps_lock_on : raw_caps;
        state->caps_lock_known = true;
        state->caps_lock_on = !was_on;
        const bool turning_on = !was_on;
        if (turning_on && active_sentence && !state->english_passthrough && !state->pinyin_ctx.empty()) {
            if (HandleRawLettersOnSwitch(ic, state, /*uppercase=*/true)) {
                ic->updateUserInterface(fcitx::UserInterfaceComponent::StatusArea);
                EmitStatusIfChanged();
            }
        }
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

    // 2. Plain English passthrough (EN mode)
    if (state->english_passthrough) {
        if (!key.isModifier()) {
            state->last_cleared_sentence.reset();
        }
        return;
    }

    // 2b. Ctrl+Z when idle restores a recently Esc-cleared sentence within the 5-second undo window
    if (!composing && active_sentence && states == fcitx::KeyState::Ctrl && (sym == FcitxKey_z || sym == FcitxKey_Z) &&
        state->last_cleared_sentence.has_value()) {
        if (fcitx::now(CLOCK_MONOTONIC) <= state->last_cleared_sentence->expires_at_us) {
            keyEvent.filterAndAccept();
            auto snap = std::move(*state->last_cleared_sentence);
            state->last_cleared_sentence.reset();
            const auto act = state->sentence.InsertAtCursor(snap.buffer);
            (void)state->sentence.SetCursorBytes(snap.cursor_bytes);
            ApplySentenceAction(ic, state, act);
            return;
        }
        state->last_cleared_sentence.reset();
    }
    if (!composing && !key.isModifier()) {
        state->last_cleared_sentence.reset();
    }

    // 3. Ctrl+Enter: immediate Chinese sentence commit (works during pinyin or pending auto-commit)
    if (composing && (sym == FcitxKey_Return || sym == FcitxKey_KP_Enter) && states == fcitx::KeyState::Ctrl) {
        keyEvent.filterAndAccept();
        if (has_pinyin && !FlushRemainingPinyinToSentence(ic, state)) {
            return;
        }
        const auto act = state->sentence.HandleCtrlEnter();
        ApplySentenceAction(ic, state, act);
        return;
    }

    // 3b. Ctrl+Left / Ctrl+Right: syllable jump in pinyin_ctx or clause jump in SentenceState
    if (composing && states == fcitx::KeyState::Ctrl && (sym == FcitxKey_Left || sym == FcitxKey_Right)) {
        keyEvent.filterAndAccept();
        if (state->sentence.IsPendingAutoCommit()) {
            ApplySentenceAction(ic, state, state->sentence.CancelPending());
        }
        if (has_pinyin) {
            if (sym == FcitxKey_Left) {
                const int prev_pos = state->pinyin_ctx.pinyinBeforeCursor();
                if (prev_pos >= 0 && static_cast<std::size_t>(prev_pos) < state->pinyin_ctx.cursor()) {
                    state->pinyin_ctx.setCursor(static_cast<std::size_t>(prev_pos));
                    UpdateUi(ic, state);
                } else if (state->pinyin_ctx.cursor() > 0) {
                    state->pinyin_ctx.setCursor(0);
                    UpdateUi(ic, state);
                }
            } else {
                const int next_pos = state->pinyin_ctx.pinyinAfterCursor();
                if (next_pos >= 0 && static_cast<std::size_t>(next_pos) > state->pinyin_ctx.cursor()) {
                    state->pinyin_ctx.setCursor(
                        std::min<std::size_t>(static_cast<std::size_t>(next_pos), state->pinyin_ctx.size()));
                    UpdateUi(ic, state);
                } else if (state->pinyin_ctx.cursor() < state->pinyin_ctx.size()) {
                    state->pinyin_ctx.setCursor(state->pinyin_ctx.size());
                    UpdateUi(ic, state);
                }
            }
        } else if (has_sentence) {
            const auto act =
                (sym == FcitxKey_Left) ? state->sentence.MoveLeftClause() : state->sentence.MoveRightClause();
            ApplySentenceAction(ic, state, act);
        }
        return;
    }

    // 3c. Ctrl+Backspace: syllable/pinyin clear in pinyin_ctx, or chunk-undo restoring original_pinyin at tail
    if (composing && states == fcitx::KeyState::Ctrl && sym == FcitxKey_BackSpace) {
        keyEvent.filterAndAccept();
        if (state->sentence.IsPendingAutoCommit()) {
            ApplySentenceAction(ic, state, state->sentence.CancelPending());
        }
        if (has_pinyin) {
            if (state->pinyin_ctx.cursor() > 0) {
                const int prev_pos = state->pinyin_ctx.pinyinBeforeCursor();
                if (prev_pos >= 0 && static_cast<std::size_t>(prev_pos) < state->pinyin_ctx.cursor()) {
                    state->pinyin_ctx.erase(static_cast<std::size_t>(prev_pos), state->pinyin_ctx.cursor());
                } else {
                    state->pinyin_ctx.clear();
                }
            } else {
                state->pinyin_ctx.clear();
            }
            if (state->pinyin_ctx.empty() && active_sentence && state->sentence.HasSentence() &&
                state->sentence.Phase() == TranslationPhase::Idle) {
                ApplySentenceAction(ic, state, state->sentence.ResumeAutoPreview());
            } else {
                UpdateUi(ic, state);
            }
        } else if (has_sentence) {
            const auto act = state->sentence.BackspaceChunkUndo();
            ApplySentenceAction(ic, state, act);
        }
        return;
    }

    // Pass through other Ctrl / Alt / Super shortcuts unmodified
    if (states.testAny(fcitx::KeyStates{fcitx::KeyState::Ctrl, fcitx::KeyState::Alt, fcitx::KeyState::Super})) {
        if (state->sentence.IsPendingAutoCommit()) {
            ApplySentenceAction(ic, state, state->sentence.CancelPending());
        }
        return;
    }

    // 4. Esc 3-stage undo: (1) clear pinyin only -> (2) dismiss translation/pending -> (3) save 5s snapshot & clear
    if (composing && sym == FcitxKey_Escape) {
        keyEvent.filterAndAccept();
        if (has_pinyin) {
            state->pinyin_ctx.clear();
            if (state->sentence.IsPendingAutoCommit()) {
                ApplySentenceAction(ic, state, state->sentence.CancelPending());
            }
            if (active_sentence && state->sentence.HasSentence() && state->sentence.Phase() == TranslationPhase::Idle) {
                ApplySentenceAction(ic, state, state->sentence.ResumeAutoPreview());
            } else {
                UpdateUi(ic, state);
            }
        } else if (state->sentence.Phase() != TranslationPhase::Idle || state->sentence.IsPendingAutoCommit()) {
            ApplySentenceAction(ic, state, state->sentence.DismissTranslation());
        } else {
            ArongStudyState::ClearedSentenceSnapshot snap;
            snap.buffer = state->sentence.Buffer();
            snap.cursor_bytes = state->sentence.CursorBytes();
            snap.expires_at_us = fcitx::now(CLOCK_MONOTONIC) + kClearedSentenceUndoWindowUs;
            ResetAll(ic, state);
            if (!snap.buffer.empty()) {
                state->last_cleared_sentence = std::move(snap);
            }
        }
        return;
    }

    // 5. Backspace: deletes pinyin char when has_pinyin; deletes 1 UTF-8 codepoint at cursor when !has_pinyin
    if (composing && sym == FcitxKey_BackSpace) {
        keyEvent.filterAndAccept();
        if (state->sentence.IsPendingAutoCommit()) {
            ApplySentenceAction(ic, state, state->sentence.CancelPending());
        }
        if (has_pinyin) {
            state->pinyin_ctx.backspace();
            if (state->pinyin_ctx.empty() && active_sentence && state->sentence.HasSentence() &&
                state->sentence.Phase() == TranslationPhase::Idle) {
                ApplySentenceAction(ic, state, state->sentence.ResumeAutoPreview());
            } else {
                UpdateUi(ic, state);
            }
        } else if (has_sentence) {
            const auto act = state->sentence.BackspaceAtCursor();
            ApplySentenceAction(ic, state, act);
        }
        return;
    }

    // 5b. Delete: forward-deletes pinyin char when has_pinyin; deletes 1 UTF-8 codepoint after cursor when !has_pinyin
    if (composing && sym == FcitxKey_Delete) {
        keyEvent.filterAndAccept();
        if (state->sentence.IsPendingAutoCommit()) {
            ApplySentenceAction(ic, state, state->sentence.CancelPending());
        }
        if (has_pinyin) {
            state->pinyin_ctx.del();
            if (state->pinyin_ctx.empty() && active_sentence && state->sentence.HasSentence() &&
                state->sentence.Phase() == TranslationPhase::Idle) {
                ApplySentenceAction(ic, state, state->sentence.ResumeAutoPreview());
            } else {
                UpdateUi(ic, state);
            }
        } else if (has_sentence) {
            const auto act = state->sentence.DeleteAtCursor();
            ApplySentenceAction(ic, state, act);
        }
        return;
    }

    // 5c. Caret navigation: Left / Right / Home / End never leak to host while composing
    if (composing && (sym == FcitxKey_Left || sym == FcitxKey_Right || sym == FcitxKey_Home || sym == FcitxKey_End)) {
        keyEvent.filterAndAccept();
        if (has_pinyin) {
            const std::size_t old_pos = state->pinyin_ctx.cursor();
            std::size_t new_pos = old_pos;
            if (sym == FcitxKey_Left && old_pos > 0) {
                new_pos = old_pos - 1;
            } else if (sym == FcitxKey_Right && old_pos < state->pinyin_ctx.size()) {
                new_pos = old_pos + 1;
            } else if (sym == FcitxKey_Home) {
                new_pos = 0;
            } else if (sym == FcitxKey_End) {
                new_pos = state->pinyin_ctx.size();
            }
            if (new_pos != old_pos) {
                state->pinyin_ctx.setCursor(new_pos);
                UpdateUi(ic, state);
            }
        } else if (has_sentence) {
            SentenceAction act;
            if (sym == FcitxKey_Left) {
                act = state->sentence.MoveLeft();
            } else if (sym == FcitxKey_Right) {
                act = state->sentence.MoveRight();
            } else if (sym == FcitxKey_Home) {
                act = state->sentence.MoveHome();
            } else {
                act = state->sentence.MoveEnd();
            }
            ApplySentenceAction(ic, state, act);
        }
        return;
    }

    // 6. Enter: flush remaining pinyin at cursor & confirm (English wait-and-auto-commit or Chinese)
    if (composing && (sym == FcitxKey_Return || sym == FcitxKey_KP_Enter)) {
        keyEvent.filterAndAccept();
        if (active_sentence) {
            if (has_pinyin && !FlushRemainingPinyinToSentence(ic, state)) {
                return;
            }
            const auto act = state->sentence.HandleEnter(true);
            ApplySentenceAction(ic, state, act);
        } else {
            // In plain pinyin mode, Enter commits any residual sentence buffer plus selected/raw text in order
            const std::string raw = BuildSafeCommitText(state, /*prefer_pinyin_candidate=*/false);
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
                    keyEvent.filterAndAccept();
                    if (auto *movable = cand_list->toCursorMovable()) {
                        movable->nextCandidate();
                        ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
                    }
                    return;
                }
                if (auto *pageable = cand_list->toPageable(); pageable != nullptr && pageable->hasNext()) {
                    keyEvent.filterAndAccept();
                    pageable->next();
                    ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
                    return;
                }
            }
            if (sym == FcitxKey_Page_Down || sym == FcitxKey_Down) {
                keyEvent.filterAndAccept();
                return;
            }
        }

        if (sym == FcitxKey_Page_Up || sym == FcitxKey_minus || sym == FcitxKey_Up) {
            if (cand_list) {
                if (sym == FcitxKey_Up) {
                    keyEvent.filterAndAccept();
                    if (auto *movable = cand_list->toCursorMovable()) {
                        movable->prevCandidate();
                        ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
                    }
                    return;
                }
                if (auto *pageable = cand_list->toPageable(); pageable != nullptr && pageable->hasPrev()) {
                    keyEvent.filterAndAccept();
                    pageable->prev();
                    ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
                    return;
                }
            }
            if (sym == FcitxKey_Page_Up || sym == FcitxKey_Up) {
                keyEvent.filterAndAccept();
                return;
            }
        }
    } else if (has_sentence && (sym == FcitxKey_space || sym == FcitxKey_Up || sym == FcitxKey_Down ||
                                sym == FcitxKey_Page_Up || sym == FcitxKey_Page_Down)) {
        // Holding sentence buffer with no active pinyin: swallow Space & vertical/page navigation so host cursor stays
        // put
        keyEvent.filterAndAccept();
        return;
    }

    // 8. Letters (a-z, plus separator apostrophe inside pinyin) feed libime::PinyinContext
    if ((sym >= FcitxKey_a && sym <= FcitxKey_z && !states.test(fcitx::KeyState::Shift)) ||
        (sym == FcitxKey_apostrophe && has_pinyin)) {
        keyEvent.filterAndAccept();
        if (state->sentence.IsPendingAutoCommit()) {
            ApplySentenceAction(ic, state, state->sentence.CancelPending());
        } else if (state->sentence.Phase() == TranslationPhase::Pending) {
            // Suppress auto-debounced translation while user starts uncommitted pinyin composition.
            const auto dismiss = state->sentence.DismissTranslation();
            if (dismiss.cancel_translation && state->last_translation_revision != 0) {
                translator_.Cancel(state->last_translation_revision);
            }
        }
        const char ch = static_cast<char>(sym);
        state->pinyin_ctx.type(std::string_view(&ch, 1));
        UpdateUi(ic, state);
        return;
    }

    // 8b. Uppercase letters (Shift+A..Z) while composing preserve text order instead of passing through out-of-order
    if (sym >= FcitxKey_A && sym <= FcitxKey_Z) {
        const char upper = static_cast<char>(sym);
        if (active_sentence && composing) {
            keyEvent.filterAndAccept();
            if (has_pinyin && !FlushRemainingPinyinToSentence(ic, state)) {
                return;
            }
            const auto act = state->sentence.InsertAtCursor(std::string_view(&upper, 1));
            ApplySentenceAction(ic, state, act);
            return;
        }
        if (composing) {
            keyEvent.filterAndAccept();
            FlushPinyinAndCommitPlain(ic, state, std::string_view(&upper, 1));
            return;
        }
    }

    // 9. Digits not consumed by candidate selection flush active pinyin at cursor and insert at cursor
    if (active_sentence && composing && sym >= FcitxKey_0 && sym <= FcitxKey_9 &&
        !states.test(fcitx::KeyState::Shift)) {
        keyEvent.filterAndAccept();
        if (has_pinyin && !FlushRemainingPinyinToSentence(ic, state)) {
            return;
        }
        const char ch = static_cast<char>(sym);
        const auto act = state->sentence.InsertAtCursor(std::string_view(&ch, 1));
        ApplySentenceAction(ic, state, act);
        return;
    }

    // 10. Punctuation handling (synced with Shift output mode / punctuation_lock, including paired quotes)
    const bool use_cn_punc = ShouldUseChinesePunctuation(state);
    const MappedPunctuation punc = MapPunctuation(sym, use_cn_punc, state);
    if (!punc.text.empty()) {
        if (active_sentence && composing) {
            keyEvent.filterAndAccept();
            if (has_pinyin && !FlushRemainingPinyinToSentence(ic, state)) {
                return;
            }
            const auto act = state->sentence.AppendPunctuation(punc.text);
            if (!act.rejected) {
                ApplyPunctuationQuoteState(state, punc);
            }
            ApplySentenceAction(ic, state, act);
            return;
        }
        if (composing) {
            keyEvent.filterAndAccept();
            ApplyPunctuationQuoteState(state, punc);
            FlushPinyinAndCommitPlain(ic, state, punc.text);
            return;
        }
        if (use_cn_punc) {
            keyEvent.filterAndAccept();
            ApplyPunctuationQuoteState(state, punc);
            ic->commitString(std::string(punc.text));
            return;
        }
    }
}

void ArongStudyEngine::invokeActionImpl(const fcitx::InputMethodEntry & /*entry*/, fcitx::InvokeActionEvent &event) {
    auto *ic = event.inputContext();
    if (ic == nullptr) {
        return;
    }
    auto *state = ic->propertyFor(&factory_);
    if (state == nullptr) {
        return;
    }
    DisarmShiftTap(state);

    if (event.action() != fcitx::InvokeActionEvent::Action::LeftClick || event.cursor() < 0) {
        return;
    }

    const bool has_pinyin = !state->pinyin_ctx.empty();
    const bool has_sentence = state->sentence.HasSentence();
    if (!has_pinyin && !has_sentence) {
        return;
    }

    const std::size_t click_bytes = static_cast<std::size_t>(event.cursor());
    if (!has_pinyin) {
        event.filter();
        const auto act = state->sentence.SetCursorBytes(click_bytes);
        ApplySentenceAction(ic, state, act);
        return;
    }

    const std::string_view prefix = state->sentence.Prefix();
    const std::string_view suffix = state->sentence.Suffix();
    const auto [py_text, py_cursor] = state->pinyin_ctx.preeditWithCursor();
    (void)py_cursor;
    const std::size_t sep1 = (!prefix.empty() && !py_text.empty()) ? 1U : 0U;
    const std::size_t py_start = prefix.size() + sep1;
    const std::size_t py_end = py_start + py_text.size();
    const std::size_t sep2 = (!suffix.empty() && !py_text.empty()) ? 1U : 0U;
    const std::size_t suffix_start = py_end + sep2;

    if (click_bytes >= py_start && click_bytes <= py_end) {
        const std::size_t local = click_bytes - py_start;
        const std::string selected_hanzi = state->pinyin_ctx.selectedSentence();
        std::size_t new_py_cursor = 0;
        if (local <= selected_hanzi.size()) {
            new_py_cursor = state->pinyin_ctx.selectedLength();
        } else {
            // Map display offset through libime so expanded shuangpin syllables and multibyte 'ü' resolve accurately.
            std::size_t best_pos = state->pinyin_ctx.selectedLength();
            std::size_t best_diff = std::string::npos;
            const std::size_t max_pos = state->pinyin_ctx.size();
            for (std::size_t pos = state->pinyin_ctx.selectedLength(); pos <= max_pos; ++pos) {
                state->pinyin_ctx.setCursor(pos);
                const std::size_t cur_disp = state->pinyin_ctx.preeditWithCursor().second;
                const std::size_t diff = cur_disp >= local ? (cur_disp - local) : (local - cur_disp);
                if (diff < best_diff) {
                    best_diff = diff;
                    best_pos = pos;
                    if (diff == 0) {
                        break;
                    }
                }
            }
            new_py_cursor = best_pos;
        }
        state->pinyin_ctx.setCursor(new_py_cursor);
        event.filter();
        UpdateUi(ic, state);
        return;
    }

    if (has_sentence) {
        event.filter();
        const std::size_t old_buf_size = state->sentence.Buffer().size();
        const bool clicked_prefix = click_bytes < py_start;
        const std::size_t raw_target =
            clicked_prefix
                ? std::min(click_bytes, prefix.size())
                : (click_bytes >= suffix_start ? prefix.size() + std::min(click_bytes - suffix_start, suffix.size())
                                               : prefix.size());
        if (!FlushRemainingPinyinToSentence(ic, state)) {
            return;
        }
        const std::size_t inserted =
            state->sentence.Buffer().size() >= old_buf_size ? (state->sentence.Buffer().size() - old_buf_size) : 0U;
        const std::size_t adjusted_target = clicked_prefix ? raw_target : (raw_target + inserted);
        const auto act = state->sentence.SetCursorBytes(adjusted_target);
        ApplySentenceAction(ic, state, act);
    }
}

bool ArongStudyEngine::HandleRawLettersOnSwitch(fcitx::InputContext *ic, ArongStudyState *state, bool uppercase) {
    if (ic == nullptr || state == nullptr || state->pinyin_ctx.empty()) {
        return false;
    }
    const std::string selected = state->pinyin_ctx.selectedSentence();
    const std::string &raw_input = state->pinyin_ctx.userInput();
    const std::size_t sel_len = std::min(state->pinyin_ctx.selectedLength(), raw_input.size());
    const std::string_view remaining_raw = std::string_view(raw_input).substr(sel_len);
    if (!IsPureLowerAsciiLetters(remaining_raw)) {
        return false;
    }
    const std::string english_part = uppercase ? ToUpperAscii(remaining_raw) : std::string(remaining_raw);
    if (!state->sentence.HasSentence() && sel_len == 0) {
        ResetAll(ic, state);
        ic->commitString(english_part);
        return true;
    }
    if (state->sentence.IsPendingAutoCommit()) {
        ApplySentenceAction(ic, state, state->sentence.CancelPending());
    }
    const std::string merged = selected + english_part;
    const auto act = state->sentence.InsertAtCursor(merged);
    if (!act.rejected) {
        state->pinyin_ctx.clear();
        state->last_cleared_sentence.reset();
    }
    ApplySentenceAction(ic, state, act);
    return true;
}

void ArongStudyEngine::TogglePassthroughMode(fcitx::InputContext *ic, ArongStudyState *state, bool show_osd) {
    if (ic == nullptr || state == nullptr) {
        return;
    }
    const bool active_sentence = IsSentenceModeActive();
    const bool has_pinyin = !state->pinyin_ctx.empty();
    const bool has_sentence = state->sentence.HasSentence();

    if (active_sentence) {
        if (has_pinyin) {
            if (!HandleRawLettersOnSwitch(ic, state, /*uppercase=*/false)) {
                state->transient_notice = "当前拼音含分隔或暂无法转英文；请用空格选词或 Esc 清除后再切换";
                UpdateUi(ic, state, true);
                return;
            }
            ic->updateUserInterface(fcitx::UserInterfaceComponent::StatusArea);
            EmitStatusIfChanged();
            return;
        }
        if (has_sentence) {
            state->transient_notice = "直接敲字母+Shift 句中插英文；Enter/Esc 结束本句后可切 EN";
            UpdateUi(ic, state, true);
            if (show_osd) {
                instance_->showCustomInputMethodInformation(ic, "句中不可切 EN");
            }
            return;
        }
        state->english_passthrough = !state->english_passthrough;
        if (show_osd) {
            instance_->showCustomInputMethodInformation(ic, state->english_passthrough ? "EN" : "EN译");
        }
        ic->updateUserInterface(fcitx::UserInterfaceComponent::StatusArea);
        EmitStatusIfChanged();
        return;
    }

    if (has_pinyin || has_sentence) {
        const std::string raw = BuildSafeCommitText(state, /*prefer_pinyin_candidate=*/false);
        ResetAll(ic, state);
        if (!raw.empty()) {
            ic->commitString(raw);
        }
    }
    state->english_passthrough = !state->english_passthrough;
    if (show_osd) {
        instance_->showCustomInputMethodInformation(ic, state->english_passthrough ? "EN" : "中");
    }
    ic->updateUserInterface(fcitx::UserInterfaceComponent::StatusArea);
    EmitStatusIfChanged();
}

std::string ArongStudyEngine::subModeLabelImpl(const fcitx::InputMethodEntry & /*entry*/, fcitx::InputContext &ic) {
    const auto *state = ic.propertyFor(&factory_);
    if (state != nullptr && state->english_passthrough) {
        return "EN";
    }
    if (!IsSentenceModeActive()) {
        return config_.sentence_translation ? "未配置" : "中";
    }
    return state != nullptr ? state->sentence.BarLabel(true) : "EN译";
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

void ArongStudyEngine::RefreshStartupLanguageCache(bool force) {
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(fcitx_config_path_, ec);
    if (ec) {
        cached_active_by_default_ = false;
        has_cached_fcitx_cfg_mtime_ = false;
        return;
    }
    if (!force && has_cached_fcitx_cfg_mtime_ && mtime == cached_fcitx_cfg_mtime_) {
        return;
    }
    cached_fcitx_cfg_mtime_ = mtime;
    has_cached_fcitx_cfg_mtime_ = true;
    cached_active_by_default_ = ReadFcitxActiveByDefault(fcitx_config_path_);
}

ArongStudyEngine::StatusSnapshot ArongStudyEngine::CollectStatusSnapshot() {
    auto *ic = ResolveTargetInputContext();
    std::string im = last_known_im_;
    bool active = last_known_active_;
    if (ic != nullptr && ic->hasFocus()) {
        im = instance_->inputMethod(ic);
        active = (im == dbus_contract::kInputMethodName);
        last_known_im_ = im;
        last_known_active_ = active;
    }
    if (im.empty()) {
        im = instance_->currentInputMethod();
        if (!im.empty()) {
            active = (im == dbus_contract::kInputMethodName);
        }
    }

    const ArongStudyState *state = ic != nullptr ? ic->propertyFor(&factory_) : nullptr;
    const bool api_ok = IsUsableApiConfig(config_);
    const bool active_sentence = config_.sentence_translation && api_ok;
    std::string output_mode = "en";
    std::string translation_state = "idle";

    if (active) {
        const bool en_pass = state != nullptr && state->english_passthrough;
        output_mode = en_pass ? "en" : "cn";
        if (config_.sentence_translation && !api_ok) {
            translation_state = "unconfigured";
        } else if (active_sentence) {
            translation_state = state != nullptr ? state->sentence.TranslationStateString() : "idle";
        }
    }

    std::string target_host;
    (void)openai_url::ParseHttpHost(config_.endpoint, target_host);
    const bool api_is_local = openai_url::IsDirectLocalUrl(config_.endpoint);

    StatusSnapshot snap;
    snap.active = active;
    snap.im = im.empty() ? "keyboard-us" : std::move(im);
    snap.output_mode = std::move(output_mode);
    snap.sentence_translation = config_.sentence_translation;
    snap.translation_state = std::move(translation_state);
    snap.prompt_preset = config_.prompt_id;
    snap.prompt_is_custom = !prompts::IsBuiltinPromptId(config_.prompt_id);
    snap.cet_gloss = config_.sentence_vocabulary;
    snap.schema = config_.schema;
    snap.shuangpin_schema = config_.shuangpin_schema;
    snap.fuzzy_pinyin = config_.fuzzy_pinyin;
    snap.api_configured = api_ok;
    snap.api_provider = config_.provider;
    snap.api_target_host = std::move(target_host);
    snap.api_is_local = api_is_local;
    snap.startup_active_by_default = cached_active_by_default_;
    return snap;
}

std::string ArongStudyEngine::BuildStatusJson() {
    RefreshStartupLanguageCache(false);
    const StatusSnapshot snap = CollectStatusSnapshot();
    const nlohmann::json j = {
        {"active", snap.active},
        {"im", snap.im},
        {"output_mode", snap.output_mode},
        {"sentence_translation", snap.sentence_translation},
        {"translation_state", snap.translation_state},
        {"prompt_preset", snap.prompt_preset},
        {"prompt_is_custom", snap.prompt_is_custom},
        {"cet_gloss", snap.cet_gloss},
        {"schema", snap.schema},
        {"shuangpin_schema", snap.shuangpin_schema},
        {"fuzzy_pinyin", snap.fuzzy_pinyin},
        {"api_configured", snap.api_configured},
        {"api_provider", snap.api_provider},
        {"api_target_host", snap.api_target_host},
        {"api_is_local", snap.api_is_local},
        {"startup_language", snap.startup_active_by_default ? "cn" : "en"},
    };
    return j.dump();
}

void ArongStudyEngine::EmitStatusIfChanged(bool force) {
    if (!dbus_object_ || !dbus_object_->isRegistered()) {
        return;
    }
    const StatusSnapshot snap = CollectStatusSnapshot();
    if (!force && has_emitted_status_ && snap == last_emitted_snapshot_) {
        return;
    }
    last_emitted_snapshot_ = snap;
    has_emitted_status_ = true;
    const nlohmann::json j = {
        {"active", snap.active},
        {"im", snap.im},
        {"output_mode", snap.output_mode},
        {"sentence_translation", snap.sentence_translation},
        {"translation_state", snap.translation_state},
        {"prompt_preset", snap.prompt_preset},
        {"prompt_is_custom", snap.prompt_is_custom},
        {"cet_gloss", snap.cet_gloss},
        {"schema", snap.schema},
        {"shuangpin_schema", snap.shuangpin_schema},
        {"fuzzy_pinyin", snap.fuzzy_pinyin},
        {"api_configured", snap.api_configured},
        {"api_provider", snap.api_provider},
        {"api_target_host", snap.api_target_host},
        {"api_is_local", snap.api_is_local},
        {"startup_language", snap.startup_active_by_default ? "cn" : "en"},
    };
    dbus_object_->EmitStateChanged(j.dump());
}

void ArongStudyEngine::DbusToggleInput() {
    auto *ic = ResolveTargetInputContext();
    if (ic != nullptr) {
        const std::string cur = instance_->inputMethod(ic);
        if (cur == dbus_contract::kInputMethodName) {
            instance_->deactivate();
            last_known_active_ = false;
        } else {
            instance_->setCurrentInputMethod(ic, dbus_contract::kInputMethodName, false);
            last_known_im_ = dbus_contract::kInputMethodName;
            last_known_active_ = true;
        }
    } else {
        instance_->toggle();
    }
    EmitStatusIfChanged(true);
}

void ArongStudyEngine::DbusToggleOutputMode() {
    if (auto *ic = ResolveTargetInputContext()) {
        const std::string cur = instance_->inputMethod(ic);
        if (cur != dbus_contract::kInputMethodName) {
            instance_->setCurrentInputMethod(ic, dbus_contract::kInputMethodName, false);
            last_known_im_ = dbus_contract::kInputMethodName;
            last_known_active_ = true;
            if (auto *state = ic->propertyFor(&factory_)) {
                state->english_passthrough = false;
            }
            ic->updateUserInterface(fcitx::UserInterfaceComponent::StatusArea);
            EmitStatusIfChanged(true);
            return;
        }
        if (auto *state = ic->propertyFor(&factory_)) {
            TogglePassthroughMode(ic, state, /*show_osd=*/false);
            EmitStatusIfChanged(true);
            return;
        }
    }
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
    RefreshStartupLanguageCache(true);
    if (config_.sentence_vocabulary) {
        if (!cet_dict_ || !cet_dict_->IsLoaded()) {
            auto dict = std::make_shared<CetDictionary>();
            if (dict->Open(DefaultCetDictPath())) {
                cet_dict_ = std::move(dict);
            }
        }
    } else if (cet_dict_) {
        // Release shared ownership so translator unmaps cet.bin once any in-flight job finishes.
        cet_dict_.reset();
    }
    ApplyConfigToIme();
    translator_.SetCetDictionary(cet_dict_);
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
