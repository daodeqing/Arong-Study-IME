#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace arong_study {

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

} // namespace arong_study
