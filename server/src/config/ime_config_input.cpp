// 输入方案与输入行为配置：方案、中日文模式、简繁、中英切换键、双拼与五笔方案、上屏样式、辅助码、全拼纠错、模糊音和调频。
#include "config/ime_config_internal.h"
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>
#include "global/globals.h"
#include "defines/defines.h"
#include "engine/common/helpcode_utils.h"
#include "engine/contracts/direct_helpcode.h"
#include "engine/contracts/input_state_shortcuts.h"
#include "engine/contracts/mid_sentence_helpcode.h"
#include "engine/core/data_path.h"
#include "engine/shuangpin/shuangpin_profile.h"

using namespace ime_config_detail;

SchemeType GetConfiguredInputScheme()
{
    return CurrentConfigSnapshot()->input_scheme;
}

SchemeType GetConfiguredActiveInputScheme()
{
    return GetActiveInputMode() == "japanese" ? SchemeType::JapaneseRomaji : CurrentConfigSnapshot()->input_scheme;
}

std::string GetConfiguredInputSchemeName()
{
    switch (CurrentConfigSnapshot()->input_scheme)
    {
    case SchemeType::Quanpin:
        return "quanpin";
    case SchemeType::Shuangpin:
        return "shuangpin";
    case SchemeType::Wubi:
        return "wubi";
    default:
        return "shuangpin";
    }
}

bool SetConfiguredInputScheme(const std::string &scheme)
{
    if (scheme != "quanpin" && scheme != "shuangpin" && scheme != "wubi")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "schema", EscapeTomlBasicString(scheme)))
    {
        return false;
    }
    const SchemeType parsed = ParseScheme(scheme);
    const auto snapshot = UpdateConfigSnapshot([parsed](ImeConfigSnapshot &s) { s.input_scheme = parsed; });
    RefreshEffectiveTsfPreeditStyle(*snapshot);
    NotifyImeServerInputSchemeChanged();
    return true;
}

std::string GetConfiguredCharacterSet()
{
    return CurrentConfigSnapshot()->character_set;
}

bool SetConfiguredCharacterSet(const std::string &character_set)
{
    if (character_set != "simplified" && character_set != "traditional")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "character_set", EscapeTomlBasicString(character_set)))
    {
        return false;
    }
    UpdateConfigSnapshot([&character_set](ImeConfigSnapshot &s) { s.character_set = character_set; });
    // Marshal toolbar refreshes to their owner thread. Settings
    // in a separate process reaches the same refresh through ConfigChanged.
    NotifyImeServer(WM_REFRESH_CHARACTER_SET, L"ConfigChanged");
    return true;
}

bool GetConfiguredCharacterSetShortcutEnabled()
{
    return CurrentConfigSnapshot()->character_set_shortcut_enabled;
}

bool SetConfiguredCharacterSetShortcutEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "toggle_character_set_ctrl_shift_f", enabled ? "true" : "false"))
        return false;
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.character_set_shortcut_enabled = enabled; });
    return true;
}

std::string GetConfiguredDefaultImeMode()
{
    return CurrentConfigSnapshot()->default_ime_mode;
}

bool SetConfiguredDefaultImeMode(const std::string &mode)
{
    if (mode != "chinese" && mode != "english")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "default_ime_mode", EscapeTomlBasicString(mode)))
    {
        return false;
    }
    UpdateConfigSnapshot([&mode](ImeConfigSnapshot &s) { s.default_ime_mode = mode; });
    return true;
}

std::string GetConfiguredImeModeScope()
{
    return CurrentConfigSnapshot()->ime_mode_scope;
}

bool SetConfiguredImeModeScope(const std::string &scope)
{
    if (scope != "app" && scope != "global")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "ime_mode_scope", EscapeTomlBasicString(scope)))
    {
        return false;
    }
    UpdateConfigSnapshot([&scope](ImeConfigSnapshot &s) { s.ime_mode_scope = scope; });
    return true;
}

bool IsConfiguredImeModeScopeGlobal()
{
    return CurrentConfigSnapshot()->ime_mode_scope == "global";
}

bool GetConfiguredSwitchLanguageShiftEnabled()
{
    return CurrentConfigSnapshot()->switch_language_shift_enabled;
}

bool SetConfiguredSwitchLanguageShiftEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "switch_language_shift", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.switch_language_shift_enabled = enabled; });
    return true;
}

bool GetConfiguredSwitchLanguageCtrlEnabled()
{
    return CurrentConfigSnapshot()->switch_language_ctrl_enabled;
}

