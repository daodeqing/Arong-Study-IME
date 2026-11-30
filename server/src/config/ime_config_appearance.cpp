// 候选窗外观配置：每页候选数、字体与字号、文字颜色、布局与跟随光标、
// 皮肤、预编辑样式、固定徽标和设置窗口保留时长。
#include "config/ime_config_internal.h"
#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

using namespace ime_config_detail;

int GetConfiguredCandidatePageSize()
{
    return CurrentConfigSnapshot()->candidate_page_size;
}

bool SetConfiguredCandidatePageSize(int page_size)
{
    if (page_size < 3 || page_size > 9)
        return false;
    if (!WriteConfiguredValue("appearance", "page_size", std::to_string(page_size)))
        return false;
    UpdateConfigSnapshot([page_size](ImeConfigSnapshot &s) { s.candidate_page_size = page_size; });
    return true;
}

std::string GetConfiguredCandidateFont()
{
    return CurrentConfigSnapshot()->candidate_font;
}

bool SetConfiguredCandidateFont(const std::string &font)
{
    if (font.empty() || font.size() > 64)
        return false;
    if (!WriteConfiguredValue("appearance", "font", EscapeTomlBasicString(font)))
        return false;
    UpdateConfigSnapshot([&font](ImeConfigSnapshot &s) { s.candidate_font = font; });
    return true;
}

std::string GetConfiguredCandidateEnglishFont()
{
    return CurrentConfigSnapshot()->candidate_english_font;
}

bool SetConfiguredCandidateEnglishFont(const std::string &font)
{
    if (font.empty() || font.size() > 64)
        return false;
    if (!WriteConfiguredValue("appearance", "english_font", EscapeTomlBasicString(font)))
        return false;
    UpdateConfigSnapshot([&font](ImeConfigSnapshot &s) { s.candidate_english_font = font; });
    return true;
}

std::string GetConfiguredCandidateDefaultFont()
{
    return CurrentConfigSnapshot()->candidate_default_font;
}

bool SetConfiguredCandidateDefaultFont(const std::string &font)
{
    if (font.empty() || font.size() > 64)
        return false;
    if (!WriteConfiguredValue("appearance", "default_font", EscapeTomlBasicString(font)))
        return false;
    UpdateConfigSnapshot([&font](ImeConfigSnapshot &s) { s.candidate_default_font = font; });
    return true;
}

int GetConfiguredCandidateFontSize()
{
    return CurrentConfigSnapshot()->candidate_font_size;
}

std::vector<std::string> GetConfiguredCandidateFallbackFonts()
{
    return CurrentConfigSnapshot()->candidate_fallback_fonts;
}

std::vector<std::string> GetConfiguredCandidateFallbackFontFamilies()
{
    const auto snapshot = CurrentConfigSnapshot();
    std::vector<std::string> families;
    families.reserve(snapshot->candidate_fallback_fonts.size());
    for (const auto &font : snapshot->candidate_fallback_fonts)
        families.push_back(ResolveSystemFontFamilyForCss(font));
    return families;
}

bool SetConfiguredCandidateFallbackFonts(const std::vector<std::string> &fonts)
{
    if (fonts.size() > 32)
        return false;
    std::vector<std::string> normalized;
    std::string value = "[";
    for (const auto &font : fonts)
    {
        if (font.empty() || font.size() > 256 ||
            std::any_of(font.begin(), font.end(), [](unsigned char ch) { return ch < 32 || ch == 127; }))
            return false;
        if (std::find(normalized.begin(), normalized.end(), font) != normalized.end())
            continue;
        if (!normalized.empty())
            value += ", ";
        value += EscapeTomlBasicString(font);
        normalized.push_back(font);
    }
    value += "]";
    if (!WriteConfiguredValue("appearance", "fallback_fonts", value))
        return false;
    UpdateConfigSnapshot([normalized = std::move(normalized)](ImeConfigSnapshot &s) mutable {
        s.candidate_fallback_fonts = normalized;
    });
    return true;
}

bool SetConfiguredCandidateFontSize(int font_size)
{
    if (font_size < kCandidateFontSizeMin || font_size > kCandidateFontSizeMax)
        return false;
    if (!WriteConfiguredValue("appearance", "font_size", std::to_string(font_size)))
        return false;
    UpdateConfigSnapshot([font_size](ImeConfigSnapshot &s) { s.candidate_font_size = font_size; });
    return true;
}

int GetConfiguredCandidateWindowPreeditFontSize()
{
    return CurrentConfigSnapshot()->candidate_window_preedit_font_size;
}

bool SetConfiguredCandidateWindowPreeditFontSize(int font_size)
{
    if (font_size < kCandidateFontSizeMin || font_size > kCandidateFontSizeMax)
        return false;
    if (!WriteConfiguredValue("appearance", "candidate_window_preedit_font_size", std::to_string(font_size)))
        return false;
    UpdateConfigSnapshot([font_size](ImeConfigSnapshot &s) { s.candidate_window_preedit_font_size = font_size; });
    return true;
}

namespace
{
bool IsValidCandidateTextColor(const std::string &color)
{
    if (color.empty() || color == "auto")
        return true;
    if (color.size() != 7 || color[0] != '#')
        return false;
    for (size_t i = 1; i < color.size(); ++i)
    {
        const unsigned char ch = static_cast<unsigned char>(color[i]);
        if (!std::isxdigit(ch))
            return false;
    }
    return true;
}
} // namespace

