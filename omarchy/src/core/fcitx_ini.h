#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arong_study {

struct FcitxAltTriggerInfo {
    bool file_exists = false;
    bool section_exists = false;
    bool has_shift_l = false;
    std::vector<std::string> keys;
};

std::optional<std::string> ReadIniValue(const std::filesystem::path &path, std::string_view wanted_section,
                                        std::string_view wanted_key);

// Atomically updates a key under a section in an INI-style file while writing through symlinks.
bool SetIniValueAtomic(const std::filesystem::path &path, std::string_view wanted_section, std::string_view wanted_key,
                       std::string_view wanted_value, std::string *error_out = nullptr);

// Reads [Behavior] ActiveByDefault from Fcitx5's config file (returns false when absent).
bool ReadFcitxActiveByDefault(const std::filesystem::path &fcitx_config_path);

// Writes [Behavior] ActiveByDefault=True|False atomically through symlinks.
bool SetFcitxActiveByDefault(const std::filesystem::path &fcitx_config_path, bool active_by_default,
                             std::string *error_out = nullptr);

// Inspects [Hotkey/AltTriggerKeys] in Fcitx5's config file for Shift_L conflicts.
FcitxAltTriggerInfo InspectFcitxAltTriggerKeys(const std::filesystem::path &fcitx_config_path);

// Atomically removes Shift_L from [Hotkey/AltTriggerKeys] while preserving all other keys and comments,
// re-indexing remaining entries cleanly and retaining an explicit [Hotkey/AltTriggerKeys] section so Fcitx5
// does not fall back to a built-in Shift_L default.
bool RemoveShiftLFromFcitxAltTriggerKeys(const std::filesystem::path &fcitx_config_path, bool *changed_out = nullptr,
                                         std::string *error_out = nullptr);

} // namespace arong_study