bool SetConfiguredSwitchLanguageCtrlEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "switch_language_ctrl", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.switch_language_ctrl_enabled = enabled; });
    return true;
}

bool GetConfiguredSwitchLanguageCtrlAltSpaceEnabled()
{
    return CurrentConfigSnapshot()->switch_language_ctrl_alt_space_enabled;
}

bool SetConfiguredSwitchLanguageCtrlAltSpaceEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "switch_language_ctrl_alt_space", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.switch_language_ctrl_alt_space_enabled = enabled; });
    return true;
}

InputStateShortcutValues GetConfiguredInputStateShortcuts()
{
    return CurrentConfigSnapshot()->input_state_shortcuts;
}

bool SetConfiguredInputStateShortcut(std::size_t index, const std::string &binding)
{
    using namespace FanyImeInputStateShortcuts;
    if (index >= Definitions.size())
        return false;
    const auto snapshot = CurrentConfigSnapshot();
    if (!Validate(index, binding, InputStateShortcutViews(snapshot->input_state_shortcuts)).empty() ||
        !WriteConfiguredValue("keybindings", std::string(Definitions[index].key), EscapeTomlBasicString(binding)))
        return false;
    UpdateConfigSnapshot([index, &binding](ImeConfigSnapshot &s) { s.input_state_shortcuts[index] = binding; });
    return true;
}

std::string GetConfiguredShuangpinSchema()
{
    return CurrentConfigSnapshot()->shuangpin_schema;
}

bool IsConfiguredShuangpinSemicolonFinal()
{
    return ShuangpinProfileUsesSemicolonFinal(GetShuangpinProfile(CurrentConfigSnapshot()->shuangpin_schema));
}

bool SetConfiguredShuangpinSchema(const std::string &schema)
{
    if (!LoadShuangpinSchema(schema))
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "shuangpin_schema", EscapeTomlBasicString(schema)))
    {
        return false;
    }
    UpdateConfigSnapshot([&schema](ImeConfigSnapshot &s) { s.shuangpin_schema = schema; });
    return true;
}

std::string GetConfiguredWubiSchema()
{
    return CurrentConfigSnapshot()->wubi_schema;
}

bool SetConfiguredWubiSchema(const std::string &schema)
{
    if (schema != "wubi86")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "wubi_schema", EscapeTomlBasicString(schema)))
    {
        return false;
    }
    UpdateConfigSnapshot([&schema](ImeConfigSnapshot &s) { s.wubi_schema = schema; });
    return true;
}

std::string GetConfiguredWubiZMode()
{
    return CurrentConfigSnapshot()->wubi_z_mode;
}

bool SetConfiguredWubiZMode(const std::string &mode)
{
    if (mode != "off" && mode != "wildcard")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "wubi_z_mode", EscapeTomlBasicString(mode)))
    {
        return false;
    }
    UpdateConfigSnapshot([&mode](ImeConfigSnapshot &s) { s.wubi_z_mode = mode; });
    return true;
}

bool GetConfiguredWubiMixedPinyin()
{
    return CurrentConfigSnapshot()->wubi_mixed_pinyin;
}

bool SetConfiguredWubiMixedPinyin(bool enabled)
{
    if (!WriteConfiguredValue("input", "wubi_mixed_pinyin", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.wubi_mixed_pinyin = enabled; });
    return true;
}

bool GetConfiguredWubiFourCodeAutoCommit()
{
    return CurrentConfigSnapshot()->wubi_four_code_auto_commit;
}

bool SetConfiguredWubiFourCodeAutoCommit(bool enabled)
{
    if (!WriteConfiguredValue("input", "wubi_four_code_auto_commit", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.wubi_four_code_auto_commit = enabled; });
    return true;
}

bool GetConfiguredWubiFifthCodeTopCommit()
{
    return CurrentConfigSnapshot()->wubi_fifth_code_top_commit;
}

bool SetConfiguredWubiFifthCodeTopCommit(bool enabled)
{
    if (!WriteConfiguredValue("input", "wubi_fifth_code_top_commit", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.wubi_fifth_code_top_commit = enabled; });
    return true;
}

bool GetConfiguredEscapeKeepsSelectedWord()
{
    return CurrentConfigSnapshot()->escape_keeps_selected_word;
}

bool SetConfiguredEscapeKeepsSelectedWord(bool enabled)
{
    if (!WriteConfiguredValue("input", "escape_keeps_selected_word", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.escape_keeps_selected_word = enabled; });
    return true;
}

bool GetConfiguredEnterLearnsEnglishWord()
{
    return CurrentConfigSnapshot()->enter_learns_english_word;
}

