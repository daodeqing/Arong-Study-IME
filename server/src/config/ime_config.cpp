#include "window/caret_state_indicator_policy.h"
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
#include "engine/contracts/input_state_shortcuts.h"
#include "ai/provider_utils.h"
#include "cloud/sentence_translation.h"

using namespace ime_config_detail;

namespace
{
std::shared_mutex g_config_snapshot_mutex;
std::mutex g_config_writer_mutex;
std::shared_ptr<const ImeConfigSnapshot> g_config_snapshot = std::make_shared<ImeConfigSnapshot>();

std::mutex g_write_time_mutex;
std::optional<std::filesystem::file_time_type> g_config_last_write_time;
// ai_providers.json 的修改时间。服务商注册表不在 config.toml 里，只看 config.toml 的修改时间会漏掉它的变化。
std::optional<std::filesystem::file_time_type> g_provider_store_last_write_time;
bool g_provider_store_seen = false;
} // namespace

namespace ime_config_detail
{
std::atomic_bool g_diagnostic_log_enabled{false};
std::atomic_bool g_tsf_diagnostic_log_enabled{false};
std::atomic_bool g_sentence_translation_enabled{false};
std::atomic_bool g_sentence_vocabulary_enabled{false};
std::atomic_bool g_candidate_translation_show_pos{true};
std::atomic_bool g_candidate_translation_single_sense{false};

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
} // namespace ime_config_detail