std::string GetConfiguredCandidateTextColor()
{
    return CurrentConfigSnapshot()->candidate_text_color;
}

bool SetConfiguredCandidateTextColor(const std::string &color)
{
    const std::string normalized = color.empty() ? "auto" : color;
    if (!IsValidCandidateTextColor(normalized))
        return false;
    if (!WriteConfiguredValue("appearance", "cand_text_color", EscapeTomlBasicString(normalized)))
        return false;
    UpdateConfigSnapshot([&normalized](ImeConfigSnapshot &s) { s.candidate_text_color = normalized; });
    return true;
}

std::string GetConfiguredCandidateWindowLayout()
{
    return CurrentConfigSnapshot()->candidate_window_layout;
}

bool SetConfiguredCandidateWindowLayout(const std::string &layout)
{
    if (layout != "vertical" && layout != "horizontal")
    {
        return false;
    }

    if (!WriteConfiguredValue("appearance", "candidate_window_layout", EscapeTomlBasicString(layout)))
    {
        return false;
    }
    UpdateConfigSnapshot([&layout](ImeConfigSnapshot &s) { s.candidate_window_layout = layout; });
    return true;
}

bool GetConfiguredCandidateWindowFollowCursor()
{
    return CurrentConfigSnapshot()->candidate_window_follow_cursor;
}

bool SetConfiguredCandidateWindowFollowCursor(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_window_follow_cursor", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.candidate_window_follow_cursor = enabled; });
    return true;
}

bool GetConfiguredCandidateWindowFitContent()
{
    return CurrentConfigSnapshot()->candidate_window_fit_content;
}

bool SetConfiguredCandidateWindowFitContent(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_window_fit_content", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.candidate_window_fit_content = enabled; });
    return true;
}

bool GetConfiguredCandidateWindowSingleLine()
{
    return CurrentConfigSnapshot()->candidate_window_single_line;
}

bool SetConfiguredCandidateWindowSingleLine(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_window_single_line", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.candidate_window_single_line = enabled; });
    return true;
}

std::string GetConfiguredCandidateSkin()
{
    return CurrentConfigSnapshot()->candidate_skin;
}

bool SetConfiguredCandidateSkin(const std::string &skin)
{
    if (!IsValidCandidateSkinId(skin))
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "candidate_skin", EscapeTomlBasicString(skin)))
    {
        return false;
    }
    UpdateConfigSnapshot([&skin](ImeConfigSnapshot &s) { s.candidate_skin = skin; });
    return true;
}

std::string GetConfiguredCandidateWindowPreeditStyle()
{
    return CurrentConfigSnapshot()->candidate_window_preedit_style;
}

bool SetConfiguredCandidateWindowPreeditStyle(const std::string &style)
{
    if (style != "pinyin" && style != "empty")
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "candidate_window_preedit_style", EscapeTomlBasicString(style)))
    {
        return false;
    }
    UpdateConfigSnapshot([&style](ImeConfigSnapshot &s) { s.candidate_window_preedit_style = style; });
    return true;
}

bool GetConfiguredCandidateWindowPreeditShuangpinQuanpin()
{
    return CurrentConfigSnapshot()->candidate_window_preedit_shuangpin_quanpin;
}

bool SetConfiguredCandidateWindowPreeditShuangpinQuanpin(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_window_preedit_shuangpin_quanpin", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.candidate_window_preedit_shuangpin_quanpin = enabled; });
    return true;
}

bool GetConfiguredCandidateFixedBadge()
{
    return CurrentConfigSnapshot()->candidate_fixed_badge;
}

bool SetConfiguredCandidateFixedBadge(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_fixed_badge", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.candidate_fixed_badge = enabled; });
    return true;
}

std::string GetConfiguredCandidateFixedBadgeStyle()
{
    return CurrentConfigSnapshot()->candidate_fixed_badge_style;
}

bool SetConfiguredCandidateFixedBadgeStyle(const std::string &style)
{
    if (!IsValidCandidateFixedBadgeStyle(style))
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "candidate_fixed_badge_style", EscapeTomlBasicString(style)))
    {
        return false;
    }
    UpdateConfigSnapshot([&style](ImeConfigSnapshot &s) { s.candidate_fixed_badge_style = style; });
    return true;
}

std::string GetConfiguredCandidateAiBadgeStyle()
{
    return CurrentConfigSnapshot()->candidate_ai_badge_style;
}

bool SetConfiguredCandidateAiBadgeStyle(const std::string &style)
{
    if (!IsValidCandidateAiBadgeStyle(style))
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "candidate_ai_badge_style", EscapeTomlBasicString(style)))
    {
        return false;
    }
    UpdateConfigSnapshot([&style](ImeConfigSnapshot &s) { s.candidate_ai_badge_style = style; });
    return true;
}

std::string GetConfiguredSettingsWindowLinger()
{
    return CurrentConfigSnapshot()->settings_window_linger;
}

bool SetConfiguredSettingsWindowLinger(const std::string &linger)
{
    if (!IsValidSettingsWindowLinger(linger))
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "settings_window_linger", EscapeTomlBasicString(linger)))
    {
        return false;
    }
    UpdateConfigSnapshot([&linger](ImeConfigSnapshot &s) { s.settings_window_linger = linger; });
    return true;
}

bool GetConfiguredSettingsLaunchAnimation()
{
    return CurrentConfigSnapshot()->settings_launch_animation;
}

bool SetConfiguredSettingsLaunchAnimation(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "settings_launch_animation", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.settings_launch_animation = enabled; });
    return true;
}
