#include "ime_utils.h"
#include <algorithm>
#include "config/ime_config.h"
#include "engine/contracts/preedit_caret_map.h"
#include "utils/common_utils.h"
#include "utils/shuangpin_preedit_display.h"
#include "global/globals.h"

std::wstring GetPreedit()
{
    std::wstring preedit_pinyin = string_to_wstring(GlobalIme::composition.segmented_pinyin);
    const auto &cw = GlobalIme::composition.creating_word;
    if (!cw.word.empty())
    {
        if (cw.is_cursor_at_end())
        {
            preedit_pinyin = string_to_wstring(cw.word) + preedit_pinyin;
        }
        else
        {
            preedit_pinyin = string_to_wstring(std::string(cw.prefix())) + preedit_pinyin +
                             string_to_wstring(std::string(cw.suffix()));
        }
    }
    return preedit_pinyin;
}

std::wstring GetPreeditWithCaretMarker()
{
    const auto &composition = GlobalIme::composition;
    const auto &cw = composition.creating_word;
    if (GetConfiguredCandidateWindowPreeditShuangpinQuanpin() && composition.has_shuangpin_forms())
    {
        const std::string &raw = composition.raw_input_with_cases;
        const ShuangpinQuanpinPreedit quanpin =
            BuildShuangpinQuanpinPreedit(raw, composition.shuangpin_raw_segmentation,
                                         composition.shuangpin_quanpin_segmentation, /*keep_separators=*/true);
        const std::wstring prefix = string_to_wstring(std::string(cw.prefix()));
        const std::wstring suffix = string_to_wstring(std::string(cw.suffix()));
        std::wstring preedit = prefix + string_to_wstring(quanpin.text) + suffix;
        const size_t caret = (std::min)(composition.caret_position, raw.size());
        preedit.insert(prefix.size() + quanpin.caret_map[caret], 1, L'\uE000');
        return preedit;
    }

    std::wstring preedit = GetPreedit();
    const std::string &raw = GlobalIme::composition.raw_input_with_cases;
    const size_t caret = (std::min)(GlobalIme::composition.caret_position, raw.size());
    size_t letters_before_caret = 0;
    for (size_t i = 0; i < caret; ++i)
    {
        if (raw[i] != '\'')
        {
            ++letters_before_caret;
        }
    }

    const size_t word_prefix = cw.cursor_utf16_offset();
    const size_t word_suffix = cw.is_cursor_at_end() ? 0 : string_to_wstring(std::string(cw.suffix())).size();
    const size_t raw_display_end = word_suffix <= preedit.size() ? (preedit.size() - word_suffix) : preedit.size();
    size_t display_pos = (std::min)(word_prefix, raw_display_end);
    size_t seen_letters = 0;
    while (display_pos < raw_display_end && seen_letters < letters_before_caret)
    {
        if (preedit[display_pos] != L'\'')
        {
            ++seen_letters;
        }
        ++display_pos;
    }
    if (caret > 0 && raw[caret - 1] == '\'')
    {
        while (display_pos < raw_display_end && preedit[display_pos] == L'\'')
        {
            ++display_pos;
        }
    }
    preedit.insert(display_pos, 1, L'\uE000');
    return preedit;
}

std::wstring BuildTsfPreedit(const std::wstring &word, const std::string &raw)
{
    const auto &composition = GlobalIme::composition;
    const auto &cw = composition.creating_word;
    const bool split_word = !word.empty() && cw.active && !cw.is_cursor_at_end() && word == string_to_wstring(cw.word);
    const std::size_t split = split_word ? (std::min)(cw.cursor_utf16_offset(), word.size()) : word.size();
    const std::wstring prefix = word.substr(0, split);
    const std::wstring suffix = word.substr(split);
    if (!GetConfiguredTsfPreeditShuangpinQuanpin())
    {
        return prefix + string_to_wstring(composition.segmented_pinyin) + suffix;
    }
    const bool raw_style = GetConfiguredTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Raw;
    if (!composition.has_shuangpin_forms())
    {
        // 原始按键样式只是为了双拼才改由回包驱动，其余组合（特殊模式、英文模式等）照旧显示按键。
        return prefix + string_to_wstring(raw_style ? raw : composition.segmented_pinyin) + suffix;
    }
    const ShuangpinQuanpinPreedit quanpin =
        BuildShuangpinQuanpinPreedit(raw, composition.shuangpin_raw_segmentation,
                                     composition.shuangpin_quanpin_segmentation, /*keep_separators=*/!raw_style);
    std::vector<std::size_t> caret_map;
    caret_map.reserve(quanpin.caret_map.size());
    for (const std::size_t position : quanpin.caret_map)
    {
        caret_map.push_back(prefix.size() + position);
    }
    return FanyImePreeditCaretMap::Encode(prefix + string_to_wstring(quanpin.text) + suffix, caret_map);
}

std::wstring GetTsfPreedit()
{
    return BuildTsfPreedit(string_to_wstring(GlobalIme::composition.creating_word.word),
                           GlobalIme::composition.raw_input_with_cases);
}