bool SetConfiguredEnterLearnsEnglishWord(bool enabled)
{
    if (!WriteConfiguredValue("input", "enter_learns_english_word", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.enter_learns_english_word = enabled; });
    return true;
}

std::string GetConfiguredShuangpinPreeditMode()
{
    return CurrentConfigSnapshot()->shuangpin_preedit_mode;
}

std::string GetConfiguredTsfPreeditStyle()
{
    return CurrentConfigSnapshot()->tsf_preedit_style;
}

bool SetConfiguredTsfPreeditStyle(const std::string &style)
{
    if (!GlobalSettings::isKnownTsfPreeditStyle(style))
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "tsf_preedit_style", EscapeTomlBasicString(style)))
    {
        return false;
    }
    const auto snapshot = UpdateConfigSnapshot([&style](ImeConfigSnapshot &s) { s.tsf_preedit_style = style; });
    RefreshEffectiveTsfPreeditStyle(*snapshot);
    return true;
}

bool GetConfiguredTsfPreeditShuangpinQuanpin()
{
    return CurrentConfigSnapshot()->tsf_preedit_shuangpin_quanpin;
}

bool SetConfiguredTsfPreeditShuangpinQuanpin(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "tsf_preedit_shuangpin_quanpin", enabled ? "true" : "false"))
    {
        return false;
    }
    const auto snapshot =
        UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.tsf_preedit_shuangpin_quanpin = enabled; });
    RefreshEffectiveTsfPreeditStyle(*snapshot);
    return true;
}

namespace ime_config_detail
{
void RefreshEffectiveTsfPreeditStyle(const ImeConfigSnapshot &snapshot)
{
    // 原始按键样式下 TSF 自己显示按键缓冲，从不等 Server 的预编辑；双拼要显示转换后的全拼就得
    // 让它按分词样式等回包，回包里再按用户选的样式去掉分词符号（见 BuildTsfPreedit）。
    const SchemeType active_scheme =
        GetActiveInputMode() == "japanese" ? SchemeType::JapaneseRomaji : snapshot.input_scheme;
    const bool shuangpin_quanpin = snapshot.tsf_preedit_shuangpin_quanpin && snapshot.tsf_preedit_style == "raw" &&
                                   active_scheme == SchemeType::Shuangpin;
    GlobalSettings::setTsfPreeditStyle(shuangpin_quanpin ? std::string(GlobalSettings::TsfPreeditStyle::Pinyin)
                                                         : snapshot.tsf_preedit_style);
}

void RefreshEffectiveTsfPreeditStyle()
{
    RefreshEffectiveTsfPreeditStyle(*CurrentConfigSnapshot());
}
} // namespace ime_config_detail

bool GetConfiguredShuangpinHelpcodeEnabled()
{
    return g_shuangpin_helpcode_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredShuangpinHelpcodeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "shuangpin_helpcode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_shuangpin_helpcode_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredShuangpinHelpcodeDirect()
{
    return CurrentConfigSnapshot()->shuangpin_helpcode_direct;
}

bool SetConfiguredShuangpinHelpcodeDirect(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "shuangpin_helpcode_direct", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.shuangpin_helpcode_direct = enabled; });
    return true;
}

