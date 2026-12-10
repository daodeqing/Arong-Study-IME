#include "core/fcitx_ini.h"

#include "core/paths.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace arong_study {
namespace {

std::string Trim(std::string_view view) {
    const auto non_space = [](unsigned char c) { return !std::isspace(c); };
    const auto begin = std::find_if(view.begin(), view.end(), non_space);
    const auto end = std::find_if(view.rbegin(), view.rend(), non_space).base();
    return begin < end ? std::string(begin, end) : std::string{};
}

std::string ToLower(std::string_view view) {
    std::string out(view);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::vector<std::string> SplitLines(std::string_view content) {
    std::vector<std::string> lines;
    std::size_t pos = 0;
    while (pos < content.size()) {
        const std::size_t nl = content.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos) ? content.substr(pos) : content.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        lines.emplace_back(line);
        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }
    return lines;
}

std::optional<std::string> ParseSectionHeader(std::string_view line) {
    const std::string trimmed = Trim(line);
    if (trimmed.size() >= 2 && trimmed.front() == '[' && trimmed.back() == ']') {
        return trimmed.substr(1, trimmed.size() - 2);
    }
    return std::nullopt;
}

constexpr std::size_t kMaxFcitxIniBytes = 1024U * 1024U;

bool ReadFileToString(const std::filesystem::path &path, std::string *out) {
    return ReadFileBounded(path, kMaxFcitxIniBytes, out);
}

} // namespace

std::optional<std::string> ReadIniValue(const std::filesystem::path &path, std::string_view wanted_section,
                                        std::string_view wanted_key) {
    std::string content;
    if (!ReadFileToString(path, &content)) {
        return std::nullopt;
    }
    bool in_section = false;
    for (const std::string &line : SplitLines(content)) {
        if (const auto section = ParseSectionHeader(line); section.has_value()) {
            in_section = (*section == wanted_section);
            continue;
        }
        if (!in_section) {
            continue;
        }
        const std::string trimmed = Trim(line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }
        const std::size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        if (Trim(std::string_view(trimmed).substr(0, eq)) == wanted_key) {
            return Trim(std::string_view(trimmed).substr(eq + 1));
        }
    }
    return std::nullopt;
}

bool SetIniValueAtomic(const std::filesystem::path &path, std::string_view wanted_section, std::string_view wanted_key,
                       std::string_view wanted_value, std::string *error_out) {
    std::string existing;
    const bool existed = ReadFileToString(path, &existing);
    unsigned int mode = 0600U;
#ifndef _WIN32
    if (existed) {
        struct stat st {};
        if (::stat(path.c_str(), &st) == 0) {
            mode = static_cast<unsigned int>(st.st_mode & 0777);
        }
    }
#endif

    const std::vector<std::string> lines = existed ? SplitLines(existing) : std::vector<std::string>{};
    std::ostringstream out;
    bool in_section = false;
    bool found_section = false;
    bool wrote_value = false;

    auto emit_value = [&] {
        if (!wrote_value) {
            out << wanted_key << '=' << wanted_value << '\n';
            wrote_value = true;
        }
    };

    for (const std::string &line : lines) {
        if (const auto section = ParseSectionHeader(line); section.has_value()) {
            if (in_section) {
                emit_value();
            }
            in_section = (*section == wanted_section);
            if (in_section) {
                found_section = true;
            }
            out << line << '\n';
            continue;
        }
        if (in_section) {
            const std::string trimmed = Trim(line);
            const std::size_t eq = trimmed.find('=');
            if (!trimmed.empty() && trimmed.front() != '#' && eq != std::string::npos &&
                Trim(std::string_view(trimmed).substr(0, eq)) == wanted_key) {
                emit_value();
                continue;
            }
        }
        out << line << '\n';
    }

    if (in_section) {
        emit_value();
    }
    if (!found_section) {
        if (!lines.empty()) {
            out << '\n';
        }
        out << '[' << wanted_section << "]\n";
        emit_value();
    }

    return WriteBytesAtomic(path, out.str(), mode, error_out);
}

