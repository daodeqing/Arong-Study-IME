#include "window/caret_state_indicator_policy.h"
#include "window/candidate_view_model.h"
#include "ime_config.h"
#include "config/ime_config_internal.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "utils/common_utils.h"
#include "global/globals.h"
#include "clipboard/clipboard_history.h"
#include "engine/common/helpcode_utils.h"
#include "engine/core/data_path.h"
#include "engine/contracts/input_state_shortcuts.h"
#include "statistics/stats_store.h"
#include "cloud/sentence_translation.h"
#include "voice-input/voice_providers.h"

using namespace ime_config_detail;

namespace ime_config_detail
{
// A custom schema whose file was removed falls back to the default instead of loading an empty table.
bool IsHelpcodeSchemaAvailable(const std::string &schema)
{
    return HelpcodeUtils::is_helpcode_schema_available(metasequoia::data_directory(), schema);
}
} // namespace ime_config_detail

namespace
{
std::shared_mutex g_config_snapshot_mutex;
std::mutex g_config_writer_mutex;
std::shared_ptr<const ImeConfigSnapshot> g_config_snapshot = std::make_shared<ImeConfigSnapshot>();
std::atomic_bool g_clipboard_history_loaded{false};

std::mutex g_write_time_mutex;
std::optional<std::filesystem::file_time_type> g_config_last_write_time;
// ai_providers.json 的修改时间。服务商注册表不在 config.toml 里，只看 config.toml 的修改时间会漏掉它的变化。
std::optional<std::filesystem::file_time_type> g_provider_store_last_write_time;
bool g_provider_store_seen = false;

std::atomic_bool g_persist_asr_token_slot{false};
std::atomic_bool g_persist_polish_token_slot{false};
} // namespace

namespace ime_config_detail
{
std::atomic<bool> g_configured_input_mode_japanese{false};
std::atomic<ActiveInputMode> g_active_input_mode{ActiveInputMode::Configured};
std::atomic<bool> g_trilingual_cycle_enabled{false};
std::atomic_bool g_diagnostic_log_enabled{false};
std::atomic_bool g_tsf_diagnostic_log_enabled{false};
// 本机输入统计，默认关闭。关闭是整个统计链路的门控：线程收到帧也只丢弃，
// 不会创建 stats.db，这是隐私契约里可观察的那一半。
std::atomic_bool g_statistics_enabled{false};
std::atomic_bool g_sentence_translation_enabled{false};
std::atomic_bool g_sentence_vocabulary_enabled{false};
std::atomic_bool g_candidate_translation_show_pos{true};
std::atomic_bool g_candidate_translation_single_sense{false};
std::atomic_bool g_shuangpin_helpcode_enabled{false};
std::atomic_bool g_quanpin_helpcode_enabled{false};

// LoadImeConfig rewrites g_voice_input from the IPC worker thread while the voice control thread and the low-level
// keyboard hook read it, so every access goes through this process-local lock. Unlike ConfigFileLock it is never held
// across file I/O or IPC: a hook that blocks on a cross-process wait would stall typing system-wide.
std::shared_mutex g_voice_input_mutex;
VoiceInputConfig g_voice_input; // guarded by g_voice_input_mutex
std::mutex g_network_proxy_mutex;
NetworkProxyConfig g_network_proxy;
std::filesystem::path g_config_path;

std::shared_ptr<const ImeConfigSnapshot> CurrentConfigSnapshot()
{
    std::shared_lock<std::shared_mutex> lock(g_config_snapshot_mutex);
    return g_config_snapshot;
}

void PublishConfigSnapshot(std::shared_ptr<const ImeConfigSnapshot> snapshot)
{
    std::unique_lock<std::shared_mutex> lock(g_config_snapshot_mutex);
    g_config_snapshot = std::move(snapshot);
}

std::shared_ptr<const ImeConfigSnapshot> UpdateConfigSnapshot(const std::function<void(ImeConfigSnapshot &)> &mutator)
{
    std::lock_guard<std::mutex> write_lock(g_config_writer_mutex);
    auto next = std::make_shared<ImeConfigSnapshot>(*CurrentConfigSnapshot());
    mutator(*next);
    PublishConfigSnapshot(next);
    return next;
}

VoiceInputConfig SnapshotVoiceInput()
{
    std::shared_lock<std::shared_mutex> lock(g_voice_input_mutex);
    return g_voice_input;
}
} // namespace ime_config_detail

namespace
{
void PublishVoiceInput(VoiceInputConfig voice)
{
    std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
    g_voice_input = std::move(voice);
}
} // namespace

namespace ime_config_detail
{
bool IsValidCandidateSkinId(const std::string &skin)
{
    if (skin.empty() || skin.size() > 64 || !std::isalnum(static_cast<unsigned char>(skin.front())))
    {
        return false;
    }
    return std::all_of(skin.begin(), skin.end(), [](unsigned char ch) {
        return std::islower(ch) || std::isdigit(ch) || ch == '.' || ch == '_' || ch == '-';
    });
}

// 固定排位徽标样式白名单。存枚举名而非字面 emoji：TOML/日志/diff 里不出现图形字符，
// 日后新增样式只改这里和展示层的映射。
bool IsValidCandidateFixedBadgeStyle(const std::string &style)
{
    return style == "paperclip" || style == "pushpin" || style == "dot";
}

// AI 联想徽标样式白名单，理由同上：存 "robot"/"whale" 而不是字面 emoji。
// 直接查展示层的映射表，避免两份样式列表各自维护。
bool IsValidCandidateAiBadgeStyle(const std::string &style)
{
    return AiSuggestionBadgeGlyph(style) != nullptr;
}

bool IsValidSettingsWindowLinger(const std::string &linger)
{
    return linger == "off" || linger == "1m" || linger == "5m" || linger == "10m" || linger == "30m" ||
           linger == "60m" || linger == "forever";
}

bool IsValidTranslationTargetLanguage(const std::string &language)
{
    static constexpr std::string_view kLanguages[] = {"en", "fr", "ja", "es", "ru", "de", "ko", "th", "vi", "it"};
    return std::find(std::begin(kLanguages), std::end(kLanguages), language) != std::end(kLanguages);
}
} // namespace ime_config_detail

namespace
{
const std::vector<std::string_view> &AiAssistantProviders()
{
    return AiAssistant::ProviderStore::BuiltinProviderIds();
}

// 服务商已下线的旧默认模型。用户配置里残留这些值时按空槽位处理，跟随当前默认值。
bool IsRetiredAiAssistantDefaultModel(std::string_view provider, std::string_view model)
{
    return provider == "groq" && model == "llama-3.3-70b-versatile";
}
} // namespace

namespace ime_config_detail
{
std::string AiAssistantTokenSlotKey(std::string_view provider)
{
    const std::string id = VoiceInput::NormalizeProviderId(provider);
    for (const auto known : AiAssistantProviders())
    {
        if (id == known)
            return "token_" + id;
    }
    return {};
}
} // namespace ime_config_detail

namespace
{
template <typename Node> bool TomlFlexibleBool(const Node &node, bool fallback)
{
    if (const auto value = node.template value<bool>())
        return *value;
    if (const auto text = node.template value<std::string>())
    {
        std::string value = *text;
        for (char &ch : value)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (value == "true" || value == "1" || value == "yes" || value == "on")
            return true;
        if (value == "false" || value == "0" || value == "no" || value == "off")
            return false;
    }
    return fallback;
}
} // namespace

