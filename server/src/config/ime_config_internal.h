#pragma once

// ime_config*.cpp 之间共享的内部声明：拆分前同在 ime_config.cpp 匿名命名空间里、
// 现在跨文件使用的配置状态、常量与辅助函数。只给 server/src/config/ime_config*.cpp 包含，
// 其他地方不要引用。

#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>
#include "config/ime_config.h"
#include "window/caret_state_indicator_policy.h"

namespace ime_config_detail
{
constexpr int kCandidateFontSizeMin = 12;
constexpr int kCandidateFontSizeMax = 32;
constexpr double kFloatingToolbarScaleMin = 0.75;
constexpr double kFloatingToolbarScaleMax = 1.5;
constexpr int kFloatingToolbarFontSizeMin = 16;
constexpr int kFloatingToolbarFontSizeMax = 28;
constexpr int kFloatingToolbarFontSizeDefault = 24;
constexpr int kFloatingToolbarAutoHideDelayMin = 1;
constexpr int kFloatingToolbarAutoHideDelayMax = 60;
constexpr int kFloatingToolbarAutoHideDelayDefault = 5;
constexpr int kEnglishMixedInputMinCharsMin = 1;
constexpr int kEnglishMixedInputMinCharsMax = 8;
constexpr int kEnglishMixedInputMinCharsDefault = 5;
constexpr int kEnglishMixedInputFirstPageCountMin = 1;
constexpr int kEnglishMixedInputFirstPageCountMax = 3;
constexpr int kEnglishMixedInputFirstPageCountDefault = 1;

// Config key ↔ engine rule bit. The key mirrors the enumerator name lowercased, so the
// only mapping to review is this table; the bit position lives in the enum itself.
struct FuzzyPinyinRuleKey
{
    const char *key;
    metasequoia::FuzzyPinyinRule rule;
};
constexpr FuzzyPinyinRuleKey kFuzzyPinyinRuleKeys[] = {
    {"fuzzy_z_zh", metasequoia::FuzzyPinyinRule::Z_ZH},
    {"fuzzy_c_ch", metasequoia::FuzzyPinyinRule::C_CH},
    {"fuzzy_s_sh", metasequoia::FuzzyPinyinRule::S_SH},
    {"fuzzy_n_l", metasequoia::FuzzyPinyinRule::N_L},
    {"fuzzy_f_h", metasequoia::FuzzyPinyinRule::F_H},
    {"fuzzy_r_l", metasequoia::FuzzyPinyinRule::R_L},
    {"fuzzy_an_ang", metasequoia::FuzzyPinyinRule::AN_ANG},
    {"fuzzy_en_eng", metasequoia::FuzzyPinyinRule::EN_ENG},
    {"fuzzy_in_ing", metasequoia::FuzzyPinyinRule::IN_ING},
    {"fuzzy_ian_iang", metasequoia::FuzzyPinyinRule::IAN_IANG},
    {"fuzzy_uan_uang", metasequoia::FuzzyPinyinRule::UAN_UANG},
};

class ConfigFileLock
{
  public:
    ConfigFileLock()
    {
        handle_ = CreateMutexW(nullptr, FALSE, L"Local\\ArongStudyIme.ConfigFile");
        if (handle_)
        {
            const DWORD result = WaitForSingleObject(handle_, 5000);
            locked_ = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
        }
    }

    ~ConfigFileLock()
    {
        if (locked_)
            ReleaseMutex(handle_);
        if (handle_)
            CloseHandle(handle_);
    }

    explicit operator bool() const
    {
        return locked_;
    }