namespace
{
// 末尾辅助码（间接）与句中辅助码的同一个触发键。
struct HelpcodeTriggerPair
{
    const char *end_key;
    bool ImeConfigSnapshot::*end_field;
    const char *mid_key;
    bool ImeConfigSnapshot::*mid_field;
};

HelpcodeTriggerPair HelpcodeTriggerKeys(char trigger)
{
    switch (trigger)
    {
    case '`':
        return {"shuangpin_helpcode_trigger_backtick", &ImeConfigSnapshot::shuangpin_helpcode_trigger_backtick,
                "shuangpin_mid_sentence_helpcode_backtick",
                &ImeConfigSnapshot::shuangpin_mid_sentence_helpcode_backtick};
    case ';':
        return {"shuangpin_helpcode_trigger_semicolon", &ImeConfigSnapshot::shuangpin_helpcode_trigger_semicolon,
                "shuangpin_mid_sentence_helpcode_semicolon",
                &ImeConfigSnapshot::shuangpin_mid_sentence_helpcode_semicolon};
    default:
        return {"shuangpin_helpcode_trigger_uppercase", &ImeConfigSnapshot::shuangpin_helpcode_trigger_uppercase,
                "shuangpin_mid_sentence_helpcode_uppercase",
                &ImeConfigSnapshot::shuangpin_mid_sentence_helpcode_uppercase};
    }
}

int CountEndHelpcodeTriggers(const ImeConfigSnapshot &s)
{
    return int(s.shuangpin_helpcode_trigger_backtick) + int(s.shuangpin_helpcode_trigger_semicolon) +
           int(s.shuangpin_helpcode_trigger_uppercase);
}

// 勾选或取消一个触发键（end 为 true 是末尾辅助码一侧）。两侧互斥：勾上时另一侧有同一个键就一并取消，哪怕
// 那是另一侧最后一个键——另一侧这时一个键都不剩，引导键不生效，等用户重新勾一个；末尾一侧自己取消不掉最后
// 一个。一次写入，失败时内存不动。
bool SetHelpcodeTrigger(char trigger, bool end, bool enabled)
{
    const auto snapshot = CurrentConfigSnapshot();
    const HelpcodeTriggerPair keys = HelpcodeTriggerKeys(trigger);
    const char *key = end ? keys.end_key : keys.mid_key;
    bool ImeConfigSnapshot::*field = end ? keys.end_field : keys.mid_field;
    const char *other_key = end ? keys.mid_key : keys.end_key;
    bool ImeConfigSnapshot::*other_field = end ? keys.mid_field : keys.end_field;
    if (!enabled && end && ((*snapshot).*field) && CountEndHelpcodeTriggers(*snapshot) == 1)
    {
        return false;
    }
    std::vector<ConfigValueUpdate> updates;
    updates.push_back({"helpcode", key, enabled ? "true" : "false"});
    const bool release_other = enabled && ((*snapshot).*other_field);
    if (release_other)
    {
        updates.push_back({"helpcode", other_key, "false"});
    }
    if (!WriteConfiguredValues(updates))
    {
        return false;
    }
    UpdateConfigSnapshot([field, other_field, enabled, release_other](ImeConfigSnapshot &s) {
        s.*field = enabled;
        if (release_other)
        {
            s.*other_field = false;
        }
    });
    return true;
}

bool EndHelpcodeIndirectActive(const ImeConfigSnapshot &s)
{
    return g_shuangpin_helpcode_enabled.load(std::memory_order_relaxed) && !s.shuangpin_helpcode_direct &&
           !s.shuangpin_direct_helpcode_enabled;
}

bool MidSentenceHelpcodeIndirectActive(const ImeConfigSnapshot &s)
{
    return s.shuangpin_mid_sentence_helpcode_enabled && !s.shuangpin_direct_helpcode_enabled;
}
} // namespace

bool GetConfiguredShuangpinHelpcodeTriggerBacktick()
{
    return CurrentConfigSnapshot()->shuangpin_helpcode_trigger_backtick;
}

bool SetConfiguredShuangpinHelpcodeTriggerBacktick(bool enabled)
{
    return SetHelpcodeTrigger('`', true, enabled);
}

bool GetConfiguredShuangpinHelpcodeTriggerSemicolon()
{
    return CurrentConfigSnapshot()->shuangpin_helpcode_trigger_semicolon;
}

bool SetConfiguredShuangpinHelpcodeTriggerSemicolon(bool enabled)
{
    return SetHelpcodeTrigger(';', true, enabled);
}

bool GetConfiguredShuangpinHelpcodeTriggerUppercase()
{
    return CurrentConfigSnapshot()->shuangpin_helpcode_trigger_uppercase;
}

bool SetConfiguredShuangpinHelpcodeTriggerUppercase(bool enabled)
{
    return SetHelpcodeTrigger('A', true, enabled);
}

bool IsConfiguredEndHelpcodeTrigger(wchar_t ch)
{
    const auto snapshot = CurrentConfigSnapshot();
    if (!EndHelpcodeIndirectActive(*snapshot) || (ch != L'`' && ch != L';'))
    {
        return false;
    }
    const HelpcodeTriggerPair keys = HelpcodeTriggerKeys(static_cast<char>(ch));
    return ((*snapshot).*keys.end_field) &&
           !(MidSentenceHelpcodeIndirectActive(*snapshot) && ((*snapshot).*keys.mid_field));
}

bool IsConfiguredEndHelpcodeUppercaseTrigger()
{
    const auto snapshot = CurrentConfigSnapshot();
    const bool mid_upper = snapshot->shuangpin_mid_sentence_helpcode_enabled &&
                           snapshot->shuangpin_mid_sentence_helpcode_uppercase &&
                           !snapshot->shuangpin_direct_helpcode_enabled;
    return EndHelpcodeIndirectActive(*snapshot) && snapshot->shuangpin_helpcode_trigger_uppercase && !mid_upper;
}