namespace ime_config_detail
{
bool IsValidCandidateSkinId(const std::string &skin)
{
    if (skin.empty() || skin.size() > 64 || !std::isalnum(static_cast<unsigned char>(skin.front())))
    {
        return false;
    }
    if (skin == "default" || skin == "canvas")
    {
        return false;
    }
    return std::all_of(skin.begin(), skin.end(), [](unsigned char ch) {
        return std::islower(ch) || std::isdigit(ch) || ch == '.' || ch == '_' || ch == '-';
    });
}

// 固定排位徽标样式白名单。
bool IsValidCandidateFixedBadgeStyle(const std::string &style)
{
    return style == "paperclip" || style == "pushpin" || style == "dot";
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
    const std::string id = AiProviderUtils::NormalizeProviderId(provider);
    for (const auto known : AiAssistantProviders())
    {
        if (id == known)
            return "token_" + id;
    }
    return {};
}
} // namespace ime_config_detail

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
        constexpr std::uintmax_t kMaxConfigFileBytes = 1024ULL * 1024ULL;
        std::error_code size_ec;
        if (!std::filesystem::is_regular_file(g_config_path, size_ec) || size_ec)
            return false;
        const auto file_bytes = std::filesystem::file_size(g_config_path, size_ec);
        if (size_ec || file_bytes > kMaxConfigFileBytes)
            return false;
        std::ifstream input(g_config_path, std::ios::binary);
        if (!input)
            return false;
        std::string text;
        text.resize(static_cast<std::size_t>(file_bytes));
        if (file_bytes > 0 && !input.read(text.data(), static_cast<std::streamsize>(file_bytes)))
            text.resize(static_cast<std::size_t>(input.gcount()));
        auto tbl = toml::parse(text);
        RevealStoredCredentials(tbl);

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
        {
            const std::string default_mode = tbl["input"]["default_ime_mode"].value_or(std::string("chinese"));
            s.default_ime_mode = default_mode == "english" ? "english" : "chinese";
        }
        {
            const std::string scope = tbl["input"]["ime_mode_scope"].value_or(std::string("app"));
            s.ime_mode_scope = scope == "global" ? "global" : "app";
        }
        {
            const std::string schema = tbl["input"]["shuangpin_schema"].value_or(std::string("xiaohe"));
            s.shuangpin_schema = LoadShuangpinSchema(schema) ? schema : "xiaohe";
        }
        s.escape_keeps_selected_word = tbl["input"]["escape_keeps_selected_word"].value_or(false);
        s.enter_learns_english_word = tbl["input"]["enter_learns_english_word"].value_or(true);
        s.shuangpin_preedit_mode = tbl["input"]["shuangpin_preedit_mode"].value_or(std::string("shuangpin"));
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
        const bool diagnostic_log = tbl["general"]["diagnostic_log"].value_or(
            tbl["general"]["candidate_window_diagnostic_log"].value_or(false));
        const bool tsf_diagnostic_log = tbl["general"]["tsf_diagnostic_log"].value_or(false);
        s.floating_toolbar_items.fullwidth = tbl["general"]["floating_toolbar_fullwidth"].value_or(true);
        s.floating_toolbar_items.punctuation = tbl["general"]["floating_toolbar_punctuation"].value_or(true);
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
        s.assoc_sentence_wordlattice = tbl["association"]["sentence_wordlattice"].value_or(true);
        s.assoc_sentence_show_next_on_duplicate = tbl["association"]["sentence_show_next_on_duplicate"].value_or(false);
        s.assoc_sentence_source_badge = tbl["association"]["sentence_source_badge"].value_or(false);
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
            const std::string badge_style =
                tbl["appearance"]["candidate_fixed_badge_style"].value_or(std::string("paperclip"));
            s.candidate_fixed_badge_style = IsValidCandidateFixedBadgeStyle(badge_style) ? badge_style : "paperclip";
        }
        {
            const std::string linger = tbl["appearance"]["settings_window_linger"].value_or(std::string("off"));
            s.settings_window_linger = IsValidSettingsWindowLinger(linger) ? linger : "off";
        }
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
        {
            const std::string tsf_preedit_style = tbl["appearance"]["tsf_preedit_style"].value_or(
                tbl["input"]["tsf_preedit_style"].value_or(std::string("raw")));
            s.tsf_preedit_style = GlobalSettings::normalizeTsfPreeditStyle(tsf_preedit_style);
            s.tsf_preedit_shuangpin_quanpin = tbl["appearance"]["tsf_preedit_shuangpin_quanpin"].value_or(false);
        }

        AiAssistantConfig &ai = s.ai_assistant;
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
        ai.provider =
            AiProviderUtils::NormalizeProviderId(tbl["ai_assistant"]["provider"].value_or(std::string("local")));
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
                AiProviderUtils::UsableToken(tbl["ai_assistant"][AiAssistantTokenSlotKey(id)].value_or(std::string()));
        }
        for (const auto &entry : ai.providers)
        {
            if (!AiAssistant::ProviderStore::IsBuiltinProvider(entry.id))
                ai.tokens[entry.id] =
                    AiProviderUtils::UsableToken(tbl["ai_assistant"]["token_" + entry.id].value_or(std::string()));
        }
        {
            std::string &stored = ai.tokens[ai.provider];
            if (stored.empty())
                stored = AiProviderUtils::UsableToken(ai.token);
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
        AiAssistant::ProviderStore::ResolveActive(ai.active, ai.endpoint, ai.model, ai.provider, ai.providers);
        if (ai.active.id == ai.provider)
        {
            ai.active.endpoint = ai.endpoint;
            ai.active.model = ai.model;
        }
        ai.thinking = tbl["ai_assistant"]["thinking"].value_or(std::string("disabled"));
        if (!AiProviderUtils::IsValidThinkingLevel(ai.thinking))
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
        ai.connect_timeout_ms = (std::clamp)(tbl["ai_assistant"]["connect_timeout_ms"].value_or(2500), 200, 30000);
        ai.request_timeout_ms = (std::clamp)(tbl["ai_assistant"]["request_timeout_ms"].value_or(15000), 1000, 120000);

        s.translation_provider = "ai";
        s.translation_target_language = tbl["translation"]["target_language"].value_or(std::string("en"));
        if (!IsValidTranslationTargetLanguage(s.translation_target_language))
            s.translation_target_language = "en";

        {
            NetworkProxyConfig proxy;
            proxy.mode = tbl["network"]["proxy_mode"].value_or(std::string("system"));
            if (proxy.mode != "system" && proxy.mode != "none" && proxy.mode != "custom")
                proxy.mode = "system";
            proxy.server = NormalizeNetworkProxyServer(tbl["network"]["proxy_server"].value_or(std::string()));
            std::lock_guard<std::mutex> proxy_lock(g_network_proxy_mutex);
            g_network_proxy = std::move(proxy);
        }

        {
            std::lock_guard<std::mutex> write_lock(g_config_writer_mutex);
            g_diagnostic_log_enabled.store(diagnostic_log, std::memory_order_relaxed);
            g_tsf_diagnostic_log_enabled.store(tsf_diagnostic_log, std::memory_order_relaxed);
            g_sentence_translation_enabled.store(sentence_translation, std::memory_order_relaxed);
            g_sentence_vocabulary_enabled.store(sentence_vocabulary, std::memory_order_relaxed);
            g_candidate_translation_show_pos.store(candidate_translation_show_pos, std::memory_order_relaxed);
            g_candidate_translation_single_sense.store(candidate_translation_single_sense, std::memory_order_relaxed);

            PublishConfigSnapshot(next_ptr);
            PublishTranslationConfig(*next_ptr);
            RefreshEffectiveTsfPreeditStyle(*next_ptr);
        }

        RememberConfigWriteTime();
        return true;
    }
    catch (const toml::parse_error &)
    {
        return false;
    }
}
} // namespace

namespace ime_config_detail
{
SchemeType ParseScheme(const std::string &value)
{
    if (value == "shuangpin")
    {
        return SchemeType::Shuangpin;
    }
    return SchemeType::Quanpin;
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
    // Build the path from the wide accessor: std::filesystem::path(std::string) decodes with the
    // system ANSI code page, which corrupts a non-ASCII (e.g. Chinese) user profile path.
    g_config_path = std::filesystem::path(CommonUtils::get_ime_config_dir_w()) / L"config.toml";
    std::error_code create_error;
    std::filesystem::create_directories(g_config_path.parent_path(), create_error);
    CommonUtils::ensure_ime_data_writable();
    RecoverLegacyAcpMangledConfig();
    SyncConfigWithInstalledTemplate();
    if (LoadImeConfig())
    {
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
