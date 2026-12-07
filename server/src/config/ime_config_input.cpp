// 输入方案与输入行为配置：全拼/双拼方案、中英切换键、上屏样式、全拼纠错、模糊音和调频。
#include "config/ime_config_internal.h"
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>
#include "global/globals.h"
#include "defines/defines.h"
#include "engine/contracts/input_state_shortcuts.h"
#include "engine/shuangpin/shuangpin_profile.h"

using namespace ime_config_detail;

SchemeType GetConfiguredInputScheme()
{
    return CurrentConfigSnapshot()->input_scheme;
}

SchemeType GetConfiguredActiveInputScheme()
{
    return CurrentConfigSnapshot()->input_scheme;
}

std::string GetConfiguredInputSchemeName()
{
    switch (CurrentConfigSnapshot()->input_scheme)
    {
    case SchemeType::Quanpin:
        return "quanpin";
    case SchemeType::Shuangpin:
    default:
        return "shuangpin";
    }
}

bool SetConfiguredInputScheme(const std::string &scheme)
{
    if (scheme != "quanpin" && scheme != "shuangpin")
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
    const bool shuangpin_quanpin = snapshot.tsf_preedit_shuangpin_quanpin && snapshot.tsf_preedit_style == "raw" &&
                                   snapshot.input_scheme == SchemeType::Shuangpin;
    GlobalSettings::setTsfPreeditStyle(shuangpin_quanpin ? std::string(GlobalSettings::TsfPreeditStyle::Pinyin)
                                                         : snapshot.tsf_preedit_style);
}

void RefreshEffectiveTsfPreeditStyle()
{
    RefreshEffectiveTsfPreeditStyle(*CurrentConfigSnapshot());
}
} // namespace ime_config_detail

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
    if (enabled && !CurrentConfigSnapshot()->fuzzy_seeded)
    {
        std::vector<ConfigValueUpdate> updates;
        updates.reserve(std::size(kFuzzyPinyinRuleKeys) + 2);
        updates.push_back({"input", "fuzzy_pinyin", "true"});
        updates.push_back({"input", "fuzzy_seeded", "true"});
        for (const auto &entry : kFuzzyPinyinRuleKeys)
            updates.push_back({"input", entry.key, "true"});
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