std::wstring FormatEndHelpcodeTriggersWorkerPayload()
{
    const bool shuangpin = GetConfiguredActiveInputScheme() == SchemeType::Shuangpin;
    return std::wstring(
        1, FanyImeEndHelpcode::PayloadFor<wchar_t>(shuangpin && IsConfiguredEndHelpcodeTrigger(L'`'),
                                                   shuangpin && IsConfiguredEndHelpcodeTrigger(L';'),
                                                   shuangpin && IsConfiguredEndHelpcodeUppercaseTrigger()));
}

bool GetConfiguredShuangpinMidSentenceHelpcodeEnabled()
{
    return CurrentConfigSnapshot()->shuangpin_mid_sentence_helpcode_enabled;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeEnabled(bool enabled)
{
    // 句中辅助码与直接辅助码互斥：开这个就先关掉那个，设置页随回推的配置快照一起更新。先关后开，
    // 写到一半失败时最多两个都关着，不会出现两个都开着。
    if (enabled && CurrentConfigSnapshot()->shuangpin_direct_helpcode_enabled)
    {
        if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode", "false"))
        {
            return false;
        }
        UpdateConfigSnapshot([](ImeConfigSnapshot &s) { s.shuangpin_direct_helpcode_enabled = false; });
    }
    if (!WriteConfiguredValue("helpcode", "shuangpin_mid_sentence_helpcode", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.shuangpin_mid_sentence_helpcode_enabled = enabled; });
    return true;
}

bool GetConfiguredShuangpinMidSentenceHelpcodeBacktick()
{
    return CurrentConfigSnapshot()->shuangpin_mid_sentence_helpcode_backtick;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeBacktick(bool enabled)
{
    return SetHelpcodeTrigger('`', false, enabled);
}

bool GetConfiguredShuangpinMidSentenceHelpcodeSemicolon()
{
    return CurrentConfigSnapshot()->shuangpin_mid_sentence_helpcode_semicolon;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeSemicolon(bool enabled)
{
    return SetHelpcodeTrigger(';', false, enabled);
}

bool GetConfiguredShuangpinMidSentenceHelpcodeUppercase()
{
    return CurrentConfigSnapshot()->shuangpin_mid_sentence_helpcode_uppercase;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeUppercase(bool enabled)
{
    return SetHelpcodeTrigger('A', false, enabled);
}

bool IsConfiguredMidSentenceHelpcodeUppercaseTrigger()
{
    // 与反引号、分号同一套门控：直接辅助码接管辅码时句中辅助码的触发键都不生效。
    const auto snapshot = CurrentConfigSnapshot();
    return snapshot->shuangpin_mid_sentence_helpcode_enabled && snapshot->shuangpin_mid_sentence_helpcode_uppercase &&
           !snapshot->shuangpin_direct_helpcode_enabled;
}

std::wstring FormatMidSentenceHelpcodeUppercaseWorkerPayload()
{
    return IsConfiguredMidSentenceHelpcodeUppercaseTrigger() &&
                   GetConfiguredActiveInputScheme() == SchemeType::Shuangpin
               ? L"1"
               : L"0";
}

bool GetConfiguredShuangpinDirectHelpcodeEnabled()
{
    return CurrentConfigSnapshot()->shuangpin_direct_helpcode_enabled;
}

bool SetConfiguredShuangpinDirectHelpcodeEnabled(bool enabled)
{
    // 与句中辅助码互斥，规则同 SetConfiguredShuangpinMidSentenceHelpcodeEnabled。
    if (enabled && CurrentConfigSnapshot()->shuangpin_mid_sentence_helpcode_enabled)
    {
        if (!WriteConfiguredValue("helpcode", "shuangpin_mid_sentence_helpcode", "false"))
        {
            return false;
        }
        UpdateConfigSnapshot([](ImeConfigSnapshot &s) { s.shuangpin_mid_sentence_helpcode_enabled = false; });
    }
    if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.shuangpin_direct_helpcode_enabled = enabled; });
    return true;
}

bool GetConfiguredShuangpinDirectHelpcodeSlash()
{
    return CurrentConfigSnapshot()->shuangpin_direct_helpcode_slash;
}

bool SetConfiguredShuangpinDirectHelpcodeSlash(bool enabled)
{
    // 至少留一个：设置页取消不掉最后一个，这里同样不收。
    if (!enabled && !CurrentConfigSnapshot()->shuangpin_direct_helpcode_uppercase)
    {
        return false;
    }
    if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode_slash", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.shuangpin_direct_helpcode_slash = enabled; });
    return true;
}

bool GetConfiguredShuangpinDirectHelpcodeUppercase()
{
    return CurrentConfigSnapshot()->shuangpin_direct_helpcode_uppercase;
}

bool SetConfiguredShuangpinDirectHelpcodeUppercase(bool enabled)
{
    if (!enabled && !CurrentConfigSnapshot()->shuangpin_direct_helpcode_slash)
    {
        return false;
    }
    if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode_uppercase", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.shuangpin_direct_helpcode_uppercase = enabled; });
    return true;
}

std::wstring FormatDirectHelpcodeWorkerPayload()
{
    const auto snapshot = CurrentConfigSnapshot();
    const SchemeType active_scheme =
        GetActiveInputMode() == "japanese" ? SchemeType::JapaneseRomaji : snapshot->input_scheme;
    const bool enabled = snapshot->shuangpin_direct_helpcode_enabled && active_scheme == SchemeType::Shuangpin;
    return std::wstring(1, FanyImeDirectHelpcode::PayloadFor(enabled, snapshot->shuangpin_direct_helpcode_slash));
}

bool IsConfiguredMidSentenceHelpcodeTrigger(wchar_t ch)
{
    // 直接辅助码开着时引擎不收反引号段（两套辅码会把同一个音节约束两遍），触发键跟着失效。
    const auto snapshot = CurrentConfigSnapshot();
    if (!snapshot->shuangpin_mid_sentence_helpcode_enabled || snapshot->shuangpin_direct_helpcode_enabled)
    {
        return false;
    }
    return (ch == L'`' && snapshot->shuangpin_mid_sentence_helpcode_backtick) ||
           (ch == L';' && snapshot->shuangpin_mid_sentence_helpcode_semicolon);
}

std::wstring FormatMidSentenceHelpcodeWorkerPayload()
{
    // TSF 只需要知道反引号此刻有没有可能是编码键：开关开着、勾了反引号且正在用双拼。
    return IsConfiguredMidSentenceHelpcodeTrigger(L'`') && GetConfiguredActiveInputScheme() == SchemeType::Shuangpin
               ? L"1"
               : L"0";
}

std::wstring FormatMidSentenceHelpcodeSemicolonWorkerPayload()
{
    return IsConfiguredMidSentenceHelpcodeTrigger(L';') && GetConfiguredActiveInputScheme() == SchemeType::Shuangpin
               ? L"1"
               : L"0";
}

std::string GetConfiguredShuangpinHelpcodeSchema()
{
    return CurrentConfigSnapshot()->shuangpin_helpcode_schema;
}

bool SetConfiguredShuangpinHelpcodeSchema(const std::string &schema)
{
    if (!IsHelpcodeSchemaAvailable(schema))
        return false;
    if (!WriteConfiguredValue("helpcode", "shuangpin_helpcode_schema", EscapeTomlBasicString(schema)))
        return false;
    UpdateConfigSnapshot([&schema](ImeConfigSnapshot &s) { s.shuangpin_helpcode_schema = schema; });
    return true;
}

bool GetConfiguredQuanpinHelpcodeEnabled()
{
    return g_quanpin_helpcode_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredQuanpinHelpcodeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "quanpin_helpcode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quanpin_helpcode_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredQuanpinAutocorrectTransposition()
{
    return CurrentConfigSnapshot()->quanpin_autocorrect_transposition;
}

bool SetConfiguredQuanpinAutocorrectTransposition(bool enabled)
{
    if (!WriteConfiguredValue("quanpin", "autocorrect_transposition", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.quanpin_autocorrect_transposition = enabled; });
    return true;
}

bool GetConfiguredQuanpinAutocorrectNeighbor()
{
    return CurrentConfigSnapshot()->quanpin_autocorrect_neighbor;
}

bool SetConfiguredQuanpinAutocorrectNeighbor(bool enabled)
{
    if (!WriteConfiguredValue("quanpin", "autocorrect_neighbor", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.quanpin_autocorrect_neighbor = enabled; });
    return true;
}

bool GetConfiguredQuanpinAutocorrectMarker()
{
    return CurrentConfigSnapshot()->quanpin_autocorrect_marker;
}

bool SetConfiguredQuanpinAutocorrectMarker(bool enabled)
{
    if (!WriteConfiguredValue("quanpin", "autocorrect_marker", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.quanpin_autocorrect_marker = enabled; });
    return true;
}

bool GetConfiguredFuzzyPinyinEnabled()
{
    return CurrentConfigSnapshot()->fuzzy_pinyin_enabled;
}

bool SetConfiguredFuzzyPinyinEnabled(bool enabled)
{
    // 首次启用播种：出厂态第一次开总开关，11 条规则全部置 true 并持久化；之后总开关的
    // 任何翻动只写总开关一个键，用户修剪过的选择在临时停用/恢复间原样保留。不能拿
    // 「规则位全零」当首次信号——用户故意全部取消勾选后位图同样是零，无标记会把每次
    // 开启都误判成首次启用，反复改写用户的空选择。
    if (enabled && !CurrentConfigSnapshot()->fuzzy_seeded)
    {
        std::vector<ConfigValueUpdate> updates;
        updates.reserve(std::size(kFuzzyPinyinRuleKeys) + 2);
        updates.push_back({"input", "fuzzy_pinyin", "true"});
        updates.push_back({"input", "fuzzy_seeded", "true"});
        for (const auto &entry : kFuzzyPinyinRuleKeys)
            updates.push_back({"input", entry.key, "true"});
        // 一次批量写：WriteConfiguredValues 走单文件临时改名，无部分失败态。
        if (!WriteConfiguredValues(updates))
            return false;
        UpdateConfigSnapshot([](ImeConfigSnapshot &s) {
            s.fuzzy_pinyin_enabled = true;
            s.fuzzy_seeded = true;
            for (const auto &entry : kFuzzyPinyinRuleKeys)
                s.fuzzy_pinyin_rules |= static_cast<std::uint32_t>(entry.rule);
        });
        return true;
    }
    if (!WriteConfiguredValue("input", "fuzzy_pinyin", enabled ? "true" : "false"))
        return false;
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.fuzzy_pinyin_enabled = enabled; });
    return true;
}

// The master switch is gated here and nowhere else: sessions see all-zero rules while it is
// off, and the cached rule bits survive the toggle so re-enabling restores the prior choice.
metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinOptions()
{
    const auto snapshot = CurrentConfigSnapshot();
    metasequoia::FuzzyPinyinOptions options;
    if (snapshot->fuzzy_pinyin_enabled)
        options.rules = snapshot->fuzzy_pinyin_rules;
    return options;
}

metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinRuleStates()
{
    metasequoia::FuzzyPinyinOptions options;
    options.rules = CurrentConfigSnapshot()->fuzzy_pinyin_rules;
    return options;
}

bool SetConfiguredFuzzyPinyinRule(const std::string &key, bool enabled)
{
    const FuzzyPinyinRuleKey *entry = nullptr;
    for (const auto &candidate : kFuzzyPinyinRuleKeys)
    {
        if (key == candidate.key)
        {
            entry = &candidate;
            break;
        }
    }
    if (!entry)
        return false;
    const auto bit = static_cast<std::uint32_t>(entry->rule);
    if (!WriteConfiguredValue("input", entry->key, enabled ? "true" : "false"))
        return false;
    UpdateConfigSnapshot([bit, enabled](ImeConfigSnapshot &s) {
        if (enabled)
            s.fuzzy_pinyin_rules |= bit;
        else
            s.fuzzy_pinyin_rules &= ~bit;
    });
    return true;
}

std::string GetConfiguredQuanpinHelpcodeSchema()
{
    return CurrentConfigSnapshot()->quanpin_helpcode_schema;
}

bool SetConfiguredQuanpinHelpcodeSchema(const std::string &schema)
{
    if (!IsHelpcodeSchemaAvailable(schema))
        return false;
    if (!WriteConfiguredValue("helpcode", "quanpin_helpcode_schema", EscapeTomlBasicString(schema)))
        return false;
    UpdateConfigSnapshot([&schema](ImeConfigSnapshot &s) { s.quanpin_helpcode_schema = schema; });
    return true;
}

std::vector<CustomHelpcodeSchemaInfo> GetCustomHelpcodeSchemas()
{
    std::vector<CustomHelpcodeSchemaInfo> result;
    for (const auto &schema : HelpcodeUtils::list_custom_helpcode_schemas(metasequoia::data_directory()))
    {
        const std::string &name = schema.name.empty() ? schema.name_en : schema.name;
        const std::string &name_en = schema.name_en.empty() ? schema.name : schema.name_en;
        result.push_back(
            {schema.schema, name.empty() ? schema.file_stem : name, name_en.empty() ? schema.file_stem : name_en});
    }
    return result;
}

std::string GetCustomHelpcodeDirectory()
{
    return metasequoia::path_to_utf8(HelpcodeUtils::custom_helpcode_directory(metasequoia::data_directory()));
}

bool GetConfiguredShowShuangpinHelpcodeInCandidateWindow()
{
    return CurrentConfigSnapshot()->show_shuangpin_helpcode_in_candidate_window;
}

bool SetConfiguredShowShuangpinHelpcodeInCandidateWindow(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "show_sp_helpcode_in_candidate_window", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.show_shuangpin_helpcode_in_candidate_window = enabled; });
    return true;
}