namespace ime_config_detail
{
void RememberConfigWriteTime()
{
    std::error_code error;
    const auto write_time = std::filesystem::last_write_time(g_config_path, error);
    if (!error)
    {
        std::lock_guard<std::mutex> lock(g_write_time_mutex);
        g_config_last_write_time = write_time;
    }
}

void RememberProviderStoreWriteTime()
{
    std::error_code error;
    const auto write_time = std::filesystem::last_write_time(AiAssistant::ProviderStore::StorePath(), error);
    std::lock_guard<std::mutex> lock(g_write_time_mutex);
    g_provider_store_last_write_time = error ? std::nullopt : std::optional(write_time);
    g_provider_store_seen = true;
}
} // namespace ime_config_detail

namespace
{
bool LoadImeConfig()
{
    ConfigFileLock lock;
    if (!lock)
        return false;
    try
    {
        // Read via the wide path and parse the text. toml::parse_file(g_config_path.string()) would run the
        // path through the ANSI code page; on a non-ASCII (e.g. Chinese) config path that corrupts it, and on
        // a code page that cannot represent the characters path::string() throws, crashing the process.
        std::ifstream input(g_config_path, std::ios::binary);
        if (!input)
            return false;
        const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        auto tbl = toml::parse(text);
        RevealStoredCredentials(tbl);

        // Parse into a fresh immutable snapshot and publish atomically under g_config_writer_mutex so
        // concurrent readers never observe half-updated strings, vectors, or maps.
        auto next_ptr = std::make_shared<ImeConfigSnapshot>();
        ImeConfigSnapshot &s = *next_ptr;

        const int page_size = tbl["appearance"]["page_size"].value_or(6);
        s.candidate_page_size = page_size >= 3 && page_size <= 9 ? page_size : 6;
        s.candidate_font = tbl["appearance"]["font"].value_or(std::string("Noto Sans SC"));
        if (s.candidate_font.empty())
            s.candidate_font = "Noto Sans SC";
        s.candidate_english_font = tbl["appearance"]["english_font"].value_or(std::string("Segoe UI"));
        if (s.candidate_english_font.empty())
            s.candidate_english_font = "Segoe UI";
        s.candidate_default_font = tbl["appearance"]["default_font"].value_or(std::string("Microsoft YaHei"));
        if (s.candidate_default_font.empty())
            s.candidate_default_font = "Microsoft YaHei";
        // Absence means an old profile; an explicit empty array means system fallback only.
        s.candidate_fallback_fonts = {s.candidate_font, s.candidate_default_font};
        if (const auto *fonts = tbl["appearance"]["fallback_fonts"].as_array())
        {
            s.candidate_fallback_fonts.clear();
            for (const auto &node : *fonts)
            {
                if (auto font = node.value<std::string>();
                    font && !font->empty() && font->size() <= 256 &&
                    !std::any_of(font->begin(), font->end(), [](unsigned char ch) { return ch < 32 || ch == 127; }) &&
                    std::find(s.candidate_fallback_fonts.begin(), s.candidate_fallback_fonts.end(), *font) ==
                        s.candidate_fallback_fonts.end())
                {
                    s.candidate_fallback_fonts.push_back(*font);
                    if (s.candidate_fallback_fonts.size() == 32)
                        break;
                }
            }
        }
        {
            const int font_size = tbl["appearance"]["font_size"].value_or(18);
            s.candidate_font_size =
                font_size >= kCandidateFontSizeMin && font_size <= kCandidateFontSizeMax ? font_size : 18;
        }
        {
            const int font_size = tbl["appearance"]["candidate_window_preedit_font_size"].value_or(15);
            s.candidate_window_preedit_font_size =
                font_size >= kCandidateFontSizeMin && font_size <= kCandidateFontSizeMax ? font_size : 15;
        }
        {
            const std::string color = tbl["appearance"]["cand_text_color"].value_or(std::string("auto"));
            s.candidate_text_color = color.empty() ? "auto" : color;
        }
        s.session_backend = tbl["input"]["session_backend"].value_or(std::string("engine"));
        s.input_scheme = ParseScheme(tbl["input"]["schema"].value_or(std::string("quanpin")));
        const std::string mode = tbl["input"]["mode"].value_or(std::string("chinese"));
        const std::string configured_mode = mode == "japanese" ? "japanese" : "chinese";
        const bool trilingual_cycle = tbl["keybindings"]["trilingual_cycle"].value_or(false);
        s.input_mode = configured_mode;
        {
            const std::string schema = tbl["input"]["japanese_schema"].value_or(std::string("romaji"));
            s.japanese_schema = schema == "romaji" ? schema : "romaji";
        }
        const std::string character_set = tbl["input"]["character_set"].value_or(std::string("simplified"));
        s.character_set = character_set == "traditional" ? "traditional" : "simplified";
        {
            const std::string default_mode = tbl["input"]["default_ime_mode"].value_or(std::string("chinese"));
            s.default_ime_mode = default_mode == "english" ? "english" : "chinese";
        }
        {
            const std::string scope = tbl["input"]["ime_mode_scope"].value_or(std::string("app"));
            s.ime_mode_scope = scope == "global" ? "global" : "app";
        }
        {
            // 自定义方案每次加载配置都重读文件；文件删了或写错就回落小鹤，而不是带着半张表输入。
            const std::string schema = tbl["input"]["shuangpin_schema"].value_or(std::string("xiaohe"));
            s.shuangpin_schema = LoadShuangpinSchema(schema) ? schema : "xiaohe";
        }
        s.wubi_schema = tbl["input"]["wubi_schema"].value_or(std::string("wubi86"));
        s.wubi_mixed_pinyin = tbl["input"]["wubi_mixed_pinyin"].value_or(false);
        s.escape_keeps_selected_word = tbl["input"]["escape_keeps_selected_word"].value_or(false);
        s.enter_learns_english_word = tbl["input"]["enter_learns_english_word"].value_or(true);
        const std::string z_mode = tbl["input"]["wubi_z_mode"].value_or(std::string("off"));
        s.wubi_z_mode = z_mode == "wildcard" ? "wildcard" : "off";
        s.wubi_four_code_auto_commit = tbl["input"]["wubi_four_code_auto_commit"].value_or(true);
        s.wubi_fifth_code_top_commit = tbl["input"]["wubi_fifth_code_top_commit"].value_or(true);
        s.shuangpin_preedit_mode = tbl["input"]["shuangpin_preedit_mode"].value_or(std::string("shuangpin"));
        const bool shuangpin_helpcode = tbl["helpcode"]["shuangpin_helpcode"].value_or(false);
        s.shuangpin_helpcode_direct = tbl["helpcode"]["shuangpin_helpcode_direct"].value_or(true);
        s.shuangpin_helpcode_trigger_backtick = tbl["helpcode"]["shuangpin_helpcode_trigger_backtick"].value_or(false);
        s.shuangpin_helpcode_trigger_semicolon = tbl["helpcode"]["shuangpin_helpcode_trigger_semicolon"].value_or(true);
        s.shuangpin_helpcode_trigger_uppercase =
            tbl["helpcode"]["shuangpin_helpcode_trigger_uppercase"].value_or(false);
        // 三个都关是合法状态（句中辅助码把最后一个键拿走了），不补默认：补出来的键可能正被句中辅助码占着。
        s.shuangpin_mid_sentence_helpcode_enabled = tbl["helpcode"]["shuangpin_mid_sentence_helpcode"].value_or(false);
        s.shuangpin_mid_sentence_helpcode_backtick =
            tbl["helpcode"]["shuangpin_mid_sentence_helpcode_backtick"].value_or(true);
        s.shuangpin_mid_sentence_helpcode_semicolon =
            tbl["helpcode"]["shuangpin_mid_sentence_helpcode_semicolon"].value_or(false);
        s.shuangpin_mid_sentence_helpcode_uppercase =
            tbl["helpcode"]["shuangpin_mid_sentence_helpcode_uppercase"].value_or(false);
        s.shuangpin_direct_helpcode_enabled = tbl["helpcode"]["shuangpin_direct_helpcode"].value_or(false);
        s.shuangpin_direct_helpcode_slash = tbl["helpcode"]["shuangpin_direct_helpcode_slash"].value_or(true);
        s.shuangpin_direct_helpcode_uppercase = tbl["helpcode"]["shuangpin_direct_helpcode_uppercase"].value_or(false);
        // 至少留一个（设置页取消不掉最后一个）；手改成两个都关时按默认的 / 生效，不改写配置文件。
        if (!s.shuangpin_direct_helpcode_slash && !s.shuangpin_direct_helpcode_uppercase)
        {
            s.shuangpin_direct_helpcode_slash = true;
        }
        // 两者互斥（设置页开一个会关另一个）。互斥之前存下的配置可能两个都开着，那时实际生效的本来就是
        // 直接辅助码；这里只在内存里把句中辅助码视为关闭，让设置页显示与行为一致，不改写用户的配置文件。
        if (s.shuangpin_direct_helpcode_enabled)
        {
            s.shuangpin_mid_sentence_helpcode_enabled = false;
        }
        const bool quanpin_helpcode = tbl["helpcode"]["quanpin_helpcode"].value_or(false);
        const std::string shuangpin_helpcode_schema =
            tbl["helpcode"]["shuangpin_helpcode_schema"].value_or(std::string("lantian"));
        s.shuangpin_helpcode_schema =
            IsHelpcodeSchemaAvailable(shuangpin_helpcode_schema) ? shuangpin_helpcode_schema : "lantian";
        const std::string quanpin_helpcode_schema =
            tbl["helpcode"]["quanpin_helpcode_schema"].value_or(std::string("ziranma"));
        s.quanpin_helpcode_schema =
            IsHelpcodeSchemaAvailable(quanpin_helpcode_schema) ? quanpin_helpcode_schema : "lantian";
        s.show_shuangpin_helpcode_in_candidate_window =
            tbl["helpcode"]["show_sp_helpcode_in_candidate_window"].value_or(true);
        s.show_quanpin_helpcode_in_candidate_window =
            tbl["helpcode"]["show_qp_helpcode_in_candidate_window"].value_or(false);
        s.quanpin_autocorrect_transposition = tbl["quanpin"]["autocorrect_transposition"].value_or(false);
        s.quanpin_autocorrect_neighbor = tbl["quanpin"]["autocorrect_neighbor"].value_or(false);
        s.quanpin_autocorrect_marker = tbl["quanpin"]["autocorrect_marker"].value_or(true);
        s.fuzzy_pinyin_enabled = tbl["input"]["fuzzy_pinyin"].value_or(false);
        s.fuzzy_seeded = tbl["input"]["fuzzy_seeded"].value_or(false);
        s.fuzzy_pinyin_rules = 0;
        for (const auto &entry : kFuzzyPinyinRuleKeys)
        {
            if (tbl["input"][entry.key].value_or(false))
                s.fuzzy_pinyin_rules |= static_cast<std::uint32_t>(entry.rule);
        }
        s.floating_toolbar_enabled = tbl["general"]["floating_toolbar"].value_or(true);
        s.caret_state_indicator_enabled = tbl["general"]["caret_state_indicator"].value_or(false);
        s.caret_state_indicator_on_focus = tbl["general"]["caret_state_indicator_on_focus"].value_or(false);
        s.caret_state_indicator_position = tbl["general"]["caret_state_indicator_position"].value_or(
            std::string(FanyImeUi::kDefaultCaretStatePosition));
        if (!FanyImeUi::IsValidCaretStatePosition(s.caret_state_indicator_position))
            s.caret_state_indicator_position = FanyImeUi::kDefaultCaretStatePosition;
        // Read the old candidate-only key as a migration fallback. New writes
        // use the unified key.
        const bool diagnostic_log = tbl["general"]["diagnostic_log"].value_or(
            tbl["general"]["candidate_window_diagnostic_log"].value_or(false));
        const bool tsf_diagnostic_log = tbl["general"]["tsf_diagnostic_log"].value_or(false);
        const bool statistics_enabled = tbl["statistics"]["enabled"].value_or(false);
        {
            // 读侧对缺键与非法值一律回落 forever：一个手写坏值不能让自动清理误删数据。
            const std::string retention = tbl["statistics"]["retention"].value_or(std::string("forever"));
            MsimeStats::Retention parsed = MsimeStats::Retention::Forever;
            s.statistics_retention = MsimeStats::ParseRetention(retention, parsed) ? retention : "forever";
        }
        s.floating_toolbar_items.fullwidth = tbl["general"]["floating_toolbar_fullwidth"].value_or(true);
        s.floating_toolbar_items.punctuation = tbl["general"]["floating_toolbar_punctuation"].value_or(true);
        s.floating_toolbar_items.character_set = tbl["general"]["floating_toolbar_character_set"].value_or(true);
        s.floating_toolbar_items.emoji = tbl["general"]["floating_toolbar_emoji"].value_or(false);
        s.floating_toolbar_items.screen_keyboard = tbl["general"]["floating_toolbar_screen_keyboard"].value_or(false);
        s.floating_toolbar_items.settings = tbl["general"]["floating_toolbar_settings"].value_or(true);
        {
            const double scale = tbl["general"]["floating_toolbar_scale"].value_or(1.0);
            s.floating_toolbar_scale =
                scale >= kFloatingToolbarScaleMin && scale <= kFloatingToolbarScaleMax ? scale : 1.0;
            const int font_size =
                tbl["general"]["floating_toolbar_font_size"].value_or(kFloatingToolbarFontSizeDefault);
            s.floating_toolbar_font_size =
                font_size >= kFloatingToolbarFontSizeMin && font_size <= kFloatingToolbarFontSizeMax
                    ? font_size
                    : kFloatingToolbarFontSizeDefault;
            s.floating_toolbar_auto_hide = tbl["general"]["floating_toolbar_auto_hide"].value_or(false);
            const int auto_hide_delay =
                tbl["general"]["floating_toolbar_auto_hide_delay"].value_or(kFloatingToolbarAutoHideDelayDefault);
            s.floating_toolbar_auto_hide_delay = auto_hide_delay >= kFloatingToolbarAutoHideDelayMin &&
                                                         auto_hide_delay <= kFloatingToolbarAutoHideDelayMax
                                                     ? auto_hide_delay
                                                     : kFloatingToolbarAutoHideDelayDefault;
            s.floating_toolbar_shadow = tbl["general"]["floating_toolbar_shadow"].value_or(true);
        }
        const bool sentence_translation = tbl["general"]["sentence_translation"].value_or(false);
        const bool sentence_vocabulary = tbl["general"]["sentence_vocabulary"].value_or(false);
        s.english_candidates_enabled = tbl["general"]["cn_en_mixed_input"].value_or(true);
        s.candidate_translations_enabled = tbl["general"]["candidate_translations"].value_or(false);
        const bool candidate_translation_show_pos = tbl["general"]["candidate_translation_show_pos"].value_or(true);
        const bool candidate_translation_single_sense =
            tbl["general"]["candidate_translation_single_sense"].value_or(false);
        {
            const int min_chars =
                tbl["general"]["cn_en_mixed_input_min_chars"].value_or(kEnglishMixedInputMinCharsDefault);
            s.english_mixed_input_min_chars =
                min_chars >= kEnglishMixedInputMinCharsMin && min_chars <= kEnglishMixedInputMinCharsMax
                    ? min_chars
                    : kEnglishMixedInputMinCharsDefault;
        }
        {
            const int count =
                tbl["general"]["cn_en_mixed_input_first_page_count"].value_or(kEnglishMixedInputFirstPageCountDefault);
            s.english_mixed_input_first_page_count =
                count >= kEnglishMixedInputFirstPageCountMin && count <= kEnglishMixedInputFirstPageCountMax
                    ? count
                    : kEnglishMixedInputFirstPageCountDefault;
        }
        s.cloud_candidates_enabled = tbl["general"]["cloud_candidates"].value_or(false);
        s.assoc_sentence_wordlattice = tbl["association"]["sentence_wordlattice"].value_or(true);
        s.assoc_sentence_google = tbl["association"]["sentence_google"].value_or(true);
        s.assoc_sentence_neural_desktop = tbl["association"]["sentence_neural_desktop"].value_or(false);
        s.assoc_sentence_neural_keyboard = tbl["association"]["sentence_neural_keyboard"].value_or(true);
        s.assoc_sentence_show_next_on_duplicate = tbl["association"]["sentence_show_next_on_duplicate"].value_or(false);
        s.assoc_sentence_collocation_enabled = tbl["association"]["sentence_collocation_enabled"].value_or(false);
        s.assoc_sentence_collocation_model = tbl["association"]["sentence_collocation_model"].value_or(std::string());
        s.assoc_sentence_collocation_weight = tbl["association"]["sentence_collocation_weight"].value_or(1.0);
        s.assoc_sentence_collocation_max_length = tbl["association"]["sentence_collocation_max_length"].value_or(6);
        s.assoc_sentence_collocation_min_length = tbl["association"]["sentence_collocation_min_length"].value_or(2);
        s.assoc_sentence_collocation_penalty = tbl["association"]["sentence_collocation_penalty"].value_or(-14.0);
        s.assoc_sentence_collocation_non_penalty =
            tbl["association"]["sentence_collocation_non_penalty"].value_or(-6.0);
        s.assoc_sentence_collocation_weak_penalty =
            tbl["association"]["sentence_collocation_weak_penalty"].value_or(-100.0);
        s.assoc_sentence_collocation_rear_penalty =
            tbl["association"]["sentence_collocation_rear_penalty"].value_or(-18.0);
        s.assoc_sentence_source_badge = tbl["association"]["sentence_source_badge"].value_or(false);
        s.emoji_mixed_input_enabled = tbl["general"]["emoji_mixed_input"].value_or(false);
        s.kaomoji_mixed_input_enabled = tbl["general"]["kaomoji_mixed_input"].value_or(false);
        s.symbol_mixed_input_enabled = tbl["general"]["symbol_mixed_input"].value_or(false);
        // 改名前的 unicode_mode 作迁移兜底；升级合并已把它搬到新键，新写入只用新键。
        s.radical_mode_enabled =
            tbl["utility"]["radical_mode"].value_or(tbl["utility"]["unicode_mode"].value_or(false));
        s.quick_phrase_enabled = tbl["utility"]["quick_phrase"].value_or(false);
        s.quick_phrase_candidates_enabled = tbl["utility"]["quick_phrase_candidates"].value_or(false);
        s.quick_phrase_frequency_enabled = tbl["utility"]["quick_phrase_frequency"].value_or(true);
        s.mixed_candidates_enabled = tbl["utility"]["mixed_candidates"].value_or(true);
        s.date_time_candidates_enabled = tbl["utility"]["date_time_candidates"].value_or(false);
        s.date_time_menu_enabled = tbl["utility"]["date_time_menu"].value_or(true);
        s.date_time_mode_enabled = tbl["utility"]["date_time_mode"].value_or(false);
        s.emoji_mode_enabled = tbl["utility"]["emoji_mode"].value_or(false);
        s.kaomoji_mode_enabled = tbl["utility"]["kaomoji_mode"].value_or(false);
        s.symbol_mode_enabled = tbl["utility"]["symbol_mode"].value_or(false);
        s.jianpin_mode_enabled = tbl["utility"]["jianpin_mode"].value_or(false);
        s.y_mode_enabled = tbl["utility"]["y_mode"].value_or(false);
        s.r_mode_enabled = tbl["utility"]["r_mode"].value_or(false);
        s.v_mode_enabled = tbl["utility"]["v_mode"].value_or(false);
        s.clipboard_history_enabled = TomlFlexibleBool(tbl["utility"]["clipboard_history"], false);
        s.language_bar_enabled = tbl["language_bar"]["enabled"].value_or(true);
        s.language_bar_show_ime_mode = tbl["language_bar"]["show_ime_mode"].value_or(true);
        s.language_bar_show_double_single_byte = tbl["language_bar"]["show_double_single_byte"].value_or(true);
        s.language_bar_show_punctuation = tbl["language_bar"]["show_punctuation"].value_or(true);
        const auto legacy_paging_mode = tbl["general"]["paging_mode"].value<std::string>();
        s.paging_minus_equal_enabled =
            tbl["general"]["paging_minus_equal"].value_or(!legacy_paging_mode || *legacy_paging_mode == "-/=");
        s.paging_comma_period_enabled =
            tbl["general"]["paging_comma_period"].value_or(legacy_paging_mode ? *legacy_paging_mode == ",/." : true);
        s.paging_brackets_enabled = tbl["general"]["paging_brackets"].value_or(false);
        s.paging_tab_enabled =
            tbl["general"]["paging_tab"].value_or(legacy_paging_mode ? *legacy_paging_mode == "Shift+Tab/Tab" : true);
        s.paging_page_up_down_enabled = tbl["general"]["paging_page_up_down"].value_or(true);
        s.paging_mouse_wheel_enabled = tbl["general"]["paging_mouse_wheel"].value_or(false);
        s.candidate_arrow_navigation_enabled = tbl["general"]["candidate_arrow_navigation"].value_or(true);
        s.candidate_horizontal_arrow_navigation_enabled =
            tbl["general"]["candidate_horizontal_arrow_navigation"].value_or(false);
        s.word_to_character_enabled = tbl["input"]["word_to_character"].value_or(true);
        s.word_to_character_keys = tbl["input"]["word_to_character_keys"].value_or(std::string("brackets"));
        if (s.word_to_character_keys != "minus_equal")
            s.word_to_character_keys = "brackets";
        if ((s.word_to_character_keys == "brackets" ? s.paging_brackets_enabled : s.paging_minus_equal_enabled) &&
            s.word_to_character_enabled)
        {
            s.word_to_character_enabled = false;
        }
        s.smart_punctuation_enabled = tbl["input"]["smart_punctuation"].value_or(false);
        s.smart_punctuation_space_convert_enabled = tbl["input"]["smart_punctuation_space_convert"].value_or(false);
        s.smart_punctuation_direct_digit_enabled = tbl["input"]["smart_punctuation_direct_digit"].value_or(false);
        s.smart_punctuation_direct_letter_enabled = tbl["input"]["smart_punctuation_direct_letter"].value_or(false);
        s.smart_punctuation_repeat_to_chinese_enabled =
            tbl["input"]["smart_punctuation_repeat_to_chinese"].value_or(false);
        s.paired_punctuation_enabled = tbl["input"]["paired_punctuation"].value_or(true);
        s.enumeration_comma_backslash_enabled = tbl["input"]["enumeration_comma_backslash"].value_or(true);
        s.enumeration_comma_slash_enabled = tbl["input"]["enumeration_comma_slash"].value_or(true);
        // 至少留一个出顿号的键：手改成两个都关时按默认处理。
        if (!s.enumeration_comma_backslash_enabled && !s.enumeration_comma_slash_enabled)
        {
            s.enumeration_comma_backslash_enabled = true;
            s.enumeration_comma_slash_enabled = true;
        }
        {
            const std::string punctuation_lock = tbl["input"]["punctuation_lock"].value_or(std::string("follow"));
            s.punctuation_lock =
                punctuation_lock == "chinese" || punctuation_lock == "english" ? punctuation_lock : "follow";
        }
        {
            // Prefer explicit bool keys; fall back to legacy switch_language array.
            const auto legacy = tbl["keybindings"]["switch_language"].as_array();
            bool legacy_shift = true;
            bool legacy_ctrl_alt_space = true;
            if (legacy)
            {
                legacy_shift = false;
                legacy_ctrl_alt_space = false;
                for (const auto &item : *legacy)
                {
                    const auto value = item.value<std::string>();
                    if (!value)
                        continue;
                    if (*value == "Shift")
                        legacy_shift = true;
                    else if (*value == "Ctrl+Alt+Space" || *value == "Ctrl+Space")
                        legacy_ctrl_alt_space = true;
                }
            }
            s.switch_language_shift_enabled = tbl["keybindings"]["switch_language_shift"].value_or(legacy_shift);
            s.switch_language_ctrl_enabled = tbl["keybindings"]["switch_language_ctrl"].value_or(false);
            s.switch_language_ctrl_alt_space_enabled =
                tbl["keybindings"]["switch_language_ctrl_alt_space"].value_or(legacy_ctrl_alt_space);
            s.character_set_shortcut_enabled = tbl["keybindings"]["toggle_character_set_ctrl_shift_f"].value_or(true);
            for (std::size_t i = 0; i < s.input_state_shortcuts.size(); ++i)
            {
                const auto &definition = FanyImeInputStateShortcuts::Definitions[i];
                const auto value = tbl["keybindings"][definition.key];
                s.input_state_shortcuts[i] = value ? value.value_or(std::string(FanyImeKeyChord::InvalidValue))
                                                   : std::string(definition.defaultBinding);
            }
        }
        {
            const std::string freq_mode = tbl["frequency_adjustment"]["mode"].value_or(std::string("promote"));
            s.frequency_adjustment.mode = freq_mode == "disabled" || freq_mode == "pin" || freq_mode == "halve" ||
                                                  freq_mode == "linear" || freq_mode == "promote"
                                              ? freq_mode
                                              : "promote";
            const int trigger = tbl["frequency_adjustment"]["trigger_count"].value_or(1);
            const int step = tbl["frequency_adjustment"]["linear_step"].value_or(1);
            s.frequency_adjustment.trigger_count = trigger >= 1 && trigger <= 10 ? trigger : 1;
            s.frequency_adjustment.linear_step = step >= 1 && step <= 10 ? step : 1;
        }
        const std::string layout = tbl["appearance"]["candidate_window_layout"].value_or(std::string("horizontal"));
        s.candidate_window_layout = layout == "vertical" ? "vertical" : "horizontal";
        s.candidate_window_follow_cursor = tbl["appearance"]["candidate_window_follow_cursor"].value_or(true);
        s.candidate_window_fit_content = tbl["appearance"]["candidate_window_fit_content"].value_or(false);
        s.candidate_window_single_line = tbl["appearance"]["candidate_window_single_line"].value_or(false);
        const std::string skin = tbl["appearance"]["candidate_skin"].value_or(std::string("fluent"));
        s.candidate_skin = IsValidCandidateSkinId(skin) ? skin : "fluent";
        {
            const std::string preedit_style =
                tbl["appearance"]["candidate_window_preedit_style"].value_or(std::string("pinyin"));
            s.candidate_window_preedit_style = preedit_style == "empty" ? "empty" : "pinyin";
        }
        s.candidate_window_preedit_shuangpin_quanpin =
            tbl["appearance"]["candidate_window_preedit_shuangpin_quanpin"].value_or(false);
        s.candidate_fixed_badge = tbl["appearance"]["candidate_fixed_badge"].value_or(true);
        {
            // 非法样式一律回退到默认徽标，避免手改配置后出现无法删除的畸形标记
            const std::string badge_style =
                tbl["appearance"]["candidate_fixed_badge_style"].value_or(std::string("paperclip"));
            s.candidate_fixed_badge_style = IsValidCandidateFixedBadgeStyle(badge_style) ? badge_style : "paperclip";
        }
        {
            // 同上：非法值回退到出厂 🤖，AI 候选不会因此失去来源标识
            const std::string ai_badge_style =
                tbl["appearance"]["candidate_ai_badge_style"].value_or(std::string("robot"));
            s.candidate_ai_badge_style = IsValidCandidateAiBadgeStyle(ai_badge_style) ? ai_badge_style : "robot";
        }
        {
            const std::string linger = tbl["appearance"]["settings_window_linger"].value_or(std::string("off"));
            s.settings_window_linger = IsValidSettingsWindowLinger(linger) ? linger : "off";
        }
        s.settings_launch_animation = tbl["appearance"]["settings_launch_animation"].value_or(true);
        {
            const std::string theme_mode = tbl["appearance"]["theme_mode"].value_or(std::string("system"));
            if (theme_mode == "light" || theme_mode == "system" || theme_mode == "auto")
                s.theme_mode = theme_mode == "auto" ? "system" : theme_mode;
            else
                s.theme_mode = "dark";
        }
        auto normalize_surface = [](const std::string &value) -> std::string {
            if (value == "light" || value == "dark" || value == "follow")
                return value;
            return "follow";
        };
        s.theme_settings = normalize_surface(tbl["appearance"]["theme_settings"].value_or(std::string("follow")));
        s.theme_cand = normalize_surface(tbl["appearance"]["theme_cand"].value_or(std::string("follow")));
        s.theme_ftb = normalize_surface(tbl["appearance"]["theme_ftb"].value_or(std::string("follow")));
        s.theme_menu = normalize_surface(tbl["appearance"]["theme_menu"].value_or(std::string("follow")));
        s.theme_emoji = normalize_surface(tbl["appearance"]["theme_emoji"].value_or(std::string("follow")));
        s.theme_screen_keyboard =
            normalize_surface(tbl["appearance"]["theme_screen_keyboard"].value_or(std::string("follow")));
        s.theme_handwriting = normalize_surface(tbl["appearance"]["theme_handwriting"].value_or(std::string("follow")));
        s.theme_voice = normalize_surface(tbl["appearance"]["theme_voice"].value_or(std::string("follow")));
        {
            const std::string tsf_preedit_style = tbl["appearance"]["tsf_preedit_style"].value_or(
                tbl["input"]["tsf_preedit_style"].value_or(std::string("raw")));
            s.tsf_preedit_style = GlobalSettings::normalizeTsfPreeditStyle(tsf_preedit_style);
            s.tsf_preedit_shuangpin_quanpin = tbl["appearance"]["tsf_preedit_shuangpin_quanpin"].value_or(false);
        }
        // Parse into a local and publish it in one step, so readers never observe half-rewritten strings or maps.
        VoiceInputConfig voice;
        voice.enabled = tbl["voice_input"]["voice_input"].value_or(false);
        voice.hotkey_ralt = tbl["voice_input"]["hotkey_ralt"].value_or(true);
        voice.hotkey_ctrl_f9 = tbl["voice_input"]["hotkey_ctrl_f9"].value_or(true);
        voice.hotkey_ctrl_win = tbl["voice_input"]["hotkey_ctrl_win"].value_or(false);
        voice.hotkey_rctrl_ralt = tbl["voice_input"]["hotkey_rctrl_ralt"].value_or(false);
        voice.hotkey_hold_space_lock = tbl["voice_input"]["hotkey_hold_space_lock"].value_or(true);
        voice.asr_provider = tbl["voice_input"]["asr_provider"].value_or(std::string("doubao"));
        voice.asr_app_key = tbl["voice_input"]["asr_app_key"].value_or(std::string());
        voice.doubao_auth_mode = VoiceInput::NormalizeDoubaoAuthMode(
            tbl["voice_input"]["doubao_auth_mode"].value_or(std::string()), voice.asr_app_key);
        voice.asr_token = tbl["voice_input"]["asr_token"].value_or(std::string());
        for (const auto provider : VoiceInput::AsrProviders())
        {
            const std::string id(provider);
            voice.asr_tokens[id] =
                VoiceInput::UsableToken(tbl["voice_input"][VoiceInput::AsrTokenSlotKey(id)].value_or(std::string()));
        }
        {
            const std::string provider = VoiceInput::NormalizeProviderId(voice.asr_provider);
            std::string &stored = voice.asr_tokens[provider];
            if (VoiceInput::IsPlaceholderToken(stored) && !VoiceInput::IsPlaceholderToken(voice.asr_token))
            {
                stored = voice.asr_token;
                g_persist_asr_token_slot.store(true, std::memory_order_relaxed);
            }
            voice.asr_token = stored;
        }
        voice.asr_endpoint = tbl["voice_input"]["asr_endpoint"].value_or(
            voice.asr_provider == "doubao" ? std::string("wss://openspeech.bytedance.com/api/v3/sauc/bigmodel_async")
                                           : std::string("https://api.siliconflow.cn/v1/audio/transcriptions"));
        if (voice.asr_provider == "doubao" &&
            voice.asr_endpoint == "https://api.siliconflow.cn/v1/audio/transcriptions")
        {
            voice.asr_endpoint = "wss://openspeech.bytedance.com/api/v3/sauc/bigmodel_async";
        }
        voice.asr_resource_id =
            tbl["voice_input"]["asr_resource_id"].value_or(std::string("volc.seedasr.sauc.duration"));
        voice.doubao_enable_itn = tbl["voice_input"]["doubao_enable_itn"].value_or(true);
        voice.doubao_enable_punc = tbl["voice_input"]["doubao_enable_punc"].value_or(true);
        voice.doubao_enable_ddc = tbl["voice_input"]["doubao_enable_ddc"].value_or(false);
        voice.doubao_boosting_table_id = tbl["voice_input"]["doubao_boosting_table_id"].value_or(std::string());
        voice.asr_model = tbl["voice_input"]["asr_model"].value_or(std::string());
        voice.polish_provider = tbl["voice_input"]["polish_provider"].value_or(std::string("deepseek"));
        voice.polish_token = tbl["voice_input"]["polish_token"].value_or(std::string());
        for (const auto provider : VoiceInput::PolishProviders())
        {
            const std::string id(provider);
            voice.polish_tokens[id] =
                VoiceInput::UsableToken(tbl["voice_input"][VoiceInput::PolishTokenSlotKey(id)].value_or(std::string()));
        }
        {
            const std::string provider = VoiceInput::NormalizeProviderId(voice.polish_provider);
            std::string &stored = voice.polish_tokens[provider];
            if (VoiceInput::IsPlaceholderToken(stored) && !VoiceInput::IsPlaceholderToken(voice.polish_token))
            {
                stored = voice.polish_token;
                g_persist_polish_token_slot.store(true, std::memory_order_relaxed);
            }
            voice.polish_token = stored;
        }
        voice.polish_endpoint =
            tbl["voice_input"]["polish_endpoint"].value_or(std::string("https://api.deepseek.com/chat/completions"));
        voice.polish_model = tbl["voice_input"]["polish_model"].value_or(std::string("deepseek-v4-flash"));
        voice.polish_thinking = tbl["voice_input"]["polish_thinking"].value_or(std::string("disabled"));
        if (!VoiceInput::IsValidThinkingLevel(voice.polish_thinking))
            voice.polish_thinking = "disabled";
        voice.polish_prompt = tbl["voice_input"]["polish_prompt"].value_or(std::string());
        voice.polish_prompt_id = tbl["voice_input"]["polish_prompt_id"].value_or(std::string("cleanup"));
        if (voice.polish_prompt_id == "custom")
            voice.polish_prompt_id = "custom_1";
        if (voice.polish_prompt_id != "cleanup" && voice.polish_prompt_id != "faithful" &&
            voice.polish_prompt_id != "zh2en" && voice.polish_prompt_id != "casual" &&
            voice.polish_prompt_id != "custom_1" && voice.polish_prompt_id != "custom_2" &&
            voice.polish_prompt_id != "custom_3")
        {
            voice.polish_prompt_id = "cleanup";
        }
        voice.polish_prompt_custom_1 = tbl["voice_input"]["polish_prompt_custom_1"].value_or(std::string());
        if (voice.polish_prompt_custom_1.empty())
            voice.polish_prompt_custom_1 = voice.polish_prompt;
        voice.polish_prompt_custom_2 = tbl["voice_input"]["polish_prompt_custom_2"].value_or(std::string());
        voice.polish_prompt_custom_3 = tbl["voice_input"]["polish_prompt_custom_3"].value_or(std::string());
        voice.language = tbl["voice_input"]["language"].value_or(std::string("zh-cn"));
        // notification_sound is retained as a fallback for configs written by older versions.
        const bool legacy_notification_sound = tbl["voice_input"]["notification_sound"].value_or(true);
        voice.start_sound = tbl["voice_input"]["start_sound"].value_or(legacy_notification_sound);
        voice.end_sound = tbl["voice_input"]["end_sound"].value_or(legacy_notification_sound);
        voice.mute_system_audio = tbl["voice_input"]["mute_system_audio"].value_or(true);
        voice.polish_text = tbl["voice_input"]["polish_text"].value_or(true);
        voice.stream_inline_preedit = tbl["voice_input"]["stream_inline_preedit"].value_or(true);
        voice.commit_mode = tbl["voice_input"]["commit_mode"].value_or(std::string("tsf"));
        if (voice.commit_mode != "tsf" && voice.commit_mode != "sendinput" && voice.commit_mode != "ctrl_v")
        {
            voice.commit_mode = "tsf";
        }
        PublishVoiceInput(std::move(voice));

        AiAssistantConfig &ai = s.ai_assistant;
        ai.enabled = tbl["ai_assistant"]["enabled"].value_or(false);
        // The provider registry lives in the data directory (ai_providers.json) and has to be read
        // before the active provider is validated: an id the user added there is not one of the
        // built-in slots, and checking only those would reset it to deepseek on every load.
        if (const auto stored = AiAssistant::ProviderStore::Load())
        {
            ai.providers = *stored;
        }
        else
        {
            ai.providers = AiAssistant::ProviderStore::SeedBuiltins();
            AiAssistant::ProviderStore::Save(ai.providers);
        }
        RememberProviderStoreWriteTime();
        ai.provider = VoiceInput::NormalizeProviderId(tbl["ai_assistant"]["provider"].value_or(std::string("local")));
        const auto registered = [&ai](const std::string &id) {
            return std::any_of(ai.providers.begin(), ai.providers.end(),
                               [&id](const AiAssistant::AiProvider &entry) { return entry.id == id; });
        };
        if (AiAssistantTokenSlotKey(ai.provider).empty() && !registered(ai.provider))
            ai.provider = "local";
        ai.token = tbl["ai_assistant"]["token"].value_or(std::string());
        ai.tokens.clear();
        for (const auto provider : AiAssistantProviders())
        {
            const std::string id(provider);
            ai.tokens[id] =
                VoiceInput::UsableToken(tbl["ai_assistant"][AiAssistantTokenSlotKey(id)].value_or(std::string()));
        }
        // Registry providers keep their token in config.toml as well, as token_<id>: that key is
        // DPAPI-protected and survives template merges as a credential.
        for (const auto &entry : ai.providers)
        {
            if (!AiAssistant::ProviderStore::IsBuiltinProvider(entry.id))
                ai.tokens[entry.id] =
                    VoiceInput::UsableToken(tbl["ai_assistant"]["token_" + entry.id].value_or(std::string()));
        }
        {
            std::string &stored = ai.tokens[ai.provider];
            if (stored.empty())
                stored = VoiceInput::UsableToken(ai.token);
            ai.token = stored;
        }
        ai.endpoint =
            tbl["ai_assistant"]["endpoint"].value_or(std::string("http://127.0.0.1:8317/v1/chat/completions"));
        ai.model = tbl["ai_assistant"]["model"].value_or(std::string());
        const AiAssistantConfig ai_defaults;
        ai.endpoints = ai_defaults.endpoints;
        ai.models = ai_defaults.models;
        for (const auto provider : AiAssistantProviders())
        {
            const std::string id(provider);
            const auto load_slot = [&](const std::string &key, const std::string &legacy, std::string &target) {
                // 空值和服务商已下线的旧默认模型都表示「用默认值」：早于 #610 的版本会把默认值原样写盘。
                const auto usable = [&](const std::string &value) {
                    return !value.empty() && !(key == "model" && IsRetiredAiAssistantDefaultModel(id, value));
                };
                const std::string stored = tbl["ai_assistant"][key + "_" + id].value_or(std::string());
                if (usable(stored))
                    target = stored;
                else if (id == ai.provider && usable(legacy))
                    target = legacy;
            };
            load_slot("endpoint", ai.endpoint, ai.endpoints[id]);
            load_slot("model", ai.model, ai.models[id]);
        }
        ai.endpoint = ai.endpoints[ai.provider];
        ai.model = ai.models[ai.provider];
        // Registry-only providers have no endpoint_/model_ slot that survives an upgrade; their
        // values come from the store.
        AiAssistant::ProviderStore::ResolveActive(ai.active, ai.endpoint, ai.model, ai.provider, ai.providers);
        if (ai.active.id == ai.provider)
        {
            ai.active.endpoint = ai.endpoint;
            ai.active.model = ai.model;
        }
        const int ai_limit = tbl["ai_assistant"]["candidate_limit"].value_or(3);
        ai.candidate_limit = ai_limit >= 1 && ai_limit <= 10 ? ai_limit : 3;
        ai.thinking = tbl["ai_assistant"]["thinking"].value_or(std::string("disabled"));
        if (!VoiceInput::IsValidThinkingLevel(ai.thinking))
            ai.thinking = "disabled";
        const std::string legacy_ai_prompt = tbl["ai_assistant"]["prompt"].value_or(ai.prompt);
        ai.prompt_id = tbl["ai_assistant"]["prompt_id"].value_or(std::string("daily"));
        if (!SentenceTranslation::IsValidPromptId(ai.prompt_id))
            ai.prompt_id = "daily";
        ai.prompt_custom_1 = tbl["ai_assistant"]["prompt_custom_1"].value_or(std::string());
        if (ai.prompt_custom_1.empty())
            ai.prompt_custom_1 = legacy_ai_prompt;
        ai.prompt_custom_2 = tbl["ai_assistant"]["prompt_custom_2"].value_or(std::string());
        ai.prompt_custom_3 = tbl["ai_assistant"]["prompt_custom_3"].value_or(std::string());
        ai.prompt = ai.prompt_id == "custom_2"   ? ai.prompt_custom_2
                    : ai.prompt_id == "custom_3" ? ai.prompt_custom_3
                                                 : ai.prompt_custom_1;

        s.tencent_tmt.enabled = tbl["tencent_tmt"]["enabled"].value_or(false);
        s.tencent_tmt.secret_id = tbl["tencent_tmt"]["secret_id"].value_or(std::string());
        s.tencent_tmt.secret_key = tbl["tencent_tmt"]["secret_key"].value_or(std::string());
        s.tencent_tmt.region = tbl["tencent_tmt"]["region"].value_or(std::string("ap-guangzhou"));
        if (s.tencent_tmt.region.empty())
            s.tencent_tmt.region = "ap-guangzhou";
        s.tencent_tmt.target_language = tbl["tencent_tmt"]["target_language"].value_or(std::string("en"));
        if (!IsValidTranslationTargetLanguage(s.tencent_tmt.target_language))
            s.tencent_tmt.target_language = "en";
        s.custom_translation.enabled = tbl["custom_translation"]["enabled"].value_or(false);
        s.custom_translation.endpoint = tbl["custom_translation"]["endpoint"].value_or(std::string());
        s.custom_translation.api_key = tbl["custom_translation"]["api_key"].value_or(std::string());
        s.niutrans.enabled = tbl["niutrans"]["enabled"].value_or(false);
        s.niutrans.app_id = tbl["niutrans"]["app_id"].value_or(std::string());
        s.niutrans.apikey = tbl["niutrans"]["apikey"].value_or(std::string());
        // [translation].provider 是唯一来源；旧配置缺这个键时从三个 enabled 布尔推导，
        // 再把布尔按 provider 归一，保证旧版读回时选择不丢。
        s.translation_provider = tbl["translation"]["provider"].value_or(std::string());
        if (IsValidTranslationProvider(s.translation_provider))
        {
            // 用户在设置页明确选过，腾讯云的旧门禁跟着选择走。
            s.tencent_tmt.enabled = s.translation_provider == "tencent";
        }
        else
        {
            // 推导出腾讯云时保留 tencent_tmt.enabled 原值：旧版要它为 true 才会发请求，
            // 升级不能替用户把候选词发给腾讯云。
            if (s.niutrans.enabled)
                s.translation_provider = "niutrans";
            else if (s.custom_translation.enabled)
                s.translation_provider = "custom";
            else
                s.translation_provider = "tencent";
        }
        s.niutrans.enabled = s.translation_provider == "niutrans";
        s.custom_translation.enabled = s.translation_provider == "custom";

        {
            NetworkProxyConfig proxy;
            proxy.mode = tbl["network"]["proxy_mode"].value_or(std::string("system"));
            if (proxy.mode != "system" && proxy.mode != "none" && proxy.mode != "custom")
                proxy.mode = "system";
            proxy.server = NormalizeNetworkProxyServer(tbl["network"]["proxy_server"].value_or(std::string()));
            std::lock_guard<std::mutex> proxy_lock(g_network_proxy_mutex);
            g_network_proxy = std::move(proxy);
        }

        bool clear_clipboard = false;
        const bool clipboard_enabled = s.clipboard_history_enabled;
        {
            std::lock_guard<std::mutex> write_lock(g_config_writer_mutex);
            const auto previous = CurrentConfigSnapshot();
            // An unrelated settings reload must not undo a runtime language cycle.
            // Explicit language/cycle preference changes start from the saved mode.
            if (!trilingual_cycle || trilingual_cycle != g_trilingual_cycle_enabled.load(std::memory_order_relaxed) ||
                configured_mode != previous->input_mode)
                g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
            g_configured_input_mode_japanese.store(configured_mode == "japanese", std::memory_order_relaxed);
            g_trilingual_cycle_enabled.store(trilingual_cycle, std::memory_order_relaxed);
            g_diagnostic_log_enabled.store(diagnostic_log, std::memory_order_relaxed);
            g_tsf_diagnostic_log_enabled.store(tsf_diagnostic_log, std::memory_order_relaxed);
            g_statistics_enabled.store(statistics_enabled, std::memory_order_relaxed);
            g_sentence_translation_enabled.store(sentence_translation, std::memory_order_relaxed);
            g_sentence_vocabulary_enabled.store(sentence_vocabulary, std::memory_order_relaxed);
            g_candidate_translation_show_pos.store(candidate_translation_show_pos, std::memory_order_relaxed);
            g_candidate_translation_single_sense.store(candidate_translation_single_sense, std::memory_order_relaxed);
            g_shuangpin_helpcode_enabled.store(shuangpin_helpcode, std::memory_order_relaxed);
            g_quanpin_helpcode_enabled.store(quanpin_helpcode, std::memory_order_relaxed);

            const bool was_loaded = g_clipboard_history_loaded.exchange(true, std::memory_order_relaxed);
            clear_clipboard = !clipboard_enabled && (previous->clipboard_history_enabled || !was_loaded);

            PublishConfigSnapshot(next_ptr);
            PublishTranslationConfig(*next_ptr);
            RefreshEffectiveTsfPreeditStyle(*next_ptr);
        }
        if (clear_clipboard)
            ClipboardHistory::Clear();
        ClipboardMonitor::Sync(clipboard_enabled);

        RememberConfigWriteTime();
        return true;
    }
    catch (const toml::parse_error &)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        return false;
    }
}