bool ReadFcitxActiveByDefault(const std::filesystem::path &fcitx_config_path) {
    const auto val = ReadIniValue(fcitx_config_path, "Behavior", "ActiveByDefault");
    if (!val.has_value()) {
        return false;
    }
    const std::string lower = ToLower(*val);
    return lower == "true" || lower == "yes" || lower == "1" || lower == "on";
}

bool SetFcitxActiveByDefault(const std::filesystem::path &fcitx_config_path, bool active_by_default,
                             std::string *error_out) {
    return SetIniValueAtomic(fcitx_config_path, "Behavior", "ActiveByDefault", active_by_default ? "True" : "False",
                             error_out);
}

FcitxAltTriggerInfo InspectFcitxAltTriggerKeys(const std::filesystem::path &fcitx_config_path) {
    FcitxAltTriggerInfo info;
    std::string content;
    if (!ReadFileToString(fcitx_config_path, &content)) {
        return info;
    }
    info.file_exists = true;
    bool in_section = false;
    for (const std::string &line : SplitLines(content)) {
        if (const auto section = ParseSectionHeader(line); section.has_value()) {
            in_section = (*section == "Hotkey/AltTriggerKeys");
            if (in_section) {
                info.section_exists = true;
            }
            continue;
        }
        if (!in_section) {
            continue;
        }
        const std::string trimmed = Trim(line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }
        const std::size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string val = Trim(std::string_view(trimmed).substr(eq + 1));
        if (val.empty()) {
            continue;
        }
        info.keys.push_back(val);
        if (ToLower(val) == "shift_l") {
            info.has_shift_l = true;
        }
    }
    return info;
}

bool RemoveShiftLFromFcitxAltTriggerKeys(const std::filesystem::path &fcitx_config_path, bool *changed_out,
                                         std::string *error_out) {
    if (changed_out != nullptr) {
        *changed_out = false;
    }

    std::string existing;
    const bool existed = ReadFileToString(fcitx_config_path, &existing);
    std::error_code exist_ec;
    const bool file_present = std::filesystem::exists(fcitx_config_path, exist_ec);
    if (exist_ec || (file_present && !existed)) {
        if (error_out != nullptr) {
            *error_out = exist_ec ? exist_ec.message() : "Refusing to overwrite unreadable or oversized Fcitx5 config";
        }
        return false;
    }
    unsigned int mode = 0600U;
#ifndef _WIN32
    if (existed) {
        struct stat st {};
        if (::stat(fcitx_config_path.c_str(), &st) == 0) {
            mode = static_cast<unsigned int>(st.st_mode & 0777);
        }
    }
#endif

    if (existed) {
        const FcitxAltTriggerInfo info = InspectFcitxAltTriggerKeys(fcitx_config_path);
        if (info.section_exists && !info.has_shift_l) {
            return true;
        }
    }

    const std::vector<std::string> lines = existed ? SplitLines(existing) : std::vector<std::string>{};
    std::ostringstream out;
    bool in_section = false;
    bool found_section = false;
    std::size_t next_index = 0;

    for (const std::string &line : lines) {
        if (const auto section = ParseSectionHeader(line); section.has_value()) {
            in_section = (*section == "Hotkey/AltTriggerKeys");
            if (in_section) {
                found_section = true;
                next_index = 0;
            }
            out << line << '\n';
            continue;
        }
        if (in_section) {
            const std::string trimmed = Trim(line);
            const std::size_t eq = trimmed.find('=');
            if (!trimmed.empty() && trimmed.front() != '#' && eq != std::string::npos) {
                const std::string val = Trim(std::string_view(trimmed).substr(eq + 1));
                if (ToLower(val) == "shift_l") {
                    continue;
                }
                if (!val.empty()) {
                    out << next_index++ << '=' << val << '\n';
                }
                continue;
            }
        }
        out << line << '\n';
    }

    if (!found_section) {
        if (!lines.empty()) {
            out << '\n';
        }
        out << "[Hotkey/AltTriggerKeys]\n";
    }

    if (!WriteBytesAtomic(fcitx_config_path, out.str(), mode, error_out)) {
        return false;
    }
    if (changed_out != nullptr) {
        *changed_out = true;
    }
    return true;
}

} // namespace arong_study
