// 明暗主题：全局主题模式、各界面的主题覆盖，以及按系统「应用使用浅色主题」解析出实际主题。
#include "config/ime_config_internal.h"
#include <Windows.h>
#include <winreg.h>
#include <string>

using namespace ime_config_detail;

namespace
{
std::string NormalizeThemeMode(const std::string &mode)
{
    if (mode == "light" || mode == "system")
        return mode;
    if (mode == "auto")
        return "system";
    return "dark";
}

std::string NormalizeSurfaceTheme(const std::string &theme)
{
    if (theme == "light" || theme == "dark" || theme == "follow")
        return theme;
    return "follow";
}

bool SetSurfaceThemeValue(const char *key, const std::string &theme, std::string ImeConfigSnapshot::*field)
{
    const std::string normalized = NormalizeSurfaceTheme(theme);
    if (theme != "light" && theme != "dark" && theme != "follow")
        return false;
    if (!WriteConfiguredValue("appearance", key, EscapeTomlBasicString(normalized)))
        return false;
    UpdateConfigSnapshot([field, &normalized](ImeConfigSnapshot &s) { s.*field = normalized; });
    return true;
}
} // namespace

bool IsSystemAppsLightTheme()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                      KEY_READ, &key) != ERROR_SUCCESS)
    {
        return false;
    }
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LONG result =
        RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && value != 0;
}

std::string ResolveConfiguredTheme(const std::string &surface_theme)
{
    const std::string surface = NormalizeSurfaceTheme(surface_theme);
    if (surface == "light" || surface == "dark")
        return surface;
    const std::string theme_mode = CurrentConfigSnapshot()->theme_mode;
    if (theme_mode == "light")
        return "light";
    if (theme_mode == "system" || theme_mode == "auto")
        return IsSystemAppsLightTheme() ? "light" : "dark";
    return "dark";
}

std::string GetConfiguredThemeMode()
{
    return CurrentConfigSnapshot()->theme_mode;
}

bool SetConfiguredThemeMode(const std::string &mode)
{
    if (mode != "dark" && mode != "light" && mode != "system" && mode != "auto")
        return false;
    const std::string normalized = NormalizeThemeMode(mode);
    if (!WriteConfiguredValue("appearance", "theme_mode", EscapeTomlBasicString(normalized)))
        return false;
    UpdateConfigSnapshot([&normalized](ImeConfigSnapshot &s) { s.theme_mode = normalized; });
    return true;
}

std::string GetConfiguredThemeSettings()
{
    return CurrentConfigSnapshot()->theme_settings;
}

bool SetConfiguredThemeSettings(const std::string &theme)
{
    return SetSurfaceThemeValue("theme_settings", theme, &ImeConfigSnapshot::theme_settings);
}

std::string GetConfiguredThemeCand()
{
    return CurrentConfigSnapshot()->theme_cand;
}

bool SetConfiguredThemeCand(const std::string &theme)
{
    return SetSurfaceThemeValue("theme_cand", theme, &ImeConfigSnapshot::theme_cand);
}

std::string GetConfiguredThemeFtb()
{
    return CurrentConfigSnapshot()->theme_ftb;
}

bool SetConfiguredThemeFtb(const std::string &theme)
{
    return SetSurfaceThemeValue("theme_ftb", theme, &ImeConfigSnapshot::theme_ftb);
}

std::string GetConfiguredThemeMenu()
{
    return CurrentConfigSnapshot()->theme_menu;
}

bool SetConfiguredThemeMenu(const std::string &theme)
{
    return SetSurfaceThemeValue("theme_menu", theme, &ImeConfigSnapshot::theme_menu);
}

std::string GetConfiguredThemeEmoji()
{
    return CurrentConfigSnapshot()->theme_emoji;
}

bool SetConfiguredThemeEmoji(const std::string &theme)
{
    return SetSurfaceThemeValue("theme_emoji", theme, &ImeConfigSnapshot::theme_emoji);
}

std::string GetConfiguredThemeScreenKeyboard()
{
    return CurrentConfigSnapshot()->theme_screen_keyboard;
}

bool SetConfiguredThemeScreenKeyboard(const std::string &theme)
{
    return SetSurfaceThemeValue("theme_screen_keyboard", theme, &ImeConfigSnapshot::theme_screen_keyboard);
}

std::string GetConfiguredThemeHandwriting()
{
    return CurrentConfigSnapshot()->theme_handwriting;
}

bool SetConfiguredThemeHandwriting(const std::string &theme)
{
    return SetSurfaceThemeValue("theme_handwriting", theme, &ImeConfigSnapshot::theme_handwriting);
}

std::string GetConfiguredThemeVoice()
{
    return CurrentConfigSnapshot()->theme_voice;
}

bool SetConfiguredThemeVoice(const std::string &theme)
{
    return SetSurfaceThemeValue("theme_voice", theme, &ImeConfigSnapshot::theme_voice);
}