void PersistSeededVoiceInputTokenSlots()
{
    VoiceInputConfig voice = SnapshotVoiceInput();
    if (g_persist_asr_token_slot.exchange(false, std::memory_order_relaxed))
    {
        const std::string id = VoiceInput::NormalizeProviderId(voice.asr_provider);
        const std::string key = VoiceInput::AsrTokenSlotKey(id);
        if (!key.empty())
            WriteConfiguredValue("voice_input", key, EscapeTomlBasicString(voice.asr_tokens[id]));
    }
    if (g_persist_polish_token_slot.exchange(false, std::memory_order_relaxed))
    {
        const std::string id = VoiceInput::NormalizeProviderId(voice.polish_provider);
        const std::string key = VoiceInput::PolishTokenSlotKey(id);
        if (!key.empty())
            WriteConfiguredValue("voice_input", key, EscapeTomlBasicString(voice.polish_tokens[id]));
    }
}

} // namespace

namespace ime_config_detail
{
SchemeType ParseScheme(const std::string &value)
{
    if (value == "quanpin")
    {
        return SchemeType::Quanpin;
    }
    if (value == "wubi")
    {
        return SchemeType::Wubi;
    }
    return SchemeType::Shuangpin;
}
} // namespace ime_config_detail

void InvalidateImeConfigWriteTime()
{
    std::lock_guard<std::mutex> lock(g_write_time_mutex);
    g_config_last_write_time.reset();
    g_provider_store_seen = false;
}