  private:
    HANDLE handle_ = nullptr;
    bool locked_ = false;
};

SchemeType ParseScheme(const std::string &value);

// 安装包装入的本版出厂模板，以及上次合并时用的那份模板（升级基线）。
const char *const kConfigTemplateFileName = "config.default.toml";
const char *const kConfigBaselineFileName = "config.base.toml";

using TomlAssignmentVisitor =
    std::function<void(const std::string &section, const std::string &key, size_t value_begin, size_t value_end)>;

struct ConfigValueUpdate
{
    std::string section;
    std::string key;
    std::string value;
};

enum class ActiveInputMode
{
    Configured,
    Chinese,
    Japanese
};

inline InputStateShortcutValues DefaultInputStateShortcuts()
{
    InputStateShortcutValues values;
    const auto defaults = FanyImeInputStateShortcuts::Defaults();
    for (std::size_t i = 0; i < values.size(); ++i)
        values[i] = defaults[i];
    return values;
}

// Immutable configuration snapshot published atomically on reload/write so concurrent readers across
// UI, IPC worker, stats, and voice threads never observe half-mutated strings, vectors, or maps.
struct ImeConfigSnapshot
{
    std::string session_backend = "engine";
    SchemeType input_scheme = SchemeType::Quanpin;
    std::string input_mode = "chinese";
    std::string japanese_schema = "romaji";
    std::string character_set = "simplified";
    std::string default_ime_mode = "chinese";
    std::string ime_mode_scope = "app";
    bool switch_language_shift_enabled = true;
    bool switch_language_ctrl_enabled = false;
    bool switch_language_ctrl_alt_space_enabled = true;
    bool character_set_shortcut_enabled = true;
    InputStateShortcutValues input_state_shortcuts = DefaultInputStateShortcuts();
    int candidate_page_size = 6;
    std::string candidate_font = "Noto Sans SC";
    std::string candidate_english_font = "Segoe UI";
    std::string candidate_default_font = "Microsoft YaHei";
    std::vector<std::string> candidate_fallback_fonts = {"Noto Sans SC", "Microsoft YaHei"};
    int candidate_font_size = 18;
    int candidate_window_preedit_font_size = 15;
    std::string statistics_retention = "forever";
    std::string candidate_text_color = "auto";
    std::string shuangpin_schema = "xiaohe";
    std::string wubi_schema = "wubi86";
    bool wubi_mixed_pinyin = false;
    bool escape_keeps_selected_word = false;
    bool enter_learns_english_word = true;
    std::string wubi_z_mode = "off";
    bool wubi_four_code_auto_commit = true;
    bool wubi_fifth_code_top_commit = true;
    std::string shuangpin_preedit_mode = "shuangpin";
    std::string tsf_preedit_style = "raw";
    bool tsf_preedit_shuangpin_quanpin = false;
    bool candidate_window_preedit_shuangpin_quanpin = false;
    bool shuangpin_helpcode_direct = true;
    bool shuangpin_helpcode_trigger_backtick = false;
    bool shuangpin_helpcode_trigger_semicolon = true;
    bool shuangpin_helpcode_trigger_uppercase = false;
    bool shuangpin_mid_sentence_helpcode_enabled = false;
    bool shuangpin_mid_sentence_helpcode_backtick = true;
    bool shuangpin_mid_sentence_helpcode_semicolon = false;
    bool shuangpin_mid_sentence_helpcode_uppercase = false;
    bool shuangpin_direct_helpcode_enabled = false;
    bool shuangpin_direct_helpcode_slash = true;
    bool shuangpin_direct_helpcode_uppercase = false;
    std::string shuangpin_helpcode_schema = "lantian";
    std::string quanpin_helpcode_schema = "ziranma";
    bool show_shuangpin_helpcode_in_candidate_window = true;
    bool show_quanpin_helpcode_in_candidate_window = false;
    bool quanpin_autocorrect_transposition = false;
    bool quanpin_autocorrect_neighbor = false;
    bool quanpin_autocorrect_marker = true;
    std::uint32_t fuzzy_pinyin_rules = 0;
    bool fuzzy_pinyin_enabled = false;
    bool fuzzy_seeded = false;
    bool floating_toolbar_enabled = true;
    bool caret_state_indicator_enabled = false;
    bool caret_state_indicator_on_focus = false;
    std::string caret_state_indicator_position = FanyImeUi::kDefaultCaretStatePosition;
    FloatingToolbarItemsConfig floating_toolbar_items;
    double floating_toolbar_scale = 1.0;
    int floating_toolbar_font_size = kFloatingToolbarFontSizeDefault;
    bool floating_toolbar_auto_hide = false;
    int floating_toolbar_auto_hide_delay = kFloatingToolbarAutoHideDelayDefault;
    bool floating_toolbar_shadow = true;
    bool english_candidates_enabled = true;
    bool candidate_translations_enabled = false;
    int english_mixed_input_min_chars = kEnglishMixedInputMinCharsDefault;
    int english_mixed_input_first_page_count = kEnglishMixedInputFirstPageCountDefault;
    bool cloud_candidates_enabled = false;
    bool assoc_sentence_wordlattice = true;
    bool assoc_sentence_google = true;
    bool assoc_sentence_neural_desktop = false;
    bool assoc_sentence_neural_keyboard = true;
    bool assoc_sentence_show_next_on_duplicate = false;
    bool assoc_sentence_source_badge = false;
    bool assoc_sentence_collocation_enabled = false;
    std::string assoc_sentence_collocation_model;
    double assoc_sentence_collocation_weight = 1.0;
    int assoc_sentence_collocation_max_length = 6;
    int assoc_sentence_collocation_min_length = 2;
    double assoc_sentence_collocation_penalty = -14.0;
    double assoc_sentence_collocation_non_penalty = -6.0;
    double assoc_sentence_collocation_weak_penalty = -100.0;
    double assoc_sentence_collocation_rear_penalty = -18.0;
    bool emoji_mixed_input_enabled = false;
    bool kaomoji_mixed_input_enabled = false;
    bool symbol_mixed_input_enabled = false;
    bool radical_mode_enabled = false;
    bool quick_phrase_enabled = false;
    bool quick_phrase_candidates_enabled = false;
    bool quick_phrase_frequency_enabled = true;
    bool mixed_candidates_enabled = true;
    bool date_time_candidates_enabled = false;
    bool date_time_menu_enabled = true;
    bool date_time_mode_enabled = false;
    bool emoji_mode_enabled = false;
    bool kaomoji_mode_enabled = false;
    bool symbol_mode_enabled = false;
    bool jianpin_mode_enabled = false;
    bool y_mode_enabled = false;
    bool r_mode_enabled = false;
    bool v_mode_enabled = false;
    bool clipboard_history_enabled = false;
    bool language_bar_enabled = true;
    bool language_bar_show_ime_mode = true;
    bool language_bar_show_double_single_byte = true;
    bool language_bar_show_punctuation = true;
    bool paging_minus_equal_enabled = true;
    bool paging_comma_period_enabled = true;
    bool paging_brackets_enabled = false;
    bool paging_tab_enabled = true;
    bool paging_page_up_down_enabled = true;
    bool paging_mouse_wheel_enabled = false;
    bool candidate_arrow_navigation_enabled = true;
    bool candidate_horizontal_arrow_navigation_enabled = false;
    bool word_to_character_enabled = true;
    std::string word_to_character_keys = "brackets";
    bool smart_punctuation_enabled = false;
    bool smart_punctuation_space_convert_enabled = false;
    bool smart_punctuation_direct_digit_enabled = false;
    bool smart_punctuation_direct_letter_enabled = false;
    bool smart_punctuation_repeat_to_chinese_enabled = false;
    bool paired_punctuation_enabled = true;
    bool enumeration_comma_backslash_enabled = true;
    bool enumeration_comma_slash_enabled = true;
    std::string punctuation_lock = "follow";
    std::string candidate_window_layout = "horizontal";
    bool candidate_window_follow_cursor = true;
    bool candidate_window_fit_content = false;
    bool candidate_window_single_line = false;
    std::string candidate_skin = "fluent";
    std::string candidate_window_preedit_style = "pinyin";
    bool candidate_fixed_badge = true;
    std::string candidate_fixed_badge_style = "paperclip";
    std::string candidate_ai_badge_style = "robot";
    std::string settings_window_linger = "off";
    bool settings_launch_animation = true;
    std::string theme_mode = "system";
    std::string theme_settings = "follow";
    std::string theme_cand = "follow";
    std::string theme_ftb = "follow";
    std::string theme_menu = "follow";
    std::string theme_emoji = "follow";
    std::string theme_screen_keyboard = "follow";
    std::string theme_handwriting = "follow";
    std::string theme_voice = "follow";
    AiAssistantConfig ai_assistant;
    TencentTmtConfig tencent_tmt;
    CustomTranslationConfig custom_translation;
    NiuTransConfig niutrans;
    std::string translation_provider = "tencent";
    FrequencyAdjustmentConfig frequency_adjustment;
};

// Thread-safe snapshot accessors implemented in ime_config.cpp.
std::shared_ptr<const ImeConfigSnapshot> CurrentConfigSnapshot();
void PublishConfigSnapshot(std::shared_ptr<const ImeConfigSnapshot> snapshot);
std::shared_ptr<const ImeConfigSnapshot> UpdateConfigSnapshot(const std::function<void(ImeConfigSnapshot &)> &mutator);

// Hot lock-free atomics (also read by key thread, logger, stats pipe, and tests).
extern std::atomic<bool> g_configured_input_mode_japanese;
extern std::atomic<ActiveInputMode> g_active_input_mode;
extern std::atomic<bool> g_trilingual_cycle_enabled;
extern std::atomic_bool g_diagnostic_log_enabled;
extern std::atomic_bool g_tsf_diagnostic_log_enabled;
extern std::atomic_bool g_statistics_enabled;
extern std::atomic_bool g_sentence_translation_enabled;
extern std::atomic_bool g_sentence_vocabulary_enabled;
extern std::atomic_bool g_candidate_translation_show_pos;
extern std::atomic_bool g_candidate_translation_single_sense;
// Kept as atomics in ime_config_detail so test_engine_shuangpin_session.cpp can toggle them in memory safely.
extern std::atomic_bool g_shuangpin_helpcode_enabled;
extern std::atomic_bool g_quanpin_helpcode_enabled;

extern std::shared_mutex g_voice_input_mutex;
extern VoiceInputConfig g_voice_input; // guarded by g_voice_input_mutex
extern std::mutex g_network_proxy_mutex;
extern NetworkProxyConfig g_network_proxy; // guarded by g_network_proxy_mutex
extern std::filesystem::path g_config_path;

bool IsHelpcodeSchemaAvailable(const std::string &schema);
// ime_config_input.cpp：按用户选的行内预编辑样式、「双拼显示全拼」开关和当前方案算出 TSF 实际
// 使用的样式，写进 GlobalSettings。
void RefreshEffectiveTsfPreeditStyle();
void RefreshEffectiveTsfPreeditStyle(const ImeConfigSnapshot &snapshot);
// ime_config_shuangpin.cpp：内置方案直接返回 true；自定义方案重新读文件、解析并登记给引擎，
// 文件缺失或写错时返回 false，调用方据此回落到小鹤。
bool LoadShuangpinSchema(const std::string &schema);
VoiceInputConfig SnapshotVoiceInput();
bool IsValidCandidateSkinId(const std::string &skin);
bool IsValidCandidateFixedBadgeStyle(const std::string &style);
bool IsValidCandidateAiBadgeStyle(const std::string &style);
bool IsValidSettingsWindowLinger(const std::string &linger);
bool IsValidTranslationTargetLanguage(const std::string &language);
std::string AiAssistantTokenSlotKey(std::string_view provider);
// ime_config_services.cpp：按给定配置快照重建候选词翻译快照。改动 provider、腾讯云、
// 自定义翻译、小牛翻译或 AI 辅助服务商配置的地方，改完都要调一次。
void PublishTranslationConfig(const ImeConfigSnapshot &snapshot);
void RememberConfigWriteTime();
// 记下 ai_providers.json 当前的修改时间。本进程自己保存注册表后调用，免得把自己的写入当成外部变更重载。
void RememberProviderStoreWriteTime();

// ime_config_toml.cpp
std::string EscapeTomlBasicString(const std::string &value);
bool ReplaceTomlValuePreservingFormatting(std::string &text, const std::string &section, const std::string &key,
                                          const std::string &replacement);
bool InsertTomlValuePreservingFormatting(std::string &text, const std::string &section, const std::string &key,
                                         const std::string &value);
std::string ReadFileText(const std::filesystem::path &path);
bool WriteFileBytes(const std::filesystem::path &path, const std::string &text);
bool WriteFileTextAtomically(const std::filesystem::path &path, const std::string &text);
bool TomlTextIsParseable(const std::string &text);
void ForEachTomlAssignment(const std::string &text, const TomlAssignmentVisitor &visit);
std::string MakeTomlAssignmentId(const std::string &section, const std::string &key);
std::map<std::string, std::string> ParseTomlAssignments(const std::string &text);

// ime_config_credentials.cpp
bool IsCredentialKey(const std::string &key);
// 凭证键的 TOML 字面量换成密文字面量；非凭证键、占位符和已加密的值原样返回。DPAPI 失败返回 nullopt。
std::optional<std::string> ProtectCredentialLiteral(const std::string &key, const std::string &literal);
void RevealStoredCredentials(toml::table &tbl);
void ProtectPlaintextCredentials();

// ime_config_template.cpp
void RecoverLegacyAcpMangledConfig();
void SyncConfigWithInstalledTemplate();

// ime_config_write.cpp
bool WriteConfiguredValuesLocked(const std::vector<ConfigValueUpdate> &updates);
bool WriteConfiguredValues(const std::vector<ConfigValueUpdate> &updates);
bool WriteConfiguredValue(const std::string &section, const std::string &key, const std::string &replacement);
void NotifyImeServer(UINT windowMessage, const wchar_t *auxMessage, WPARAM wParam = 0);
} // namespace ime_config_detail