bool GetConfiguredShowQuanpinHelpcodeInCandidateWindow()
{
    return CurrentConfigSnapshot()->show_quanpin_helpcode_in_candidate_window;
}

bool SetConfiguredShowQuanpinHelpcodeInCandidateWindow(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "show_qp_helpcode_in_candidate_window", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.show_quanpin_helpcode_in_candidate_window = enabled; });
    return true;
}

std::string GetConfiguredInputMode()
{
    return CurrentConfigSnapshot()->input_mode;
}

bool SetConfiguredInputMode(const std::string &mode)
{
    if (mode != "chinese" && mode != "japanese")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "mode", EscapeTomlBasicString(mode)))
    {
        return false;
    }
    const auto snapshot = UpdateConfigSnapshot([&mode](ImeConfigSnapshot &s) { s.input_mode = mode; });
    g_configured_input_mode_japanese.store(mode == "japanese", std::memory_order_relaxed);
    // Choosing a language in settings is where the next cycle starts from;
    // the cycle switch itself is independent of it.
    g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
    RefreshEffectiveTsfPreeditStyle(*snapshot);
    NotifyImeServerInputSchemeChanged();
    return true;
}

bool GetConfiguredTrilingualCycleEnabled()
{
    return g_trilingual_cycle_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredTrilingualCycleEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "trilingual_cycle", enabled ? "true" : "false"))
    {
        return false;
    }
    if (g_trilingual_cycle_enabled.exchange(enabled, std::memory_order_relaxed) != enabled)
        g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
    RefreshEffectiveTsfPreeditStyle();
    return true;
}