void InitImeConfig()
{
    g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
    // Build the path from the wide accessor: std::filesystem::path(std::string) decodes with the
    // system ANSI code page, which corrupts a non-ASCII (e.g. Chinese) user profile path on a
    // non-UTF-8 ACP machine and makes every config read/write fail ("设置保存失败").
    g_config_path = std::filesystem::path(CommonUtils::get_ime_config_dir_w()) / L"config.toml";
    std::error_code create_error;
    std::filesystem::create_directories(g_config_path.parent_path(), create_error);
    CommonUtils::ensure_ime_data_writable();
    RecoverLegacyAcpMangledConfig();
    SyncConfigWithInstalledTemplate();
    if (LoadImeConfig())
    {
        VoiceInputConfig voice = SnapshotVoiceInput();
        if (VoiceInput::NormalizeProviderId(voice.asr_provider) == "siliconflow" &&
            voice.asr_model == "TeleAI/TeleSpeechASR")
        {
            const std::string model = VoiceInput::DefaultAsrModel("siliconflow");
            if (WriteConfiguredValue("voice_input", "asr_model", EscapeTomlBasicString(model)))
                voice.asr_model = model;
        }
        {
            const std::string asr_id = VoiceInput::NormalizeProviderId(voice.asr_provider);
            if (VoiceInput::IsPlaceholderToken(voice.asr_tokens[asr_id]) &&
                !VoiceInput::IsPlaceholderToken(voice.asr_token))
            {
                voice.asr_tokens[asr_id] = voice.asr_token;
                g_persist_asr_token_slot.store(true, std::memory_order_relaxed);
            }
            const std::string polish_id = VoiceInput::NormalizeProviderId(voice.polish_provider);
            if (VoiceInput::IsPlaceholderToken(voice.polish_tokens[polish_id]) &&
                !VoiceInput::IsPlaceholderToken(voice.polish_token))
            {
                voice.polish_tokens[polish_id] = voice.polish_token;
                g_persist_polish_token_slot.store(true, std::memory_order_relaxed);
            }
        }
        PublishVoiceInput(std::move(voice));
        PersistSeededVoiceInputTokenSlots();
        ProtectPlaintextCredentials();
    }
}