const std::string &GetActiveInputMode()
{
    static const std::string chinese = "chinese";
    static const std::string japanese = "japanese";
    switch (g_active_input_mode.load(std::memory_order_relaxed))
    {
    case ActiveInputMode::Chinese:
        return chinese;
    case ActiveInputMode::Japanese:
        return japanese;
    default:
        // Never hand out g_input_mode itself: a config reload on another
        // thread may reassign it while the key thread compares the result.
        return g_configured_input_mode_japanese.load(std::memory_order_relaxed) ? japanese : chinese;
    }
}

bool SetActiveInputMode(const std::string &mode)
{
    if (!g_trilingual_cycle_enabled.load(std::memory_order_relaxed) || (mode != "chinese" && mode != "japanese"))
    {
        return false;
    }
    g_active_input_mode.store(mode == "japanese" ? ActiveInputMode::Japanese : ActiveInputMode::Chinese,
                              std::memory_order_relaxed);
    RefreshEffectiveTsfPreeditStyle();
    return true;
}

std::string GetConfiguredJapaneseSchema()
{
    return CurrentConfigSnapshot()->japanese_schema;
}

bool SetConfiguredJapaneseSchema(const std::string &schema)
{
    if (schema != "romaji")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "japanese_schema", EscapeTomlBasicString(schema)))
    {
        return false;
    }
    UpdateConfigSnapshot([&schema](ImeConfigSnapshot &s) { s.japanese_schema = schema; });
    return true;
}

FrequencyAdjustmentConfig GetConfiguredFrequencyAdjustment()
{
    return CurrentConfigSnapshot()->frequency_adjustment;
}

bool SetConfiguredFrequencyAdjustmentString(const std::string &key, const std::string &value)
{
    if (key != "mode" ||
        (value != "disabled" && value != "pin" && value != "halve" && value != "linear" && value != "promote") ||
        !WriteConfiguredValue("frequency_adjustment", key, EscapeTomlBasicString(value)))
        return false;
    UpdateConfigSnapshot([&value](ImeConfigSnapshot &s) { s.frequency_adjustment.mode = value; });
    return true;
}

bool SetConfiguredFrequencyAdjustmentInt(const std::string &key, int value)
{
    if ((key != "trigger_count" && key != "linear_step") || value < 1 || value > 10 ||
        !WriteConfiguredValue("frequency_adjustment", key, std::to_string(value)))
        return false;
    UpdateConfigSnapshot([&key, value](ImeConfigSnapshot &s) {
        if (key == "trigger_count")
            s.frequency_adjustment.trigger_count = value;
        else
            s.frequency_adjustment.linear_step = value;
    });
    return true;
}