bool HasImeConfigChangedOnDisk()
{
    std::error_code error;
    const auto write_time = std::filesystem::last_write_time(g_config_path, error);
    if (error)
    {
        return false;
    }
    bool config_changed = false;
    bool check_store = false;
    std::optional<std::filesystem::file_time_type> last_store_time;
    {
        std::lock_guard<std::mutex> lock(g_write_time_mutex);
        config_changed = !(g_config_last_write_time && write_time == *g_config_last_write_time);
        if (!config_changed && g_provider_store_seen)
        {
            check_store = true;
            last_store_time = g_provider_store_last_write_time;
        }
    }
    if (config_changed)
    {
        return true;
    }
    if (check_store)
    {
        std::error_code store_error;
        const auto store_time = std::filesystem::last_write_time(AiAssistant::ProviderStore::StorePath(), store_error);
        const auto current = store_error ? std::nullopt : std::optional(store_time);
        return current != last_store_time;
    }
    return false;
}

bool ReloadImeConfigIfChanged()
{
    if (!HasImeConfigChangedOnDisk())
    {
        return false;
    }
    return LoadImeConfig();
}

const std::filesystem::path &GetImeConfigPath()
{
    return g_config_path;
}

std::string GetConfiguredSessionBackend()
{
    return CurrentConfigSnapshot()->session_backend;
}
