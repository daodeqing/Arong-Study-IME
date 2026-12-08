#include "core/api_client.h"
#include "core/cet_dictionary.h"
#include "core/config.h"
#include "core/openai_url.h"
#include "core/prompt_presets.h"

#include <nlohmann/json.hpp>
#include <systemd/sd-bus.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef ARONG_STUDY_VERSION
#define ARONG_STUDY_VERSION "0.9.2"
#endif

namespace {

constexpr const char *kFcitxService = "org.fcitx.Fcitx5";
constexpr const char *kControllerPath = "/controller";
constexpr const char *kControllerIface = "org.fcitx.Fcitx.Controller1";
constexpr const char *kArongPath = "/org/fcitx/Fcitx5/ArongStudy";
constexpr const char *kArongIface = "org.fcitx.Fcitx5.ArongStudy1";
constexpr const char *kPluginId = "community.arong-study-ime";
constexpr const char *kDefaultPluginDir = "/usr/share/arong-study-ime/omarchy-plugin";

volatile std::sig_atomic_t g_stop_requested = 0;
int g_signal_pipe_write_fd = -1;

void HandleStopSignal(int /*signum*/) {
    const int saved_errno = errno;
    g_stop_requested = 1;
    if (g_signal_pipe_write_fd >= 0) {
        const char byte = 1;
        if (::write(g_signal_pipe_write_fd, &byte, 1) < 0) {
            // Best-effort wakeup in signal handler.
        }
    }
    errno = saved_errno;
}

struct BusDeleter {
    void operator()(sd_bus *bus) const noexcept {
        if (bus != nullptr) {
            sd_bus_flush_close_unref(bus);
        }
    }
};
using BusPtr = std::unique_ptr<sd_bus, BusDeleter>;

struct MsgDeleter {
    void operator()(sd_bus_message *msg) const noexcept {
        if (msg != nullptr) {
            sd_bus_message_unref(msg);
        }
    }
};
using MsgPtr = std::unique_ptr<sd_bus_message, MsgDeleter>;

struct SlotDeleter {
    void operator()(sd_bus_slot *slot) const noexcept {
        if (slot != nullptr) {
            sd_bus_slot_unref(slot);
        }
    }
};
using SlotPtr = std::unique_ptr<sd_bus_slot, SlotDeleter>;

struct BusError {
    sd_bus_error raw{};

    BusError() = default;
    ~BusError() {
        sd_bus_error_free(&raw);
    }
    BusError(const BusError &) = delete;
    BusError &operator=(const BusError &) = delete;

    std::string Message() const {
        if (raw.message != nullptr && raw.message[0] != '\0') {
            return raw.message;
        }
        if (raw.name != nullptr && raw.name[0] != '\0') {
            return raw.name;
        }
        return {};
    }
};

struct FdGuard {
    int fd = -1;
    explicit FdGuard(int value = -1) noexcept : fd(value) {}
    ~FdGuard() {
        Reset();
    }
    FdGuard(const FdGuard &) = delete;
    FdGuard &operator=(const FdGuard &) = delete;
    void Reset(int next = -1) noexcept {
        if (fd >= 0) {
            ::close(fd);
        }
        fd = next;
    }
};

struct Options {
    std::string command;
    std::string arg;
    std::filesystem::path config_root;
    std::filesystem::path state_root;
    std::filesystem::path plugin_dir;
    std::string endpoint_override;
    std::string model_override;
    std::string provider_override;
    bool dry_run = false;
    bool no_plugin = false;
    bool waybar = false;
    bool pause_on_exit = false;
    bool json_output = false;
};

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

std::filesystem::path ResolveConfigRoot(const Options &opts) {
    if (!opts.config_root.empty()) {
        return opts.config_root;
    }
    if (const char *xdg = std::getenv("XDG_CONFIG_HOME"); xdg != nullptr && xdg[0] != '\0') {
        return std::filesystem::path(xdg);
    }
    if (const char *home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        return std::filesystem::path(home) / ".config";
    }
    return std::filesystem::path(".") / ".config";
}

std::filesystem::path ResolveFcitxDir(const Options &opts) {
    return ResolveConfigRoot(opts) / "fcitx5";
}

std::filesystem::path ResolveFcitxConfigPath(const Options &opts) {
    return ResolveFcitxDir(opts) / "config";
}

std::filesystem::path ResolveFcitxProfilePath(const Options &opts) {
    return ResolveFcitxDir(opts) / "profile";
}

std::filesystem::path ResolvePluginDir(const Options &opts) {
    if (!opts.plugin_dir.empty()) {
        return opts.plugin_dir;
    }
    return std::filesystem::path(kDefaultPluginDir);
}

bool WriteFileAtomic(const std::filesystem::path &path, std::string_view content, mode_t mode,
                     std::string *error_out = nullptr) {
    std::error_code ec;
    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (error_out != nullptr) {
                *error_out = "Failed to create directory " + parent.string() + ": " + ec.message();
            }
            return false;
        }
    }

    std::string tmpl = path.string() + ".tmp.XXXXXX";
    std::vector<char> mutable_tmpl(tmpl.begin(), tmpl.end());
    mutable_tmpl.push_back('\0');

    const int fd = ::mkstemp(mutable_tmpl.data());
    if (fd < 0) {
        if (error_out != nullptr) {
            *error_out = std::string("mkstemp failed: ") + std::strerror(errno);
        }
        return false;
    }
    const std::string tmp_path(mutable_tmpl.data());
    auto cleanup_tmp = [&] {
        ::close(fd);
        ::unlink(tmp_path.c_str());
    };

    if (::fchmod(fd, mode) != 0) {
        if (error_out != nullptr) {
            *error_out = std::string("fchmod failed: ") + std::strerror(errno);
        }
        cleanup_tmp();
        return false;
    }

    std::size_t written = 0;
    while (written < content.size()) {
        const ssize_t n = ::write(fd, content.data() + written, content.size() - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (error_out != nullptr) {
                *error_out = std::string("write failed: ") + std::strerror(errno);
            }
            cleanup_tmp();
            return false;
        }
        written += static_cast<std::size_t>(n);
    }

    if (::fsync(fd) != 0) {
        if (error_out != nullptr) {
            *error_out = std::string("fsync failed: ") + std::strerror(errno);
        }
        cleanup_tmp();
        return false;
    }
    if (::close(fd) != 0) {
        ::unlink(tmp_path.c_str());
        if (error_out != nullptr) {
            *error_out = std::string("close failed: ") + std::strerror(errno);
        }
        return false;
    }
    if (::rename(tmp_path.c_str(), path.c_str()) != 0) {
        ::unlink(tmp_path.c_str());
        if (error_out != nullptr) {
            *error_out = std::string("rename failed: ") + std::strerror(errno);
        }
        return false;
    }
    return true;
}

bool ReadFileToString(const std::filesystem::path &path, std::string *out, std::string *error_out = nullptr) {
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in) {
        if (error_out != nullptr) {
            *error_out = "Could not open file: " + path.string();
        }
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (!in && !in.eof()) {
        if (error_out != nullptr) {
            *error_out = "Failed reading file: " + path.string();
        }
        return false;
    }
    *out = ss.str();
    return true;
}

bool CopyFileAtomic(const std::filesystem::path &src, const std::filesystem::path &dst,
                    std::string *error_out = nullptr) {
    std::string content;
    if (!ReadFileToString(src, &content, error_out)) {
        return false;
    }
    mode_t mode = S_IRUSR | S_IWUSR;
    struct stat st {};
    if (::stat(src.c_str(), &st) == 0) {
        mode = static_cast<mode_t>(st.st_mode & 0777);
    }
    return WriteFileAtomic(dst, content, mode, error_out);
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
                       std::string_view wanted_value, std::string *error_out = nullptr) {
    std::string existing;
    const bool existed = ReadFileToString(path, &existing);
    mode_t mode = S_IRUSR | S_IWUSR;
    if (existed) {
        struct stat st {};
        if (::stat(path.c_str(), &st) == 0) {
            mode = static_cast<mode_t>(st.st_mode & 0777);
        }
    }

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

    return WriteFileAtomic(path, out.str(), mode, error_out);
}

std::string ReadStartupLanguage(const std::filesystem::path &fcitx_config) {
    const auto val = ReadIniValue(fcitx_config, "Behavior", "ActiveByDefault");
    if (!val.has_value()) {
        return "en";
    }
    const std::string lower = ToLower(*val);
    if (lower == "true" || lower == "yes" || lower == "1" || lower == "on") {
        return "cn";
    }
    return "en";
}

struct ClassicUiInfo {
    bool present = false;
    std::string theme;
    std::string dark_theme;
    std::string scale_with_dpi;
};

bool IsCustomThirdPartyTheme(std::string_view theme) {
    const std::string lower = ToLower(Trim(theme));
    return !lower.empty() && lower != "default" && lower != "default-dark" && lower != "omarchy";
}

ClassicUiInfo InspectClassicUiTheme(const std::filesystem::path &classicui_path) {
    ClassicUiInfo info;
    std::string content;
    if (!ReadFileToString(classicui_path, &content)) {
        return info;
    }
    info.present = true;
    for (const std::string &line : SplitLines(content)) {
        if (ParseSectionHeader(line).has_value()) {
            break;
        }
        const std::string trimmed = Trim(line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }
        const std::size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = Trim(std::string_view(trimmed).substr(0, eq));
        const std::string val = Trim(std::string_view(trimmed).substr(eq + 1));
        if (key == "Theme") {
            info.theme = val;
        } else if (key == "DarkTheme") {
            info.dark_theme = val;
        } else if (key == "ScaleWithDPI") {
            info.scale_with_dpi = val;
        }
    }
    return info;
}

struct EnvironmentDInfo {
    bool found = false;
    std::filesystem::path path;
    bool has_xmodifiers_fcitx = false;
    bool has_gtk_im_fcitx = false;
};

EnvironmentDInfo InspectEnvironmentD(const std::filesystem::path &cfg_root, bool include_system_dirs) {
    std::vector<std::filesystem::path> candidates = {
        cfg_root / "environment.d" / "10-omarchy-fcitx.conf",
        cfg_root / "environment.d" / "fcitx.conf",
    };
    if (include_system_dirs) {
        candidates.emplace_back("/etc/environment.d/10-omarchy-fcitx.conf");
        candidates.emplace_back("/etc/environment.d/fcitx.conf");
    }

    EnvironmentDInfo info;
    std::error_code ec;
    for (const auto &cand : candidates) {
        if (!std::filesystem::is_regular_file(cand, ec)) {
            continue;
        }
        std::string content;
        if (!ReadFileToString(cand, &content)) {
            continue;
        }
        info.found = true;
        info.path = cand;
        for (const std::string &line : SplitLines(content)) {
            const std::string trimmed = Trim(line);
            if (trimmed.empty() || trimmed.front() == '#') {
                continue;
            }
            const std::size_t eq = trimmed.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const std::string key = Trim(std::string_view(trimmed).substr(0, eq));
            std::string val = Trim(std::string_view(trimmed).substr(eq + 1));
            if (val.size() >= 2 &&
                ((val.front() == '"' && val.back() == '"') || (val.front() == '\'' && val.back() == '\''))) {
                val = val.substr(1, val.size() - 2);
            }
            if (key == "XMODIFIERS" && val.find("fcitx") != std::string::npos) {
                info.has_xmodifiers_fcitx = true;
            } else if (key == "GTK_IM_MODULE" && val == "fcitx") {
                info.has_gtk_im_fcitx = true;
            }
        }
        return info;
    }
    return info;
}

struct ImEntry {
    std::string name;
    std::string layout;
};

bool ProfileHasArongStudy(const std::filesystem::path &profile_path) {
    std::string content;
    if (!ReadFileToString(profile_path, &content)) {
        return false;
    }
    bool in_group0_item = false;
    for (const std::string &line : SplitLines(content)) {
        if (const auto section = ParseSectionHeader(line); section.has_value()) {
            in_group0_item = (section->rfind("Groups/0/Items/", 0) == 0);
            continue;
        }
        if (!in_group0_item) {
            continue;
        }
        const std::string trimmed = Trim(line);
        const std::size_t eq = trimmed.find('=');
        if (eq != std::string::npos && Trim(std::string_view(trimmed).substr(0, eq)) == "Name" &&
            Trim(std::string_view(trimmed).substr(eq + 1)) == "arongstudy") {
            return true;
        }
    }
    return false;
}

bool EditProfileFile(const std::filesystem::path &profile_path, bool add_arongstudy, std::string *error_out = nullptr) {
    std::string content;
    const bool existed = ReadFileToString(profile_path, &content);
    mode_t mode = S_IRUSR | S_IWUSR;
    if (existed) {
        struct stat st {};
        if (::stat(profile_path.c_str(), &st) == 0) {
            mode = static_cast<mode_t>(st.st_mode & 0777);
        }
    }

    if (!existed) {
        if (!add_arongstudy) {
            return true;
        }
        const std::string default_profile = "[Groups/0]\n"
                                            "Name=Default\n"
                                            "Default Layout=us\n"
                                            "DefaultIM=arongstudy\n"
                                            "\n"
                                            "[Groups/0/Items/0]\n"
                                            "Name=keyboard-us\n"
                                            "Layout=\n"
                                            "\n"
                                            "[Groups/0/Items/1]\n"
                                            "Name=arongstudy\n"
                                            "Layout=\n"
                                            "\n"
                                            "[GroupOrder]\n"
                                            "0=Default\n";
        return WriteFileAtomic(profile_path, default_profile, mode, error_out);
    }

    struct SectionBlock {
        std::string header;
        std::vector<std::string> lines;
    };

    std::vector<std::string> preamble;
    std::vector<SectionBlock> sections;
    for (const std::string &line : SplitLines(content)) {
        if (const auto hdr = ParseSectionHeader(line); hdr.has_value()) {
            sections.push_back(SectionBlock{*hdr, {}});
        } else if (sections.empty()) {
            preamble.push_back(line);
        } else {
            sections.back().lines.push_back(line);
        }
    }

    std::vector<ImEntry> items;
    std::vector<SectionBlock> kept_sections;
    std::size_t insert_pos = std::string::npos;

    for (const SectionBlock &sec : sections) {
        if (sec.header.rfind("Groups/0/Items/", 0) == 0) {
            if (insert_pos == std::string::npos) {
                insert_pos = kept_sections.size();
            }
            ImEntry entry;
            for (const std::string &line : sec.lines) {
                const std::string trimmed = Trim(line);
                const std::size_t eq = trimmed.find('=');
                if (eq == std::string::npos) {
                    continue;
                }
                const std::string key = Trim(std::string_view(trimmed).substr(0, eq));
                const std::string val = Trim(std::string_view(trimmed).substr(eq + 1));
                if (key == "Name") {
                    entry.name = val;
                } else if (key == "Layout") {
                    entry.layout = val;
                }
            }
            if (!entry.name.empty()) {
                items.push_back(std::move(entry));
            }
        } else {
            kept_sections.push_back(sec);
        }
    }

    if (add_arongstudy) {
        if (items.empty()) {
            items.push_back(ImEntry{"keyboard-us", ""});
        }
        const bool already_present =
            std::any_of(items.begin(), items.end(), [](const ImEntry &e) { return e.name == "arongstudy"; });
        if (!already_present) {
            items.push_back(ImEntry{"arongstudy", ""});
        }
    } else {
        items.erase(std::remove_if(items.begin(), items.end(), [](const ImEntry &e) { return e.name == "arongstudy"; }),
                    items.end());
    }

    if (insert_pos == std::string::npos) {
        for (std::size_t i = 0; i < kept_sections.size(); ++i) {
            if (kept_sections[i].header == "Groups/0") {
                insert_pos = i + 1;
                break;
            }
        }
        if (insert_pos == std::string::npos) {
            kept_sections.push_back(SectionBlock{"Groups/0", {"Name=Default", "Default Layout=us"}});
            insert_pos = kept_sections.size();
        }
    }

    std::vector<SectionBlock> rebuilt_items;
    for (std::size_t i = 0; i < items.size(); ++i) {
        SectionBlock blk;
        blk.header = "Groups/0/Items/" + std::to_string(i);
        blk.lines.push_back("Name=" + items[i].name);
        blk.lines.push_back("Layout=" + items[i].layout);
        rebuilt_items.push_back(std::move(blk));
    }
    kept_sections.insert(kept_sections.begin() + static_cast<std::ptrdiff_t>(insert_pos), rebuilt_items.begin(),
                         rebuilt_items.end());

    std::ostringstream out;
    for (const std::string &line : preamble) {
        out << line << '\n';
    }
    for (std::size_t i = 0; i < kept_sections.size(); ++i) {
        if (i > 0 || !preamble.empty()) {
            out << '\n';
        }
        out << '[' << kept_sections[i].header << "]\n";
        for (const std::string &line : kept_sections[i].lines) {
            if (!line.empty()) {
                out << line << '\n';
            }
        }
    }
    return WriteFileAtomic(profile_path, out.str(), mode, error_out);
}

bool CommandExistsOnPath(std::string_view cmd) {
    if (cmd.empty()) {
        return false;
    }
    if (cmd.find('/') != std::string_view::npos) {
        return ::access(std::string(cmd).c_str(), X_OK) == 0;
    }
    const char *path_env = std::getenv("PATH");
    if (path_env == nullptr) {
        return false;
    }
    std::string_view path_sv(path_env);
    std::size_t start = 0;
    while (start <= path_sv.size()) {
        const std::size_t colon = path_sv.find(':', start);
        const std::string_view dir =
            (colon == std::string_view::npos) ? path_sv.substr(start) : path_sv.substr(start, colon - start);
        const std::filesystem::path candidate =
            (dir.empty() ? std::filesystem::path(".") : std::filesystem::path(dir)) / cmd;
        if (::access(candidate.c_str(), X_OK) == 0) {
            return true;
        }
        if (colon == std::string_view::npos) {
            break;
        }
        start = colon + 1;
    }
    return false;
}

bool RunProcess(const std::vector<std::string> &argv, bool capture_stdout, std::string *stdout_out,
                int *exit_code_out) {
    if (argv.empty()) {
        return false;
    }

    int pipe_fds[2] = {-1, -1};
    if (capture_stdout) {
        if (::pipe(pipe_fds) != 0) {
            return false;
        }
    }
    FdGuard read_end(pipe_fds[0]);
    FdGuard write_end(pipe_fds[1]);

    std::vector<char *> c_argv;
    c_argv.reserve(argv.size() + 1);
    for (const std::string &arg : argv) {
        c_argv.push_back(const_cast<char *>(arg.c_str()));
    }
    c_argv.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) {
        return false;
    }

    if (pid == 0) {
        if (capture_stdout) {
            ::dup2(write_end.fd, STDOUT_FILENO);
            const int devnull = ::open("/dev/null", O_WRONLY);
            if (devnull >= 0) {
                ::dup2(devnull, STDERR_FILENO);
                ::close(devnull);
            }
            ::close(read_end.fd);
            ::close(write_end.fd);
        }
        ::execvp(c_argv[0], c_argv.data());
        ::_exit(127);
    }

    write_end.Reset();
    if (capture_stdout) {
        std::string captured;
        std::array<char, 1024> buf{};
        for (;;) {
            const ssize_t n = ::read(read_end.fd, buf.data(), buf.size());
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (n == 0) {
                break;
            }
            captured.append(buf.data(), static_cast<std::size_t>(n));
        }
        if (stdout_out != nullptr) {
            *stdout_out = std::move(captured);
        }
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return false;
        }
    }
    if (exit_code_out != nullptr) {
        if (WIFEXITED(status)) {
            *exit_code_out = WEXITSTATUS(status);
        } else {
            *exit_code_out = 128 + WTERMSIG(status);
        }
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool AddonBinaryPresent() {
    if (const char *env_override = std::getenv("ARONG_ADDON_SO_PATH");
        env_override != nullptr && env_override[0] != '\0') {
        std::error_code ec;
        return std::filesystem::exists(env_override, ec);
    }
    static constexpr std::array<const char *, 4> kPaths = {
        "/usr/lib/fcitx5/libarongstudy.so",
        "/usr/lib64/fcitx5/libarongstudy.so",
        "/usr/local/lib/fcitx5/libarongstudy.so",
        "/usr/lib/x86_64-linux-gnu/fcitx5/libarongstudy.so",
    };
    std::error_code ec;
    for (const char *path : kPaths) {
        if (std::filesystem::exists(path, ec)) {
            return true;
        }
    }
    return false;
}

BusPtr OpenUserBus() {
    sd_bus *raw = nullptr;
    if (sd_bus_open_user(&raw) < 0 || raw == nullptr) {
        return nullptr;
    }
    return BusPtr(raw);
}

bool QueryArongStudyStatus(sd_bus *bus, nlohmann::json *json_out) {
    if (bus == nullptr) {
        return false;
    }
    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r =
        sd_bus_call_method(bus, kFcitxService, kArongPath, kArongIface, "GetStatus", &err.raw, &raw_reply, "");
    MsgPtr reply(raw_reply);
    if (r < 0 || !reply) {
        return false;
    }
    const char *payload = nullptr;
    if (sd_bus_message_read(reply.get(), "s", &payload) < 0 || payload == nullptr) {
        return false;
    }
    auto parsed = nlohmann::json::parse(payload, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return false;
    }
    *json_out = std::move(parsed);
    return true;
}

bool CallArongStudyVoid(sd_bus *bus, const char *method, std::string *error_out = nullptr) {
    if (bus == nullptr) {
        if (error_out != nullptr) {
            *error_out = "D-Bus user session is unavailable";
        }
        return false;
    }
    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r = sd_bus_call_method(bus, kFcitxService, kArongPath, kArongIface, method, &err.raw, &raw_reply, "");
    MsgPtr reply(raw_reply);
    if (r < 0) {
        if (error_out != nullptr) {
            *error_out = err.Message().empty() ? std::strerror(-r) : err.Message();
        }
        return false;
    }
    return true;
}

bool CallArongStudyString(sd_bus *bus, const char *method, const std::string &arg, std::string *error_out = nullptr) {
    if (bus == nullptr) {
        if (error_out != nullptr) {
            *error_out = "D-Bus user session is unavailable";
        }
        return false;
    }
    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r =
        sd_bus_call_method(bus, kFcitxService, kArongPath, kArongIface, method, &err.raw, &raw_reply, "s", arg.c_str());
    MsgPtr reply(raw_reply);
    if (r < 0) {
        if (error_out != nullptr) {
            *error_out = err.Message().empty() ? std::strerror(-r) : err.Message();
        }
        return false;
    }
    return true;
}

bool CallControllerVoid(sd_bus *bus, const char *method, std::string *error_out = nullptr) {
    if (bus == nullptr) {
        if (error_out != nullptr) {
            *error_out = "D-Bus user session is unavailable";
        }
        return false;
    }
    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r =
        sd_bus_call_method(bus, kFcitxService, kControllerPath, kControllerIface, method, &err.raw, &raw_reply, "");
    MsgPtr reply(raw_reply);
    if (r < 0) {
        if (error_out != nullptr) {
            *error_out = err.Message().empty() ? std::strerror(-r) : err.Message();
        }
        return false;
    }
    return true;
}

bool CallControllerString(sd_bus *bus, const char *method, const std::string &arg, std::string *error_out = nullptr) {
    if (bus == nullptr) {
        if (error_out != nullptr) {
            *error_out = "D-Bus user session is unavailable";
        }
        return false;
    }
    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r = sd_bus_call_method(bus, kFcitxService, kControllerPath, kControllerIface, method, &err.raw,
                                     &raw_reply, "s", arg.c_str());
    MsgPtr reply(raw_reply);
    if (r < 0) {
        if (error_out != nullptr) {
            *error_out = err.Message().empty() ? std::strerror(-r) : err.Message();
        }
        return false;
    }
    return true;
}

bool QueryControllerStateAndIm(sd_bus *bus, int *state_out, std::string *im_out) {
    if (bus == nullptr) {
        return false;
    }
    BusError err1;
    sd_bus_message *raw_state = nullptr;
    if (sd_bus_call_method(bus, kFcitxService, kControllerPath, kControllerIface, "State", &err1.raw, &raw_state, "") <
            0 ||
        raw_state == nullptr) {
        return false;
    }
    MsgPtr state_reply(raw_state);
    int32_t state_val = 0;
    if (sd_bus_message_read(state_reply.get(), "i", &state_val) < 0) {
        return false;
    }

    BusError err2;
    sd_bus_message *raw_im = nullptr;
    std::string im_val;
    if (sd_bus_call_method(bus, kFcitxService, kControllerPath, kControllerIface, "CurrentInputMethod", &err2.raw,
                           &raw_im, "") >= 0 &&
        raw_im != nullptr) {
        MsgPtr im_reply(raw_im);
        const char *im_cstr = nullptr;
        if (sd_bus_message_read(im_reply.get(), "s", &im_cstr) >= 0 && im_cstr != nullptr) {
            im_val = im_cstr;
        }
    }

    if (state_out != nullptr) {
        *state_out = static_cast<int>(state_val);
    }
    if (im_out != nullptr) {
        *im_out = std::move(im_val);
    }
    return true;
}

bool QueryControllerGroupInfo(sd_bus *bus, std::string *group_out, std::string *default_layout_out,
                              std::vector<ImEntry> *items_out) {
    if (bus == nullptr) {
        return false;
    }
    BusError err1;
    sd_bus_message *raw_group = nullptr;
    if (sd_bus_call_method(bus, kFcitxService, kControllerPath, kControllerIface, "CurrentInputMethodGroup", &err1.raw,
                           &raw_group, "") < 0 ||
        raw_group == nullptr) {
        return false;
    }
    MsgPtr group_reply(raw_group);
    const char *group_cstr = nullptr;
    if (sd_bus_message_read(group_reply.get(), "s", &group_cstr) < 0 || group_cstr == nullptr) {
        return false;
    }
    const std::string group_name(group_cstr);

    BusError err2;
    sd_bus_message *raw_info = nullptr;
    if (sd_bus_call_method(bus, kFcitxService, kControllerPath, kControllerIface, "InputMethodGroupInfo", &err2.raw,
                           &raw_info, "s", group_name.c_str()) < 0 ||
        raw_info == nullptr) {
        return false;
    }
    MsgPtr info_reply(raw_info);

    const char *layout_cstr = nullptr;
    if (sd_bus_message_read(info_reply.get(), "s", &layout_cstr) < 0 || layout_cstr == nullptr) {
        return false;
    }
    std::string layout(layout_cstr);

    if (sd_bus_message_enter_container(info_reply.get(), 'a', "(ss)") < 0) {
        return false;
    }
    std::vector<ImEntry> items;
    for (;;) {
        const char *im_name = nullptr;
        const char *im_layout = nullptr;
        const int r = sd_bus_message_read(info_reply.get(), "(ss)", &im_name, &im_layout);
        if (r < 0) {
            return false;
        }
        if (r == 0) {
            break;
        }
        items.push_back(ImEntry{im_name != nullptr ? im_name : "", im_layout != nullptr ? im_layout : ""});
    }
    if (sd_bus_message_exit_container(info_reply.get()) < 0) {
        return false;
    }

    if (group_out != nullptr) {
        *group_out = group_name;
    }
    if (default_layout_out != nullptr) {
        *default_layout_out = std::move(layout);
    }
    if (items_out != nullptr) {
        *items_out = std::move(items);
    }
    return true;
}

bool SetControllerGroupInfo(sd_bus *bus, const std::string &group, const std::string &default_layout,
                            const std::vector<ImEntry> &items, std::string *error_out = nullptr) {
    if (bus == nullptr) {
        if (error_out != nullptr) {
            *error_out = "D-Bus user session is unavailable";
        }
        return false;
    }
    sd_bus_message *raw_call = nullptr;
    if (sd_bus_message_new_method_call(bus, &raw_call, kFcitxService, kControllerPath, kControllerIface,
                                       "SetInputMethodGroupInfo") < 0 ||
        raw_call == nullptr) {
        if (error_out != nullptr) {
            *error_out = "Failed to allocate SetInputMethodGroupInfo message";
        }
        return false;
    }
    MsgPtr call(raw_call);

    if (sd_bus_message_append(call.get(), "ss", group.c_str(), default_layout.c_str()) < 0 ||
        sd_bus_message_open_container(call.get(), 'a', "(ss)") < 0) {
        if (error_out != nullptr) {
            *error_out = "Failed to encode group header";
        }
        return false;
    }
    for (const ImEntry &item : items) {
        if (sd_bus_message_append(call.get(), "(ss)", item.name.c_str(), item.layout.c_str()) < 0) {
            if (error_out != nullptr) {
                *error_out = "Failed to encode input method entry";
            }
            return false;
        }
    }
    if (sd_bus_message_close_container(call.get()) < 0) {
        if (error_out != nullptr) {
            *error_out = "Failed to close group entry array";
        }
        return false;
    }

    BusError err;
    sd_bus_message *raw_reply = nullptr;
    const int r = sd_bus_call(bus, call.get(), 0, &err.raw, &raw_reply);
    MsgPtr reply(raw_reply);
    if (r < 0) {
        if (error_out != nullptr) {
            *error_out = err.Message().empty() ? std::strerror(-r) : err.Message();
        }
        return false;
    }
    return true;
}

bool IsArongStudyConfigured(sd_bus *bus, const std::filesystem::path &fcitx_profile) {
    std::vector<ImEntry> items;
    if (bus != nullptr && QueryControllerGroupInfo(bus, nullptr, nullptr, &items)) {
        return std::any_of(items.begin(), items.end(), [](const ImEntry &e) { return e.name == "arongstudy"; });
    }
    return ProfileHasArongStudy(fcitx_profile);
}

nlohmann::json BuildStatusJson(const Options &opts, sd_bus *bus, const nlohmann::json *signal_payload,
                               std::optional<bool> *last_active_cache = nullptr) {
    const auto cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    const arong_study::Config cfg = arong_study::LoadConfig(cfg_path);
    const auto fcitx_cfg = ResolveFcitxConfigPath(opts);
    const auto fcitx_profile = ResolveFcitxProfilePath(opts);
    const std::string startup_lang = ReadStartupLanguage(fcitx_cfg);

    nlohmann::json engine_json;
    bool have_arong_dbus = false;
    if (signal_payload != nullptr && signal_payload->is_object()) {
        engine_json = *signal_payload;
        have_arong_dbus = true;
    } else if (bus != nullptr && QueryArongStudyStatus(bus, &engine_json)) {
        have_arong_dbus = true;
    }

    bool fcitx_running = have_arong_dbus;
    bool addon_installed = have_arong_dbus || AddonBinaryPresent();
    bool configured = false;
    bool active = false;
    std::string im_name;

    if (have_arong_dbus) {
        active = engine_json.value("active", false);
        im_name = engine_json.value("im", std::string{});
        configured = IsArongStudyConfigured(bus, fcitx_profile) || active;
        if (last_active_cache != nullptr) {
            *last_active_cache = active;
        }
    } else if (bus != nullptr) {
        int state = 0;
        if (QueryControllerStateAndIm(bus, &state, &im_name)) {
            fcitx_running = true;
            configured = IsArongStudyConfigured(bus, fcitx_profile);
            if (state == 0 && last_active_cache != nullptr && last_active_cache->has_value()) {
                // Prevent Wayland bar-click focus loss from flickering cn -> en -> cn.
                active = **last_active_cache;
            } else {
                active = (state == 2 && im_name == "arongstudy");
                if (last_active_cache != nullptr) {
                    *last_active_cache = active;
                }
            }
        } else {
            configured = ProfileHasArongStudy(fcitx_profile);
        }
    } else {
        configured = ProfileHasArongStudy(fcitx_profile);
    }

    const std::string output_mode =
        have_arong_dbus ? engine_json.value("output_mode", std::string(cfg.default_output_english ? "en" : "cn"))
                        : std::string(cfg.default_output_english ? "en" : "cn");
    const bool sentence_translation = have_arong_dbus
                                          ? engine_json.value("sentence_translation", cfg.sentence_translation)
                                          : cfg.sentence_translation;
    const std::string translation_state =
        have_arong_dbus ? engine_json.value("translation_state", std::string("idle")) : std::string("idle");
    const std::string prompt_preset =
        have_arong_dbus ? engine_json.value("prompt_preset", cfg.prompt_id) : cfg.prompt_id;
    const bool cet_gloss =
        have_arong_dbus ? engine_json.value("cet_gloss", cfg.sentence_vocabulary) : cfg.sentence_vocabulary;
    const std::string schema = have_arong_dbus ? engine_json.value("schema", cfg.schema) : cfg.schema;
    const std::string shuangpin_schema =
        have_arong_dbus ? engine_json.value("shuangpin_schema", cfg.shuangpin_schema) : cfg.shuangpin_schema;
    const bool fuzzy_pinyin = have_arong_dbus ? engine_json.value("fuzzy_pinyin", cfg.fuzzy_pinyin) : cfg.fuzzy_pinyin;
    const bool api_configured = have_arong_dbus
                                    ? engine_json.value("api_configured", arong_study::IsUsableApiConfig(cfg))
                                    : arong_study::IsUsableApiConfig(cfg);

    bool ready = false;
    std::string message;
    if (!addon_installed) {
        message = "fcitx5-arong-study addon is not installed";
    } else if (!fcitx_running) {
        message = "Fcitx5 is not running";
    } else if (!configured) {
        message = "Arong Study IME is not enabled in the current Fcitx5 group";
    } else {
        ready = true;
        message = "Ready";
    }

    std::string label = "--";
    if (ready) {
        if (have_arong_dbus && engine_json.contains("label") && engine_json["label"].is_string() &&
            !engine_json["label"].get<std::string>().empty()) {
            label = engine_json["label"].get<std::string>();
        } else if (!active) {
            label = "en";
        } else if (translation_state == "pending") {
            label = "译…";
        } else if (translation_state == "offline") {
            label = "离线";
        } else if (translation_state == "unconfigured") {
            label = "未配置";
        } else if (sentence_translation && output_mode == "en") {
            label = "EN译";
        } else {
            label = "cn";
        }
    }

    std::string tooltip;
    if (have_arong_dbus && engine_json.contains("tooltip") && engine_json["tooltip"].is_string()) {
        tooltip = engine_json["tooltip"].get<std::string>();
    }
    if (tooltip.empty()) {
        if (!ready) {
            tooltip = "Arong Study IME: " + message;
        } else if (!active) {
            tooltip = "Arong Study IME: English | Preset: " + prompt_preset;
        } else if (sentence_translation) {
            tooltip = std::string("Arong Study IME: ") + (output_mode == "en" ? "EN translation" : "CN output") +
                      " | Preset: " + prompt_preset + " | CET-4/6: " + (cet_gloss ? "ON" : "OFF");
        } else {
            tooltip = "Arong Study IME: Chinese | CET-4/6: " + std::string(cet_gloss ? "ON" : "OFF");
        }
    }

    nlohmann::json out;
    out["ready"] = ready;
    out["active"] = active;
    out["im"] = im_name;
    out["mode"] = ready ? (active ? "cn" : "en") : "unknown";
    out["output_mode"] = output_mode;
    out["sentence_translation"] = sentence_translation;
    out["translation_state"] = translation_state;
    out["prompt_preset"] = prompt_preset;
    out["cet_gloss"] = cet_gloss;
    out["schema"] = schema;
    out["shuangpin_schema"] = shuangpin_schema;
    out["fuzzy_pinyin"] = fuzzy_pinyin;
    out["api_configured"] = api_configured;
    out["startupLanguage"] = startup_lang;
    out["label"] = label;
    out["tooltip"] = tooltip;
    out["message"] = message;
    out["fcitxRunning"] = fcitx_running;
    out["addonInstalled"] = addon_installed;
    out["configured"] = configured;
    return out;
}

nlohmann::json FormatWaybarJson(const nlohmann::json &status) {
    const bool ready = status.value("ready", false);
    const bool active = status.value("active", false);
    const bool sentence = status.value("sentence_translation", false);
    const std::string output_mode = status.value("output_mode", std::string("en"));
    const std::string trans_state = status.value("translation_state", std::string("idle"));

    std::string css_class = "arong-not-ready";
    if (ready) {
        if (!active) {
            css_class = "arong-en";
        } else if (trans_state == "pending") {
            css_class = "arong-pending";
        } else if (trans_state == "offline") {
            css_class = "arong-offline";
        } else if (trans_state == "unconfigured") {
            css_class = "arong-unconfigured";
        } else if (trans_state == "failed" || trans_state == "timeout") {
            css_class = "arong-failed";
        } else if (sentence && output_mode == "en") {
            css_class = "arong-translate";
        } else {
            css_class = "arong-cn";
        }
    }

    nlohmann::json out;
    out["text"] = status.value("label", std::string("--"));
    out["tooltip"] = status.value("tooltip", std::string("Arong Study IME"));
    out["class"] = css_class;
    return out;
}

void EmitStatusLine(const nlohmann::json &status, bool waybar, std::string *last_emitted) {
    const std::string line = (waybar ? FormatWaybarJson(status) : status).dump();
    if (last_emitted != nullptr && *last_emitted == line) {
        return;
    }
    if (last_emitted != nullptr) {
        *last_emitted = line;
    }
    std::cout << line << '\n' << std::flush;
}

struct WatchContext {
    const Options *opts = nullptr;
    sd_bus *bus = nullptr;
    bool waybar = false;
    bool arong_signal_seen = false;
    bool fcitx_running = false;
    std::optional<bool> last_active;
    std::string last_emitted;
};

int OnArongStateChanged(sd_bus_message *msg, void *userdata, sd_bus_error * /*ret_error*/) {
    auto *ctx = static_cast<WatchContext *>(userdata);
    if (ctx == nullptr) {
        return 0;
    }
    const char *payload = nullptr;
    if (sd_bus_message_read(msg, "s", &payload) < 0 || payload == nullptr) {
        return 0;
    }
    auto parsed = nlohmann::json::parse(payload, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        return 0;
    }
    ctx->arong_signal_seen = true;
    ctx->fcitx_running = true;
    const nlohmann::json status = BuildStatusJson(*ctx->opts, ctx->bus, &parsed, &ctx->last_active);
    EmitStatusLine(status, ctx->waybar, &ctx->last_emitted);
    return 0;
}

int OnNameOwnerChanged(sd_bus_message *msg, void *userdata, sd_bus_error * /*ret_error*/) {
    auto *ctx = static_cast<WatchContext *>(userdata);
    if (ctx == nullptr) {
        return 0;
    }
    const char *name = nullptr;
    const char *old_owner = nullptr;
    const char *new_owner = nullptr;
    if (sd_bus_message_read(msg, "sss", &name, &old_owner, &new_owner) < 0 || name == nullptr) {
        return 0;
    }
    if (std::string_view(name) != kFcitxService) {
        return 0;
    }
    const bool has_owner = (new_owner != nullptr && new_owner[0] != '\0');
    ctx->fcitx_running = has_owner;
    if (!has_owner) {
        ctx->arong_signal_seen = false;
    }
    nlohmann::json engine_status;
    const bool got_arong = has_owner && QueryArongStudyStatus(ctx->bus, &engine_status);
    if (got_arong) {
        ctx->arong_signal_seen = true;
    }
    const nlohmann::json status =
        BuildStatusJson(*ctx->opts, ctx->bus, got_arong ? &engine_status : nullptr, &ctx->last_active);
    EmitStatusLine(status, ctx->waybar, &ctx->last_emitted);
    return 0;
}

int RunWatchCommand(const Options &opts) {
    int sig_pipe[2] = {-1, -1};
    if (::pipe(sig_pipe) != 0) {
        std::cerr << "arong-studyctl: pipe() failed: " << std::strerror(errno) << '\n';
        return 1;
    }
    FdGuard sig_read(sig_pipe[0]);
    FdGuard sig_write(sig_pipe[1]);
    ::fcntl(sig_read.fd, F_SETFL, O_NONBLOCK);
    ::fcntl(sig_write.fd, F_SETFL, O_NONBLOCK);
    ::fcntl(sig_read.fd, F_SETFD, FD_CLOEXEC);
    ::fcntl(sig_write.fd, F_SETFD, FD_CLOEXEC);

    g_stop_requested = 0;
    g_signal_pipe_write_fd = sig_write.fd;

    struct sigaction sa {};
    sa.sa_handler = HandleStopSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    ::sigaction(SIGINT, &sa, nullptr);
    ::sigaction(SIGTERM, &sa, nullptr);
    std::signal(SIGPIPE, SIG_IGN);

    auto clear_signal_fd = [&] { g_signal_pipe_write_fd = -1; };

    BusPtr bus = OpenUserBus();
    WatchContext ctx;
    ctx.opts = &opts;
    ctx.bus = bus.get();
    ctx.waybar = opts.waybar;

    if (!bus) {
        const nlohmann::json offline = BuildStatusJson(opts, nullptr, nullptr, &ctx.last_active);
        EmitStatusLine(offline, opts.waybar, &ctx.last_emitted);
        while (!g_stop_requested) {
            pollfd pfd{};
            pfd.fd = sig_read.fd;
            pfd.events = POLLIN;
            const int pr = ::poll(&pfd, 1, -1);
            if (pr < 0 && errno != EINTR) {
                break;
            }
        }
        clear_signal_fd();
        return 0;
    }

    sd_bus_slot *raw_state_slot = nullptr;
    sd_bus_match_signal(bus.get(), &raw_state_slot, kFcitxService, kArongPath, kArongIface, "StateChanged",
                        OnArongStateChanged, &ctx);
    SlotPtr state_slot(raw_state_slot);

    sd_bus_slot *raw_owner_slot = nullptr;
    sd_bus_match_signal(bus.get(), &raw_owner_slot, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                        "org.freedesktop.DBus", "NameOwnerChanged", OnNameOwnerChanged, &ctx);
    SlotPtr owner_slot(raw_owner_slot);

    nlohmann::json initial_engine;
    const bool got_arong = QueryArongStudyStatus(bus.get(), &initial_engine);
    ctx.arong_signal_seen = got_arong;
    const nlohmann::json initial_status =
        BuildStatusJson(opts, bus.get(), got_arong ? &initial_engine : nullptr, &ctx.last_active);
    ctx.fcitx_running = initial_status.value("fcitxRunning", false);
    EmitStatusLine(initial_status, opts.waybar, &ctx.last_emitted);

    while (!g_stop_requested) {
        for (;;) {
            const int r = sd_bus_process(bus.get(), nullptr);
            if (r < 0) {
                clear_signal_fd();
                return 0;
            }
            if (r == 0) {
                break;
            }
        }
        if (g_stop_requested) {
            break;
        }

        const int bus_fd = sd_bus_get_fd(bus.get());
        const int bus_events = sd_bus_get_events(bus.get());
        if (bus_fd < 0 || bus_events < 0) {
            break;
        }

        int timeout_ms = -1;
        uint64_t bus_timeout_us = std::numeric_limits<uint64_t>::max();
        if (sd_bus_get_timeout(bus.get(), &bus_timeout_us) >= 0 &&
            bus_timeout_us != std::numeric_limits<uint64_t>::max()) {
            struct timespec ts {};
            if (::clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
                const uint64_t now_us =
                    static_cast<uint64_t>(ts.tv_sec) * 1000000ULL + static_cast<uint64_t>(ts.tv_nsec) / 1000ULL;
                const uint64_t delta_ms =
                    (bus_timeout_us > now_us) ? ((bus_timeout_us - now_us + 999ULL) / 1000ULL) : 0ULL;
                timeout_ms = static_cast<int>(
                    std::min<uint64_t>(delta_ms, static_cast<uint64_t>(std::numeric_limits<int>::max())));
            }
        }

        // Only use a gentle fallback refresh while Fcitx5 is running without ArongStudy1 loaded yet.
        // Once ArongStudy1 is registered (the default with OnDemand=False), timeout_ms remains -1 (0% CPU).
        if (ctx.fcitx_running && !ctx.arong_signal_seen) {
            if (timeout_ms < 0 || timeout_ms > 2000) {
                timeout_ms = 2000;
            }
        }

        std::array<pollfd, 2> pfds{};
        pfds[0].fd = bus_fd;
        pfds[0].events = static_cast<short>(bus_events);
        pfds[1].fd = sig_read.fd;
        pfds[1].events = POLLIN;

        const int pr = ::poll(pfds.data(), pfds.size(), timeout_ms);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (pr == 0 && ctx.fcitx_running && !ctx.arong_signal_seen) {
            nlohmann::json probe_engine;
            const bool found = QueryArongStudyStatus(bus.get(), &probe_engine);
            if (found) {
                ctx.arong_signal_seen = true;
            }
            const nlohmann::json next =
                BuildStatusJson(opts, bus.get(), found ? &probe_engine : nullptr, &ctx.last_active);
            ctx.fcitx_running = next.value("fcitxRunning", false);
            EmitStatusLine(next, opts.waybar, &ctx.last_emitted);
        }
    }

    clear_signal_fd();
    return 0;
}

std::string MakeTimestampId() {
    const std::time_t now = std::time(nullptr);
    std::tm tm_val{};
    ::localtime_r(&now, &tm_val);
    std::ostringstream ss;
    ss << std::put_time(&tm_val, "%Y%m%d-%H%M%S");
    return ss.str();
}

bool CreateFcitxBackup(const std::filesystem::path &fcitx_dir, const std::filesystem::path &state_dir,
                       std::filesystem::path *backup_dir_out, std::string *error_out = nullptr) {
    const auto cfg_src = fcitx_dir / "config";
    const auto prof_src = fcitx_dir / "profile";
    std::error_code ec;
    const bool has_cfg = std::filesystem::is_regular_file(cfg_src, ec);
    const bool has_prof = std::filesystem::is_regular_file(prof_src, ec);

    const std::filesystem::path backups_root = state_dir / "backups";
    std::filesystem::create_directories(backups_root, ec);
    if (ec) {
        if (error_out != nullptr) {
            *error_out = "Failed to create backup directory: " + ec.message();
        }
        return false;
    }

    const std::string base_ts = MakeTimestampId();
    std::filesystem::path target_dir = backups_root / base_ts;
    for (int suffix = 1; std::filesystem::exists(target_dir, ec) && suffix < 1000; ++suffix) {
        std::ostringstream ss;
        ss << base_ts << '-' << std::setw(2) << std::setfill('0') << suffix;
        target_dir = backups_root / ss.str();
    }
    std::filesystem::create_directories(target_dir, ec);
    if (ec) {
        if (error_out != nullptr) {
            *error_out = "Failed to create timestamped backup dir: " + ec.message();
        }
        return false;
    }

    const nlohmann::json manifest = {
        {"config", has_cfg},
        {"profile", has_prof},
    };
    if ((has_cfg && !CopyFileAtomic(cfg_src, target_dir / "config", error_out)) ||
        (has_prof && !CopyFileAtomic(prof_src, target_dir / "profile", error_out)) ||
        !WriteFileAtomic(target_dir / "manifest.json", manifest.dump() + "\n", S_IRUSR | S_IWUSR, error_out)) {
        std::filesystem::remove_all(target_dir, ec);
        return false;
    }
    if (backup_dir_out != nullptr) {
        *backup_dir_out = target_dir;
    }
    return true;
}

bool InstallPackagedPlugin(const std::filesystem::path &source, const std::filesystem::path &target,
                           std::string *error) {
    constexpr auto marker = ".arong-study-package";
    const auto is_arong_plugin = [](const std::filesystem::path &dir) {
        std::string manifest;
        if (!ReadFileToString(dir / "manifest.json", &manifest)) {
            return false;
        }
        const auto data = nlohmann::json::parse(manifest, nullptr, false);
        return data.is_object() && data.contains("id") && data["id"] == kPluginId;
    };
    try {
        if (!is_arong_plugin(source) || std::filesystem::is_symlink(target)) {
            *error = "Invalid plugin source or destination";
            return false;
        }
        const bool existing = std::filesystem::exists(target);
        if (existing && !std::filesystem::exists(target / marker)) {
            if (!is_arong_plugin(target)) {
                *error = "The plugin directory is already in use";
                return false;
            }
            // Preserve a plugin the user installed separately, including its Git metadata.
            return true;
        }
        std::filesystem::create_directories(target.parent_path());
        std::string name = (target.parent_path() / ".arong-study.XXXXXX").string();
        if (::mkdtemp(name.data()) == nullptr) {
            *error = std::strerror(errno);
            return false;
        }
        const std::filesystem::path staging(name);
        const auto next = staging / "next";
        const auto previous = staging / "previous";
        std::error_code cleanup;
        for (const auto *path : {"manifest.json", "BarWidget.qml", "Panel.qml", "scripts/setup"}) {
            if (!CopyFileAtomic(source / path, next / path, error)) {
                std::filesystem::remove_all(staging, cleanup);
                return false;
            }
        }
        if (!WriteFileAtomic(next / marker, "Managed by arong-studyctl\n", 0600, error)) {
            std::filesystem::remove_all(staging, cleanup);
            return false;
        }
        std::error_code ec;
        if (existing) {
            std::filesystem::rename(target, previous, ec);
        }
        if (!ec) {
            std::filesystem::rename(next, target, ec);
            if (ec && existing) {
                std::filesystem::rename(previous, target, cleanup);
                if (cleanup) {
                    *error = ec.message() + "; previous plugin is available at " + previous.string();
                    return false;
                }
            }
        }
        std::filesystem::remove_all(staging, cleanup);
        if (ec) {
            *error = ec.message();
            return false;
        }
        return true;
    } catch (const std::filesystem::filesystem_error &e) {
        *error = e.what();
        return false;
    }
}

int RunEnableCommand(const Options &opts) {
    const auto fcitx_dir = ResolveFcitxDir(opts);
    const auto fcitx_profile = ResolveFcitxProfilePath(opts);
    const auto state_dir = arong_study::DefaultStateDir(opts.state_root);
    const auto arong_cfg = arong_study::DefaultConfigPath(opts.config_root);
    const auto plugin_dir = ResolvePluginDir(opts);
    const auto plugin_target = ResolveConfigRoot(opts) / "omarchy" / "plugins" / kPluginId;

    std::error_code ec;
    const bool has_omarchy = !opts.no_plugin && CommandExistsOnPath("omarchy");
    const bool has_plugin_manifest = std::filesystem::is_regular_file(plugin_dir / "manifest.json", ec);
    const auto classicui_path = fcitx_dir / "conf" / "classicui.conf";
    const ClassicUiInfo classicui = InspectClassicUiTheme(classicui_path);
    const bool has_theme_sync = CommandExistsOnPath("omarchy-theme-set-fcitx5");
    const bool has_custom_theme =
        IsCustomThirdPartyTheme(classicui.theme) || IsCustomThirdPartyTheme(classicui.dark_theme);

    if (opts.dry_run) {
        std::cout << "[dry-run] Would back up existing Fcitx5 config/profile from " << fcitx_dir << " into "
                  << (state_dir / "backups") << '\n';
        std::cout << "[dry-run] Would ensure 'arongstudy' is in the active Fcitx5 group (via D-Bus or " << fcitx_profile
                  << ")\n";
        if (!std::filesystem::exists(arong_cfg, ec)) {
            std::cout << "[dry-run] Would write default 0600 config to " << arong_cfg << '\n';
        } else {
            std::cout << "[dry-run] Would preserve existing config at " << arong_cfg << '\n';
        }
        if (has_omarchy && has_plugin_manifest) {
            std::cout << "[dry-run] Would install " << plugin_dir << " at " << plugin_target
                      << " and enable it after an Omarchy plugin rescan\n";
        } else if (!opts.no_plugin) {
            std::cout << "[dry-run] Omarchy 4 plugin install skipped (omarchy=" << (has_omarchy ? "found" : "not found")
                      << ", plugin_dir=" << plugin_dir << ")\n";
        }
        if (has_theme_sync) {
            if (has_custom_theme) {
                std::cout << "[dry-run] Would preserve custom Fcitx5 theme in " << classicui_path << '\n';
            } else {
                std::cout << "[dry-run] Would run: omarchy-theme-set-fcitx5 --activate\n";
            }
        }
        return 0;
    }

    std::string err;
    std::filesystem::path backup_dir;
    if (!CreateFcitxBackup(fcitx_dir, state_dir, &backup_dir, &err)) {
        std::cerr << "arong-studyctl: backup failed: " << err << '\n';
        return 1;
    }
    if (!backup_dir.empty()) {
        std::cout << "Backed up Fcitx5 configuration to " << backup_dir << '\n';
    }

    // Add arongstudy to active Fcitx5 group via D-Bus, falling back to fcitx5/profile if stopped.
    bool group_updated_via_dbus = false;
    BusPtr bus = OpenUserBus();
    if (bus && opts.config_root.empty()) {
        std::string group_name;
        std::string layout;
        std::vector<ImEntry> items;
        if (QueryControllerGroupInfo(bus.get(), &group_name, &layout, &items)) {
            const bool exists =
                std::any_of(items.begin(), items.end(), [](const ImEntry &e) { return e.name == "arongstudy"; });
            if (!exists) {
                items.push_back(ImEntry{"arongstudy", ""});
                if (!SetControllerGroupInfo(bus.get(), group_name, layout, items, &err)) {
                    std::cerr << "arong-studyctl: D-Bus SetInputMethodGroupInfo failed: " << err << '\n';
                    return 1;
                }
            }
            CallControllerVoid(bus.get(), "Save");
            CallControllerVoid(bus.get(), "ReloadConfig");
            group_updated_via_dbus = true;
            std::cout << "Enabled 'arongstudy' in Fcitx5 group '" << group_name << "' via D-Bus.\n";
        }
    }
    if (!group_updated_via_dbus) {
        if (!EditProfileFile(fcitx_profile, true, &err)) {
            std::cerr << "arong-studyctl: failed updating Fcitx5 profile: " << err << '\n';
            return 1;
        }
        std::cout << "Enabled 'arongstudy' in " << fcitx_profile << ".\n";
    }

    // Create default 0600 Arong Study config only if confirmed missing.
    ec.clear();
    const bool cfg_exists = std::filesystem::exists(arong_cfg, ec);
    if (ec) {
        std::cerr << "arong-studyctl: cannot inspect config path " << arong_cfg << ": " << ec.message() << '\n';
        return 1;
    }
    if (!cfg_exists) {
        arong_study::Config defaults;
        if (!arong_study::SaveConfigAtomic(arong_cfg, defaults, &err)) {
            std::cerr << "arong-studyctl: failed writing default config: " << err << '\n';
            return 1;
        }
        std::cout << "Created default config (0600) at " << arong_cfg << '\n';
    } else {
        std::cout << "Preserved existing config at " << arong_cfg << '\n';
    }

    if (bus && opts.config_root.empty()) {
        CallArongStudyVoid(bus.get(), "ReloadConfig");
    }

    if (has_theme_sync) {
        if (has_custom_theme) {
            std::cout << "Preserving custom Fcitx5 theme in " << classicui_path << ".\n";
        } else {
            int theme_rc = 0;
            if (RunProcess({"omarchy-theme-set-fcitx5", "--activate"}, false, nullptr, &theme_rc)) {
                std::cout << "Synced Omarchy theme to Fcitx5 classicui.\n";
            } else {
                std::cerr << "Warning: omarchy-theme-set-fcitx5 --activate failed (exit " << theme_rc << ").\n";
            }
        }
    }

    if (!opts.no_plugin) {
        if (has_omarchy && has_plugin_manifest) {
            int exit_code = 0;
            if (!InstallPackagedPlugin(plugin_dir, plugin_target, &err)) {
                std::cerr << "Input method enabled; plugin installation failed: " << err << '\n';
                return 2;
            }
            if (RunProcess({"omarchy-shell", "shell", "rescanPlugins"}, false, nullptr, &exit_code) &&
                RunProcess({"omarchy", "plugin", "enable", kPluginId}, false, nullptr, &exit_code)) {
                std::cout << "Registered and enabled Omarchy 4 bar plugin (" << kPluginId << ").\n";
            } else {
                std::cerr << "Input method enabled and plugin files installed; shell activation failed (" << exit_code
                          << "). Retry arong-studyctl --enable from Omarchy.\n";
                return 2;
            }
        } else {
            std::cout << "\nOmarchy 3 / Waybar users can add this zero-polling custom module:\n"
                      << "  \"custom/arong-study-ime\": {\n"
                      << "    \"exec\": \"arong-studyctl watch --waybar\",\n"
                      << "    \"return-type\": \"json\",\n"
                      << "    \"on-click\": \"arong-studyctl --toggle\",\n"
                      << "    \"on-click-right\": \"arong-studyctl --toggle-output\"\n"
                      << "  }\n";
        }
    }

    return 0;
}

int RunDisableCommand(const Options &opts) {
    const auto fcitx_profile = ResolveFcitxProfilePath(opts);
    const bool has_omarchy = !opts.no_plugin && CommandExistsOnPath("omarchy");

    if (opts.dry_run) {
        if (has_omarchy) {
            std::cout << "[dry-run] Would run: omarchy plugin disable " << kPluginId << '\n';
        }
        std::cout << "[dry-run] Would remove 'arongstudy' from active Fcitx5 group (preserving backups & config)\n";
        return 0;
    }

    if (has_omarchy) {
        int exit_code = 0;
        const std::vector<std::string> cmd = {"omarchy", "plugin", "disable", kPluginId};
        if (RunProcess(cmd, false, nullptr, &exit_code)) {
            std::cout << "Disabled Omarchy plugin " << kPluginId << ".\n";
        }
    }

    bool updated_via_dbus = false;
    std::string err;
    BusPtr bus = OpenUserBus();
    if (bus && opts.config_root.empty()) {
        std::string group_name;
        std::string layout;
        std::vector<ImEntry> items;
        if (QueryControllerGroupInfo(bus.get(), &group_name, &layout, &items)) {
            const std::size_t before = items.size();
            items.erase(
                std::remove_if(items.begin(), items.end(), [](const ImEntry &e) { return e.name == "arongstudy"; }),
                items.end());
            if (items.size() != before) {
                if (!SetControllerGroupInfo(bus.get(), group_name, layout, items, &err)) {
                    std::cerr << "arong-studyctl: failed removing arongstudy via D-Bus: " << err << '\n';
                    return 1;
                }
                CallControllerVoid(bus.get(), "Save");
                CallControllerVoid(bus.get(), "ReloadConfig");
            }
            updated_via_dbus = true;
            std::cout << "Removed 'arongstudy' from Fcitx5 group '" << group_name << "'.\n";
        }
    }

    if (!updated_via_dbus) {
        if (!EditProfileFile(fcitx_profile, false, &err)) {
            std::cerr << "arong-studyctl: failed updating Fcitx5 profile: " << err << '\n';
            return 1;
        }
        std::cout << "Removed 'arongstudy' from " << fcitx_profile << ".\n";
    }

    std::cout << "User config and backups were preserved.\n";
    return 0;
}

int RunRollbackCommand(const Options &opts) {
    const auto fcitx_dir = ResolveFcitxDir(opts);
    const auto backups_root = arong_study::DefaultStateDir(opts.state_root) / "backups";

    std::error_code ec;
    if (!std::filesystem::is_directory(backups_root, ec)) {
        std::cerr << "arong-studyctl: no backup directory found at " << backups_root << '\n';
        return 1;
    }

    std::vector<std::filesystem::path> candidates;
    for (const auto &entry : std::filesystem::directory_iterator(backups_root, ec)) {
        if (!entry.is_directory(ec)) {
            continue;
        }
        const auto &dir = entry.path();
        if (std::filesystem::is_regular_file(dir / "manifest.json", ec) ||
            std::filesystem::is_regular_file(dir / "config", ec) ||
            std::filesystem::is_regular_file(dir / "profile", ec)) {
            candidates.push_back(dir);
        }
    }
    if (candidates.empty()) {
        std::cerr << "arong-studyctl: no restorable backups found in " << backups_root << '\n';
        return 1;
    }
    std::sort(candidates.begin(), candidates.end());
    const std::filesystem::path latest = candidates.back();

    if (opts.dry_run) {
        std::cout << "[dry-run] Would restore Fcitx5 files from " << latest << " into " << fcitx_dir << '\n';
        return 0;
    }

    bool has_manifest = false;
    bool manifest_has_cfg = false;
    bool manifest_has_prof = false;
    if (std::filesystem::is_regular_file(latest / "manifest.json", ec)) {
        std::string manifest_raw;
        if (ReadFileToString(latest / "manifest.json", &manifest_raw)) {
            const auto parsed = nlohmann::json::parse(manifest_raw, nullptr, false);
            if (!parsed.is_discarded() && parsed.is_object()) {
                has_manifest = true;
                manifest_has_cfg = parsed.value("config", false);
                manifest_has_prof = parsed.value("profile", false);
            }
        }
    }

    std::string err;
    const bool restore_cfg = has_manifest ? manifest_has_cfg : std::filesystem::is_regular_file(latest / "config", ec);
    const bool restore_prof =
        has_manifest ? manifest_has_prof : std::filesystem::is_regular_file(latest / "profile", ec);

    if (restore_cfg) {
        if (!CopyFileAtomic(latest / "config", fcitx_dir / "config", &err)) {
            std::cerr << "arong-studyctl: failed restoring config: " << err << '\n';
            return 1;
        }
    } else if (has_manifest) {
        std::filesystem::remove(fcitx_dir / "config", ec);
        if (ec) {
            std::cerr << "arong-studyctl: failed removing newly created config: " << ec.message() << '\n';
            return 1;
        }
    }

    if (restore_prof) {
        if (!CopyFileAtomic(latest / "profile", fcitx_dir / "profile", &err)) {
            std::cerr << "arong-studyctl: failed restoring profile: " << err << '\n';
            return 1;
        }
    } else if (has_manifest) {
        std::filesystem::remove(fcitx_dir / "profile", ec);
        if (ec) {
            std::cerr << "arong-studyctl: failed removing newly created profile: " << ec.message() << '\n';
            return 1;
        }
    }

    BusPtr bus = OpenUserBus();
    if (bus && opts.config_root.empty()) {
        CallControllerVoid(bus.get(), "ReloadConfig");
    }

    std::cout << "Restored Fcitx5 configuration from " << latest << '\n';
    return 0;
}

int RunToggleCommand(const Options &opts) {
    BusPtr bus = OpenUserBus();
    if (!bus) {
        std::cerr << "arong-studyctl: D-Bus user session is unavailable.\n";
        return 1;
    }
    if (CallArongStudyVoid(bus.get(), "ToggleInput")) {
        return 0;
    }
    int state = 0;
    std::string im;
    if (!QueryControllerStateAndIm(bus.get(), &state, &im)) {
        std::cerr << "arong-studyctl: Fcitx5 is not running.\n";
        return 1;
    }
    std::string err;
    if (state == 2 && im == "arongstudy") {
        if (!CallControllerVoid(bus.get(), "Deactivate", &err)) {
            std::cerr << "arong-studyctl: Deactivate failed: " << err << '\n';
            return 1;
        }
    } else {
        if (!CallControllerString(bus.get(), "SetCurrentIM", "arongstudy", &err) ||
            !CallControllerVoid(bus.get(), "Activate", &err)) {
            std::cerr << "arong-studyctl: Activate failed: " << err << '\n';
            return 1;
        }
    }
    (void)opts;
    return 0;
}

bool LoadConfigForMutation(const std::filesystem::path &path, arong_study::Config *cfg_out, std::string *error_out) {
    const auto status = arong_study::LoadConfigStrict(path, cfg_out, error_out);
    return status != arong_study::ConfigLoadStatus::Error;
}

int RunToggleOutputCommand(const Options &opts) {
    const auto cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    if (opts.dry_run) {
        std::cout << "[dry-run] Would toggle output mode (default_output_english) for " << cfg_path << '\n';
        return 0;
    }
    BusPtr bus = opts.config_root.empty() ? OpenUserBus() : nullptr;
    if (bus && CallArongStudyVoid(bus.get(), "ToggleOutputMode")) {
        return 0;
    }
    arong_study::Config cfg;
    std::string err;
    if (!LoadConfigForMutation(cfg_path, &cfg, &err)) {
        std::cerr << "arong-studyctl: refusing to overwrite unreadable config: " << err << '\n';
        return 1;
    }
    cfg.default_output_english = !cfg.default_output_english;
    if (!arong_study::SaveConfigAtomic(cfg_path, cfg, &err)) {
        std::cerr << "arong-studyctl: failed updating config: " << err << '\n';
        return 1;
    }
    if (bus) {
        CallArongStudyVoid(bus.get(), "ReloadConfig");
    }
    return 0;
}

int RunToggleSentenceCommand(const Options &opts) {
    const auto cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    if (opts.dry_run) {
        std::cout << "[dry-run] Would toggle sentence_translation for " << cfg_path << '\n';
        return 0;
    }
    BusPtr bus = opts.config_root.empty() ? OpenUserBus() : nullptr;
    if (bus && CallArongStudyVoid(bus.get(), "ToggleSentenceTranslation")) {
        return 0;
    }
    arong_study::Config cfg;
    std::string err;
    if (!LoadConfigForMutation(cfg_path, &cfg, &err)) {
        std::cerr << "arong-studyctl: refusing to overwrite unreadable config: " << err << '\n';
        return 1;
    }
    cfg.sentence_translation = !cfg.sentence_translation;
    if (!arong_study::SaveConfigAtomic(cfg_path, cfg, &err)) {
        std::cerr << "arong-studyctl: failed updating config: " << err << '\n';
        return 1;
    }
    if (bus) {
        CallArongStudyVoid(bus.get(), "ReloadConfig");
    }
    return 0;
}

int RunSetModeCommand(const Options &opts) {
    const std::string mode = ToLower(opts.arg);
    if (mode != "en" && mode != "cn") {
        std::cerr << "arong-studyctl: --set-mode expects 'en' or 'cn'.\n";
        return 2;
    }
    BusPtr bus = OpenUserBus();
    if (!bus) {
        std::cerr << "arong-studyctl: D-Bus user session is unavailable.\n";
        return 1;
    }
    std::string err;
    if (mode == "cn") {
        if (!CallControllerString(bus.get(), "SetCurrentIM", "arongstudy", &err) ||
            !CallControllerVoid(bus.get(), "Activate", &err)) {
            std::cerr << "arong-studyctl: failed activating arongstudy: " << err << '\n';
            return 1;
        }
    } else {
        if (!CallControllerVoid(bus.get(), "Deactivate", &err)) {
            std::cerr << "arong-studyctl: failed deactivating input method: " << err << '\n';
            return 1;
        }
    }
    return 0;
}

int RunSetStartupCommand(const Options &opts) {
    const std::string lang = ToLower(opts.arg);
    if (lang != "en" && lang != "cn") {
        std::cerr << "arong-studyctl: --set-startup expects 'en' or 'cn'.\n";
        return 2;
    }

    const auto fcitx_dir = ResolveFcitxDir(opts);
    const auto fcitx_cfg = ResolveFcitxConfigPath(opts);
    const auto state_dir = arong_study::DefaultStateDir(opts.state_root);

    if (opts.dry_run) {
        std::cout << "[dry-run] Would back up Fcitx5 config into " << (state_dir / "backups")
                  << " and set ActiveByDefault=" << (lang == "cn" ? "True" : "False") << " in " << fcitx_cfg << '\n';
        return 0;
    }

    std::string err;
    std::filesystem::path backup_dir;
    if (!CreateFcitxBackup(fcitx_dir, state_dir, &backup_dir, &err)) {
        std::cerr << "arong-studyctl: backup failed: " << err << '\n';
        return 1;
    }
    if (!SetIniValueAtomic(fcitx_cfg, "Behavior", "ActiveByDefault", lang == "cn" ? "True" : "False", &err)) {
        std::cerr << "arong-studyctl: failed saving ActiveByDefault: " << err << '\n';
        return 1;
    }
    BusPtr bus = OpenUserBus();
    if (bus && opts.config_root.empty()) {
        CallControllerVoid(bus.get(), "ReloadConfig");
    }
    return 0;
}

int RunSetPromptCommand(const Options &opts) {
    const std::string preset = ToLower(opts.arg);
    if (!arong_study::prompts::IsValidPromptId(preset)) {
        std::cerr << "arong-studyctl: invalid prompt preset '" << opts.arg
                  << "'. Expected daily|casual|academic|creative|custom_1|custom_2|custom_3.\n";
        return 2;
    }

    const auto cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    if (opts.dry_run) {
        std::cout << "[dry-run] Would set prompt_id=\"" << preset << "\" in " << cfg_path << '\n';
        return 0;
    }
    arong_study::Config cfg;
    std::string err;
    if (!LoadConfigForMutation(cfg_path, &cfg, &err)) {
        std::cerr << "arong-studyctl: refusing to overwrite unreadable config: " << err << '\n';
        return 1;
    }
    cfg.prompt_id = preset;
    if (!arong_study::SaveConfigAtomic(cfg_path, cfg, &err)) {
        std::cerr << "arong-studyctl: failed saving config: " << err << '\n';
        return 1;
    }

    BusPtr bus = OpenUserBus();
    if (bus && opts.config_root.empty()) {
        if (!CallArongStudyString(bus.get(), "SetPromptPreset", preset)) {
            CallArongStudyVoid(bus.get(), "ReloadConfig");
        }
    }
    return 0;
}

int RunSetCetCommand(const Options &opts) {
    const std::string val = ToLower(opts.arg);
    bool enabled = false;
    if (val == "on" || val == "true" || val == "1" || val == "yes") {
        enabled = true;
    } else if (val == "off" || val == "false" || val == "0" || val == "no") {
        enabled = false;
    } else {
        std::cerr << "arong-studyctl: --set-cet expects 'on' or 'off'.\n";
        return 2;
    }

    const auto cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    if (opts.dry_run) {
        std::cout << "[dry-run] Would set sentence_vocabulary=" << (enabled ? "true" : "false") << " in " << cfg_path
                  << '\n';
        return 0;
    }
    arong_study::Config cfg;
    std::string err;
    if (!LoadConfigForMutation(cfg_path, &cfg, &err)) {
        std::cerr << "arong-studyctl: refusing to overwrite unreadable config: " << err << '\n';
        return 1;
    }
    cfg.sentence_vocabulary = enabled;
    if (!arong_study::SaveConfigAtomic(cfg_path, cfg, &err)) {
        std::cerr << "arong-studyctl: failed saving config: " << err << '\n';
        return 1;
    }
    BusPtr bus = OpenUserBus();
    if (bus && opts.config_root.empty()) {
        CallArongStudyVoid(bus.get(), "ReloadConfig");
    }
    return 0;
}

int RunSetSchemaCommand(const Options &opts) {
    const std::string raw = ToLower(Trim(opts.arg));
    std::string schema;
    std::string sp_layout;
    if (raw == "quanpin" || raw == "shuangpin") {
        schema = raw;
    } else if (raw.rfind("shuangpin:", 0) == 0) {
        schema = "shuangpin";
        sp_layout = raw.substr(std::string_view("shuangpin:").size());
        static constexpr std::array<std::string_view, 8> kLayouts = {
            "xiaohe", "ziranma", "microsoft", "sogou", "ziguang", "zhinengabc", "guobiao", "pinyinjiajia",
        };
        if (std::find(kLayouts.begin(), kLayouts.end(), sp_layout) == kLayouts.end()) {
            std::cerr << "arong-studyctl: unsupported shuangpin layout '" << sp_layout
                      << "'. Expected xiaohe|ziranma|microsoft|sogou|ziguang|zhinengabc|guobiao|pinyinjiajia.\n";
            return 2;
        }
    } else {
        std::cerr << "arong-studyctl: --set-schema expects 'quanpin', 'shuangpin', or 'shuangpin:<layout>'.\n";
        return 2;
    }

    const auto cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    if (opts.dry_run) {
        std::cout << "[dry-run] Would set schema=\"" << schema << "\"";
        if (!sp_layout.empty()) {
            std::cout << ", shuangpin_schema=\"" << sp_layout << "\"";
        }
        std::cout << " in " << cfg_path << '\n';
        return 0;
    }

    arong_study::Config cfg;
    std::string err;
    if (!LoadConfigForMutation(cfg_path, &cfg, &err)) {
        std::cerr << "arong-studyctl: refusing to overwrite unreadable config: " << err << '\n';
        return 1;
    }
    cfg.schema = schema;
    if (!sp_layout.empty()) {
        cfg.shuangpin_schema = sp_layout;
    }
    if (!arong_study::SaveConfigAtomic(cfg_path, cfg, &err)) {
        std::cerr << "arong-studyctl: failed saving config: " << err << '\n';
        return 1;
    }
    BusPtr bus = opts.config_root.empty() ? OpenUserBus() : nullptr;
    if (bus) {
        CallArongStudyVoid(bus.get(), "ReloadConfig");
    }
    return 0;
}

int RunSetFuzzyCommand(const Options &opts) {
    const std::string val = ToLower(Trim(opts.arg));
    bool enabled = false;
    if (val == "on" || val == "true" || val == "1" || val == "yes") {
        enabled = true;
    } else if (val == "off" || val == "false" || val == "0" || val == "no") {
        enabled = false;
    } else {
        std::cerr << "arong-studyctl: --set-fuzzy expects 'on' or 'off'.\n";
        return 2;
    }

    const auto cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    if (opts.dry_run) {
        std::cout << "[dry-run] Would set fuzzy_pinyin=" << (enabled ? "true" : "false") << " in " << cfg_path << '\n';
        return 0;
    }

    arong_study::Config cfg;
    std::string err;
    if (!LoadConfigForMutation(cfg_path, &cfg, &err)) {
        std::cerr << "arong-studyctl: refusing to overwrite unreadable config: " << err << '\n';
        return 1;
    }
    cfg.fuzzy_pinyin = enabled;
    if (!arong_study::SaveConfigAtomic(cfg_path, cfg, &err)) {
        std::cerr << "arong-studyctl: failed saving config: " << err << '\n';
        return 1;
    }
    BusPtr bus = opts.config_root.empty() ? OpenUserBus() : nullptr;
    if (bus) {
        CallArongStudyVoid(bus.get(), "ReloadConfig");
    }
    return 0;
}

int RunSyncThemeCommand(const Options &opts) {
    const bool has_sync = CommandExistsOnPath("omarchy-theme-set-fcitx5");
    if (opts.dry_run) {
        if (has_sync) {
            std::cout << "[dry-run] Would run: omarchy-theme-set-fcitx5 --activate\n";
        } else {
            std::cout << "[dry-run] omarchy-theme-set-fcitx5 not found on PATH; nothing would run.\n";
        }
        return 0;
    }
    if (!has_sync) {
        std::cerr << "arong-studyctl: omarchy-theme-set-fcitx5 is not installed on PATH.\n";
        return 1;
    }
    int exit_code = 0;
    if (!RunProcess({"omarchy-theme-set-fcitx5", "--activate"}, false, nullptr, &exit_code)) {
        std::cerr << "arong-studyctl: omarchy-theme-set-fcitx5 --activate failed (exit " << exit_code << ").\n";
        return 1;
    }
    std::cout << "Synced Omarchy theme to Fcitx5 classicui.\n";
    return 0;
}

std::string PromptLine(std::string_view label, std::string_view current) {
    std::cout << label;
    if (!current.empty()) {
        std::cout << " [" << current << "]";
    }
    std::cout << ": " << std::flush;
    std::string line;
    if (!std::getline(std::cin, line)) {
        return std::string(current);
    }
    const std::string trimmed = Trim(line);
    return trimmed.empty() ? std::string(current) : trimmed;
}

std::string PromptSecret(std::string_view label, std::string_view current) {
    std::cout << label;
    if (!current.empty()) {
        std::cout << " [configured, Enter to keep, '-' to clear]";
    } else {
        std::cout << " [optional for local/LAN/custom]";
    }
    std::cout << ": " << std::flush;

    struct termios oldt {};
    const bool is_tty = (::isatty(STDIN_FILENO) == 1);
    bool echo_disabled = false;
    if (is_tty && ::tcgetattr(STDIN_FILENO, &oldt) == 0) {
        struct termios newt = oldt;
        newt.c_lflag &= static_cast<tcflag_t>(~ECHO);
        if (::tcsetattr(STDIN_FILENO, TCSANOW, &newt) == 0) {
            echo_disabled = true;
        }
    }

    std::string line;
    const bool got = static_cast<bool>(std::getline(std::cin, line));
    if (echo_disabled) {
        ::tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
        std::cout << '\n';
    }
    if (!got) {
        return std::string(current);
    }
    const std::string trimmed = Trim(line);
    if (trimmed.empty()) {
        return std::string(current);
    }
    if (trimmed == "-") {
        return {};
    }
    return trimmed;
}

void ApplyApiOverrides(const Options &opts, arong_study::Config &cfg) {
    if (!opts.provider_override.empty()) {
        cfg.provider = ToLower(Trim(opts.provider_override));
    }
    if (!opts.endpoint_override.empty()) {
        cfg.endpoint = arong_study::openai_url::NormalizeBaseUrl(opts.endpoint_override);
        if (opts.provider_override.empty() && cfg.provider == "local" &&
            !arong_study::openai_url::IsLoopbackUrl(cfg.endpoint)) {
            cfg.provider = arong_study::openai_url::InferProviderFromBaseUrl(cfg.endpoint);
        }
    }
    if (!opts.model_override.empty()) {
        cfg.model = Trim(opts.model_override);
    }
}

std::optional<std::size_t> ParsePositiveIndex(std::string_view text, std::size_t max_value) {
    const std::string trimmed = Trim(text);
    if (trimmed.empty()) {
        return std::nullopt;
    }
    std::size_t value = 0;
    for (const unsigned char ch : trimmed) {
        if (!std::isdigit(ch)) {
            return std::nullopt;
        }
        value = value * 10 + static_cast<std::size_t>(ch - '0');
        if (value > max_value) {
            return std::nullopt;
        }
    }
    if (value == 0 || value > max_value) {
        return std::nullopt;
    }
    return value - 1;
}

int RunConfigWizardCommand(const Options &opts) {
    const auto cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    arong_study::Config cfg;
    std::string load_err;
    if (!LoadConfigForMutation(cfg_path, &cfg, &load_err)) {
        std::cerr << "arong-studyctl: refusing to overwrite unreadable config: " << load_err << '\n';
        return 1;
    }

    std::cout << "\nArong Study IME — Configuration Wizard\n";
    std::cout << "Config path: " << cfg_path << "\n\n";

    const std::string provider =
        ToLower(PromptLine("Provider (local/openai/deepseek/siliconflow/groq/custom)", cfg.provider));
    if (!provider.empty()) {
        cfg.provider = provider;
    }

    const std::string raw_endpoint = PromptLine("OpenAI-compatible Base URL", cfg.endpoint);
    const std::string norm_endpoint = arong_study::openai_url::NormalizeBaseUrl(raw_endpoint);
    if (!arong_study::openai_url::IsHttpOrHttpsUrl(norm_endpoint)) {
        std::cerr << "Error: Base URL must be a valid http:// or https:// URL without embedded credentials.\n";
        return 1;
    }
    cfg.endpoint = norm_endpoint;
    if (cfg.provider == "local" && !arong_study::openai_url::IsLoopbackUrl(cfg.endpoint)) {
        cfg.provider = arong_study::openai_url::InferProviderFromBaseUrl(cfg.endpoint);
    }

    cfg.token = PromptSecret("API Key (stored 0600; or set ARONG_API_KEY env)", cfg.token);

    const std::string fetch_ans = ToLower(PromptLine("Fetch available models from /models now? (Y/n)", "y"));
    if (fetch_ans != "n" && fetch_ans != "no" && fetch_ans != "off" && fetch_ans != "0") {
        std::cout << "Fetching models from " << arong_study::openai_url::ModelsEndpoint(cfg.endpoint) << "...\n";
        const arong_study::ModelListResult fetched = arong_study::FetchModels(cfg);
        if (fetched.ok) {
            constexpr std::size_t kMaxShown = 40;
            const std::size_t shown = std::min(fetched.models.size(), kMaxShown);
            std::cout << "Found " << fetched.models.size() << " model(s) (" << fetched.latency_ms << " ms):\n";
            for (std::size_t i = 0; i < shown; ++i) {
                std::cout << "  " << (i + 1) << ". " << fetched.models[i] << '\n';
            }
            if (fetched.models.size() > kMaxShown) {
                std::cout << "  ... (" << (fetched.models.size() - kMaxShown)
                          << " more; type exact model name or use 'arong-study-app')\n";
            }
            const std::string picked = PromptLine("Select model number or enter model name", cfg.model);
            if (const auto idx = ParsePositiveIndex(picked, fetched.models.size()); idx.has_value()) {
                cfg.model = fetched.models[*idx];
            } else {
                cfg.model = picked;
            }
        } else {
            std::cerr << "Warning: failed fetching models (" << fetched.error << "); enter model manually.\n";
            cfg.model = PromptLine("Model name (e.g. gpt-4o-mini, deepseek-chat, qwen2.5:7b)", cfg.model);
        }
    } else {
        cfg.model = PromptLine("Model name (e.g. gpt-4o-mini, deepseek-chat, qwen2.5:7b)", cfg.model);
    }

    const std::string prompt_id =
        ToLower(PromptLine("Scene prompt preset (daily/casual/academic/creative)", cfg.prompt_id));
    if (arong_study::prompts::IsValidPromptId(prompt_id)) {
        cfg.prompt_id = prompt_id;
    }

    const std::string schema = ToLower(PromptLine("Input scheme (quanpin/shuangpin)", cfg.schema));
    if (schema == "quanpin" || schema == "shuangpin") {
        cfg.schema = schema;
    }
    if (cfg.schema == "shuangpin") {
        const std::string sp = ToLower(
            PromptLine("Shuangpin layout (xiaohe/ziranma/microsoft/sogou/ziguang/zhinengabc/guobiao/pinyinjiajia)",
                       cfg.shuangpin_schema));
        if (!sp.empty()) {
            cfg.shuangpin_schema = sp;
        }
    }

    const std::string trans_ans = ToLower(
        PromptLine("Enable sentence translation by default? (on/off)", cfg.sentence_translation ? "on" : "off"));
    cfg.sentence_translation = (trans_ans == "on" || trans_ans == "true" || trans_ans == "yes" || trans_ans == "1");

    const std::string cet_ans =
        ToLower(PromptLine("Enable CET-4/6 vocabulary glosses? (on/off)", cfg.sentence_vocabulary ? "on" : "off"));
    cfg.sentence_vocabulary = (cet_ans == "on" || cet_ans == "true" || cet_ans == "yes" || cet_ans == "1");

    std::string err;
    if (!arong_study::SaveConfigAtomic(cfg_path, cfg, &err)) {
        std::cerr << "Error: failed saving config: " << err << '\n';
        return 1;
    }
    std::cout << "\nSaved configuration atomically (0600) to " << cfg_path << '\n';

    BusPtr bus = OpenUserBus();
    if (bus && opts.config_root.empty()) {
        if (CallArongStudyVoid(bus.get(), "ReloadConfig")) {
            std::cout << "Reloaded live Arong Study IME addon configuration.\n";
        }
        CallControllerVoid(bus.get(), "ReloadConfig");
    }

    std::cout << "Tip: run 'arong-studyctl --test-api' to verify your translation endpoint.\n";
    return 0;
}

int RunListModelsCommand(const Options &opts) {
    const auto cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    arong_study::Config cfg = arong_study::LoadConfig(cfg_path);
    ApplyApiOverrides(opts, cfg);

    const arong_study::ModelListResult res = arong_study::FetchModels(cfg);
    if (opts.json_output) {
        nlohmann::json out = {
            {"ok", res.ok},
            {"http_code", res.http_code},
            {"latency_ms", res.latency_ms},
            {"endpoint", res.endpoint},
            {"models", res.models},
        };
        if (!res.ok) {
            out["error"] = res.error;
        }
        std::cout << out.dump() << '\n';
        return res.ok ? 0 : 1;
    }

    if (!res.ok) {
        std::cerr << "FAIL";
        if (res.http_code > 0 || res.latency_ms > 0) {
            std::cerr << " (";
            if (res.http_code > 0) {
                std::cerr << "HTTP " << res.http_code << ", ";
            }
            std::cerr << res.latency_ms << " ms)";
        }
        std::cerr << ": " << res.error << '\n';
        return 1;
    }

    std::cout << "Found " << res.models.size() << " model(s) from " << res.endpoint << " (" << res.latency_ms
              << " ms):\n";
    for (const std::string &model : res.models) {
        std::cout << "  " << model << '\n';
    }
    return 0;
}

int RunTestApiCommand(const Options &opts) {
    const auto cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    arong_study::Config cfg = arong_study::LoadConfig(cfg_path);
    ApplyApiOverrides(opts, cfg);

    if (!opts.json_output && !cfg.endpoint.empty() && !Trim(cfg.model).empty()) {
        std::cout << "Testing "
                  << arong_study::openai_url::StripQueryForDisplay(
                         arong_study::openai_url::ChatCompletionsEndpoint(cfg.endpoint))
                  << " (model=" << Trim(cfg.model) << ")...\n";
    }

    const arong_study::ApiConnectionResult res = arong_study::TestChatConnection(cfg);
    if (opts.json_output) {
        nlohmann::json out = {
            {"ok", res.ok},       {"http_code", res.http_code}, {"latency_ms", res.latency_ms},
            {"model", res.model}, {"endpoint", res.endpoint},
        };
        if (res.ok) {
            if (!res.sample.empty()) {
                out["sample"] = res.sample;
            }
        } else {
            out["error"] = res.error;
        }
        std::cout << out.dump() << '\n';
        return res.ok ? 0 : 1;
    }

    if (!res.ok) {
        std::cerr << "FAIL";
        if (res.http_code > 0 || res.latency_ms > 0) {
            std::cerr << " (";
            if (res.http_code > 0) {
                std::cerr << "HTTP " << res.http_code << ", ";
            }
            std::cerr << res.latency_ms << " ms)";
        }
        std::cerr << ": " << res.error << '\n';
        return 1;
    }

    std::cout << "OK (HTTP " << res.http_code << ", " << res.latency_ms << " ms)\n";
    if (!res.sample.empty()) {
        std::cout << "Sample translation: " << res.sample << '\n';
    }
    return 0;
}

std::string ResolveAppExecutable() {
    if (const char *env_app = std::getenv("ARONG_STUDY_APP"); env_app != nullptr && env_app[0] != '\0') {
        if (::access(env_app, X_OK) == 0) {
            return env_app;
        }
    }
    std::error_code ec;
    const auto self_exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec && !self_exe.empty()) {
        const auto sibling = self_exe.parent_path() / "arong-study-app";
        if (::access(sibling.c_str(), X_OK) == 0) {
            return sibling.string();
        }
    }
    if (CommandExistsOnPath("arong-study-app")) {
        return "arong-study-app";
    }
    return {};
}

int RunAppCommand(const Options &opts) {
    const std::string resolved = ResolveAppExecutable();
    std::vector<std::string> argv;
    argv.push_back(resolved.empty() ? std::string("arong-study-app") : resolved);
    if (!opts.config_root.empty()) {
        argv.push_back("--config-root");
        argv.push_back(opts.config_root.string());
    }
    if (!opts.state_root.empty()) {
        argv.push_back("--state-root");
        argv.push_back(opts.state_root.string());
    }

    if (opts.dry_run) {
        std::cout << "[dry-run] Would launch:";
        for (const std::string &tok : argv) {
            std::cout << ' ' << tok;
        }
        std::cout << '\n';
        return 0;
    }

    if (resolved.empty()) {
        std::cerr << "arong-studyctl: arong-study-app executable not found (run 'arong-studyctl --config' in "
                     "terminal instead).\n";
        return 1;
    }

    std::vector<char *> c_argv;
    c_argv.reserve(argv.size() + 1);
    for (std::string &tok : argv) {
        c_argv.push_back(tok.data());
    }
    c_argv.push_back(nullptr);

    ::execvp(c_argv[0], c_argv.data());
    std::cerr << "arong-studyctl: failed launching " << argv[0] << ": " << std::strerror(errno) << '\n';
    return 127;
}

bool FileContainsAnyFlag(const std::filesystem::path &path, const std::vector<std::string_view> &needles) {
    std::string content;
    if (!ReadFileToString(path, &content)) {
        return false;
    }
    for (const std::string_view needle : needles) {
        if (content.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

int RunDoctorCommand(const Options &opts) {
    int fails = 0;
    int warns = 0;

    auto ok = [](std::string_view name, std::string_view detail) {
        std::cout << "  [OK]   " << name << ": " << detail << '\n';
    };
    auto warn = [&](std::string_view name, std::string_view detail) {
        ++warns;
        std::cout << "  [WARN] " << name << ": " << detail << '\n';
    };
    auto fail = [&](std::string_view name, std::string_view detail) {
        ++fails;
        std::cout << "  [FAIL] " << name << ": " << detail << '\n';
    };

    const auto cfg_root = ResolveConfigRoot(opts);

    std::cout << "\nArong Study IME — System Diagnostics (v" << ARONG_STUDY_VERSION << ")\n";
    std::cout << "====================================================\n";

    // 1. systemd omarchy-fcitx5.service
    if (CommandExistsOnPath("systemctl")) {
        std::string svc_out;
        int svc_rc = 0;
        const bool active =
            RunProcess({"systemctl", "--user", "is-active", "omarchy-fcitx5.service"}, true, &svc_out, &svc_rc);
        const std::string state = Trim(svc_out);
        if (active) {
            ok("omarchy-fcitx5.service", "active");
        } else if (state == "inactive" || state == "failed") {
            warn("omarchy-fcitx5.service", "state=" + state + " (not required if fcitx5 is started directly)");
        } else {
            warn("omarchy-fcitx5.service", "unit not installed or user systemd unavailable");
        }
    } else {
        warn("systemd", "systemctl not found on PATH");
    }

    // 2. D-Bus & Fcitx5 + ArongStudy1 addon
    BusPtr bus = OpenUserBus();
    bool fcitx_running = false;
    if (!bus) {
        fail("D-Bus session", "could not connect to user session bus");
    } else {
        int state = 0;
        std::string im;
        if (QueryControllerStateAndIm(bus.get(), &state, &im)) {
            fcitx_running = true;
            ok("Fcitx5 D-Bus", "org.fcitx.Fcitx5 reachable (current IM: " + (im.empty() ? "none" : im) + ")");
        } else {
            fail("Fcitx5 D-Bus", "org.fcitx.Fcitx5 is not running");
        }

        nlohmann::json engine_status;
        if (QueryArongStudyStatus(bus.get(), &engine_status)) {
            ok("ArongStudy1 D-Bus", "registered at /org/fcitx/Fcitx5/ArongStudy");
        } else if (fcitx_running) {
            warn("ArongStudy1 D-Bus", "addon not registered on D-Bus yet (restart fcitx5 after install)");
        }
    }

    // 3. Addon shared object & group registration
    if (AddonBinaryPresent()) {
        ok("Addon binary", "libarongstudy.so found");
    } else {
        fail("Addon binary", "libarongstudy.so not found in standard Fcitx5 addon directories");
    }

    const bool in_group = IsArongStudyConfigured(bus.get(), ResolveFcitxProfilePath(opts));
    if (in_group) {
        ok("Fcitx5 group", "'arongstudy' is enabled in active input-method group");
    } else {
        fail("Fcitx5 group", "'arongstudy' not in Fcitx5 group (run 'arong-studyctl --enable')");
    }

    // 4. LibIME language model & dictionary data
    std::error_code ec;
    const bool has_sc_dict = std::filesystem::exists("/usr/share/libime/sc.dict", ec) ||
                             std::filesystem::exists("/usr/local/share/libime/sc.dict", ec);
    const bool has_lm = std::filesystem::exists("/usr/lib/libime/zh_CN.lm", ec) ||
                        std::filesystem::exists("/usr/lib64/libime/zh_CN.lm", ec) ||
                        std::filesystem::exists("/usr/lib/x86_64-linux-gnu/libime/zh_CN.lm", ec);
    if (has_sc_dict && has_lm) {
        ok("LibIME data", "sc.dict and zh_CN.lm present");
    } else if (has_sc_dict) {
        warn("LibIME data", "sc.dict found, zh_CN.lm not at default path (resolver may locate alternate path)");
    } else {
        fail("LibIME data", "libime pinyin data (/usr/share/libime/sc.dict) not found");
    }

    // 5. cet.bin integrity & supplementary dev/spoken dictionary
    const auto cet_path = arong_study::DefaultCetDictPath();
    if (std::filesystem::is_regular_file(cet_path, ec)) {
        arong_study::CetDictionary dict;
        std::string dict_err;
        if (dict.Open(cet_path, &dict_err)) {
            std::ostringstream ss;
            ss << cet_path.string() << " (" << dict.EntryCount() << " words, " << dict.FormCount()
               << " forms, CRC32 verified)";
            ok("CET-4/6 dict", ss.str());
        } else {
            fail("CET-4/6 dict", cet_path.string() + " failed integrity check: " + dict_err);
        }
    } else {
        warn("CET-4/6 dict", "not found at " + cet_path.string() + " (glosses will be skipped)");
    }

    const auto dev_spoken_path = arong_study::DefaultDevSpokenDictPath();
    if (std::filesystem::is_regular_file(dev_spoken_path, ec)) {
        std::error_code sz_ec;
        const auto dict_bytes = std::filesystem::file_size(dev_spoken_path, sz_ec);
        if (!sz_ec && dict_bytes > 0) {
            ok("Dev/spoken dict", dev_spoken_path.string() + " (" + std::to_string(dict_bytes) + " bytes)");
        } else {
            warn("Dev/spoken dict", dev_spoken_path.string() + " is empty");
        }
    } else {
        warn("Dev/spoken dict", "not found at " + dev_spoken_path.string() + " (using base sc.dict only)");
    }

    // 6. Wayland / XWayland IM environment & environment.d
    const char *wayland = std::getenv("WAYLAND_DISPLAY");
    const char *session_type = std::getenv("XDG_SESSION_TYPE");
    const char *xmodifiers = std::getenv("XMODIFIERS");
    const char *gtk_im = std::getenv("GTK_IM_MODULE");
    const char *qt_im = std::getenv("QT_IM_MODULE");
    const bool on_wayland = (wayland != nullptr && wayland[0] != '\0');
    if (on_wayland) {
        ok("Display session", std::string("Wayland (") + wayland + ")");
    } else if (session_type != nullptr && session_type[0] != '\0') {
        warn("Display session", std::string("XDG_SESSION_TYPE=") + session_type + " (WAYLAND_DISPLAY unset)");
    } else {
        warn("Display session", "WAYLAND_DISPLAY and XDG_SESSION_TYPE are unset");
    }
    if (xmodifiers != nullptr && std::string_view(xmodifiers).find("fcitx") != std::string_view::npos) {
        ok("XMODIFIERS", xmodifiers);
    } else {
        warn("XMODIFIERS", "not set to @im=fcitx (XWayland apps may not receive IME input)");
    }
    if (on_wayland) {
        if (gtk_im != nullptr && std::string_view(gtk_im) == "fcitx") {
            warn("GTK_IM_MODULE", "set to 'fcitx' on Wayland (unset is preferred for native text-input-v3)");
        } else {
            ok("GTK_IM_MODULE", gtk_im != nullptr && gtk_im[0] != '\0' ? gtk_im : "(unset — native Wayland)");
        }
    }
    if (qt_im != nullptr && qt_im[0] != '\0') {
        ok("QT_IM_MODULE", qt_im);
    } else {
        ok("QT_IM_MODULE", "(unset — native Wayland text-input-v3)");
    }

    const EnvironmentDInfo envd = InspectEnvironmentD(cfg_root, opts.config_root.empty());
    if (!envd.found) {
        warn("environment.d", "no 10-omarchy-fcitx.conf or fcitx.conf found under " +
                                  (cfg_root / "environment.d").string() +
                                  (opts.config_root.empty() ? " or /etc/environment.d" : ""));
    } else if (!envd.has_xmodifiers_fcitx) {
        warn("environment.d", envd.path.string() + " is missing XMODIFIERS=@im=fcitx");
    } else if (on_wayland && envd.has_gtk_im_fcitx) {
        warn("environment.d", envd.path.string() + " sets GTK_IM_MODULE=fcitx on Wayland (unset is preferred)");
    } else {
        ok("environment.d", envd.path.string() + " configures XMODIFIERS for fcitx5");
    }

    // 7. Chromium / Electron Wayland IME flags
    const std::array<std::filesystem::path, 3> flag_files = {
        cfg_root / "chromium-flags.conf",
        cfg_root / "electron-flags.conf",
        cfg_root / "code-flags.conf",
    };
    int flag_hits = 0;
    for (const auto &flag_file : flag_files) {
        if (FileContainsAnyFlag(flag_file, {"--enable-wayland-ime", "--wayland-text-input-version=3"})) {
            ++flag_hits;
        }
    }
    if (flag_hits > 0) {
        ok("Chromium/Electron", "Wayland IME flags detected in " + std::to_string(flag_hits) + " flag file(s)");
    } else {
        warn("Chromium/Electron",
             "add '--enable-wayland-ime' and '--wayland-text-input-version=3' to ~/.config/chromium-flags.conf "
             "if IME does not trigger in browsers/Electron apps");
    }

    // 8. Config file permissions (strict 0600) & API config usability (never leaks secrets)
    const auto arong_cfg_path = arong_study::DefaultConfigPath(opts.config_root);
    if (std::filesystem::is_regular_file(arong_cfg_path, ec)) {
        struct stat st {};
        if (::stat(arong_cfg_path.c_str(), &st) == 0) {
            const mode_t perms = static_cast<mode_t>(st.st_mode & 0777);
            if ((perms & 0077) == 0) {
                ok("Config perms", arong_cfg_path.string() + " is owner-only (0600)");
            } else {
                fail("Config perms", arong_cfg_path.string() + " is accessible by group/others; run 'chmod 600 " +
                                         arong_cfg_path.string() + "'");
            }
        }
        const arong_study::Config cfg = arong_study::LoadConfig(arong_cfg_path);
        const std::string endpoint = arong_study::openai_url::ChatCompletionsEndpoint(cfg.endpoint);
        if (arong_study::IsUsableApiConfig(cfg)) {
            ok("Translation API",
               "configured (" + arong_study::openai_url::StripQueryForDisplay(endpoint) + ", model=" + cfg.model + ")");
        } else {
            warn("Translation API",
                 "endpoint/model/key incomplete for sentence translation (run 'arong-studyctl --config')");
        }
    } else {
        warn("Config file", arong_cfg_path.string() + " not found (run 'arong-studyctl --enable')");
    }

    // 8b. Fcitx5 ClassicUI theme & HiDPI scaling
    const auto classicui_path = ResolveFcitxDir(opts) / "conf" / "classicui.conf";
    const ClassicUiInfo classicui = InspectClassicUiTheme(classicui_path);
    const bool has_theme_sync = CommandExistsOnPath("omarchy-theme-set-fcitx5");
    if (!classicui.present) {
        if (has_theme_sync) {
            warn("ClassicUI theme", classicui_path.string() + " not found (run 'arong-studyctl --sync-theme')");
        } else {
            ok("ClassicUI theme", "using Fcitx5 default (classicui.conf absent)");
        }
    } else {
        const std::string lower_dpi = ToLower(classicui.scale_with_dpi);
        const std::string theme_summary =
            "Theme=" + (classicui.theme.empty() ? "(unset)" : classicui.theme) +
            ", DarkTheme=" + (classicui.dark_theme.empty() ? "(unset)" : classicui.dark_theme);
        if (lower_dpi == "false" || lower_dpi == "0" || lower_dpi == "no") {
            warn("ClassicUI theme", theme_summary + "; ScaleWithDPI=False (enable ScaleWithDPI for crisp HiDPI)");
        } else if (has_theme_sync && (classicui.theme.empty() || ToLower(classicui.theme) == "default")) {
            warn("ClassicUI theme", theme_summary + " (run 'arong-studyctl --sync-theme' to match Omarchy palette)");
        } else {
            ok("ClassicUI theme", theme_summary);
        }
    }

    // 9. Omarchy 4 plugin installation & manifest/symlink validation
    const auto omarchy_plugin_dir = cfg_root / "omarchy" / "plugins" / kPluginId;
    const auto omarchy_plugin_manifest = omarchy_plugin_dir / "manifest.json";
    if (std::filesystem::is_regular_file(omarchy_plugin_manifest, ec)) {
        std::string found_symlink;
        std::error_code walk_ec;
        for (std::filesystem::recursive_directory_iterator it(omarchy_plugin_dir, walk_ec), end; it != end && !walk_ec;
             it.increment(walk_ec)) {
            if (it->path().filename() == ".git") {
                it.disable_recursion_pending();
                continue;
            }
            if (it->is_symlink(walk_ec)) {
                found_symlink = it->path().string();
                break;
            }
        }
        if (!found_symlink.empty()) {
            fail("Omarchy plugin", "symlink not allowed inside plugin directory: " + found_symlink);
        } else if (CommandExistsOnPath("omarchy")) {
            std::string val_out;
            int val_rc = 0;
            if (RunProcess({"omarchy", "plugin", "validate", omarchy_plugin_dir.string()}, true, &val_out, &val_rc)) {
                ok("Omarchy plugin", "validated at " + omarchy_plugin_dir.string());
            } else {
                const std::string detail = Trim(val_out);
                fail("Omarchy plugin", "omarchy plugin validate failed (exit " + std::to_string(val_rc) + ")" +
                                           (detail.empty() ? std::string{} : (": " + detail)));
            }
        } else {
            std::string manifest_raw;
            if (!ReadFileToString(omarchy_plugin_manifest, &manifest_raw)) {
                fail("Omarchy plugin", "could not read " + omarchy_plugin_manifest.string());
            } else {
                const auto parsed = nlohmann::json::parse(manifest_raw, nullptr, false);
                const bool valid_manifest =
                    !parsed.is_discarded() && parsed.is_object() && parsed.contains("schemaVersion") &&
                    parsed["schemaVersion"].is_number_integer() && parsed["schemaVersion"].get<int>() == 1 &&
                    parsed.value("id", std::string{}) == kPluginId;
                if (valid_manifest) {
                    ok("Omarchy plugin", "installed at " + omarchy_plugin_dir.string());
                } else {
                    fail("Omarchy plugin", "invalid manifest.json at " + omarchy_plugin_manifest.string());
                }
            }
        }
    } else if (CommandExistsOnPath("omarchy")) {
        warn("Omarchy plugin", "not installed yet (run 'arong-studyctl --enable')");
    } else {
        ok("Omarchy plugin", "Omarchy 4 not detected (use 'arong-studyctl watch --waybar' for Waybar)");
    }

    std::cout << "\nSummary: " << fails << " failure(s), " << warns << " warning(s).\n";
    return fails == 0 ? 0 : 1;
}

void PrintUsage() {
    std::cout << "Usage: arong-studyctl [OPTIONS] COMMAND [ARG]\n\n"
              << "Native Fcitx5 + Omarchy CLI controller for Arong Study IME.\n\n"
              << "Commands:\n"
              << "  watch, --watch               Zero-polling event-driven NDJSON state stream\n"
              << "  --waybar                     Event-driven Waybar JSON stream (return-type: json)\n"
              << "  --enable, enable             Back up Fcitx5 config, enable arongstudy & Omarchy plugin\n"
              << "  --disable, disable           Disable Omarchy plugin & remove arongstudy from group\n"
              << "  --rollback, rollback         Atomically restore latest Fcitx5 backup\n"
              << "  --status, status             Print current status as JSON\n"
              << "  --toggle, toggle             Toggle Arong Study IME active/inactive\n"
              << "  --toggle-output              Toggle EN translation / CN output language\n"
              << "  --toggle-sentence            Toggle sentence translation mode\n"
              << "  --set-mode <en|cn>           Explicitly set English or Chinese input mode\n"
              << "  --set-startup <en|cn>        Set Fcitx5 ActiveByDefault startup language\n"
              << "  --set-prompt <preset>        Set scene prompt (daily|casual|academic|creative|custom_1..3)\n"
              << "  --set-cet <on|off>           Enable or disable CET-4/6 vocabulary glosses\n"
              << "  --set-schema <scheme>        Set input scheme (quanpin | shuangpin | shuangpin:<layout>)\n"
              << "  --set-fuzzy <on|off>         Enable or disable fuzzy pinyin\n"
              << "  --sync-theme                 Sync Omarchy color theme into Fcitx5 classicui\n"
              << "  --app, app                   Launch the native Qt6 desktop settings application\n"
              << "  --config, config             Interactive terminal setup wizard (0600 atomic save)\n"
              << "  --list-models, list-models   Fetch available models from /models endpoint\n"
              << "  --test-api, test-api         Test configured OpenAI-compatible translation endpoint\n"
              << "  --doctor, doctor             Run Fcitx5, LibIME, CET, Wayland & API diagnostics\n"
              << "  --version, -V                Print version\n"
              << "  --help, -h                   Show this help message\n\n"
              << "Options:\n"
              << "  --config-root <dir>          Override XDG config root (for hermetic testing)\n"
              << "  --state-root <dir>           Override XDG state root (backups directory)\n"
              << "  --plugin-dir <dir>           Override Omarchy plugin source directory\n"
              << "  --endpoint <url>             Override Base URL for --list-models / --test-api\n"
              << "  --model <name>               Override model name for --test-api\n"
              << "  --provider <name>            Override provider preset for --list-models / --test-api\n"
              << "  --dry-run                    Print planned changes without modifying files or D-Bus\n"
              << "  --no-plugin                  Skip Omarchy plugin add/disable during enable/disable\n"
              << "  --json                       Emit machine-readable JSON output (--test-api / --list-models)\n"
              << "  --pause                      Wait for Enter on TTY before exiting\n";
}

bool CommandTakesValue(std::string_view cmd) {
    return cmd == "set-mode" || cmd == "set-startup" || cmd == "set-prompt" || cmd == "set-cet" ||
           cmd == "set-schema" || cmd == "set-fuzzy";
}

std::string NormalizeCommand(std::string_view raw) {
    std::string normalized;
    if (raw.size() > 2 && raw[0] == '-' && raw[1] == '-') {
        normalized = std::string(raw.substr(2));
    } else if (raw == "-h") {
        normalized = "help";
    } else if (raw == "-V") {
        normalized = "version";
    } else {
        normalized = std::string(raw);
    }
    if (normalized == "gui" || normalized == "settings") {
        return "app";
    }
    return normalized;
}

bool ParseArgs(int argc, char **argv, Options *opts, std::string *error_out) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view tok(argv[i]);
        if (tok == "--config-root") {
            if (i + 1 >= argc) {
                *error_out = "--config-root requires a directory argument";
                return false;
            }
            opts->config_root = argv[++i];
        } else if (tok == "--state-root") {
            if (i + 1 >= argc) {
                *error_out = "--state-root requires a directory argument";
                return false;
            }
            opts->state_root = argv[++i];
        } else if (tok == "--plugin-dir") {
            if (i + 1 >= argc) {
                *error_out = "--plugin-dir requires a directory argument";
                return false;
            }
            opts->plugin_dir = argv[++i];
        } else if (tok == "--endpoint") {
            if (i + 1 >= argc) {
                *error_out = "--endpoint requires a URL argument";
                return false;
            }
            opts->endpoint_override = argv[++i];
        } else if (tok == "--model") {
            if (i + 1 >= argc) {
                *error_out = "--model requires a model name argument";
                return false;
            }
            opts->model_override = argv[++i];
        } else if (tok == "--provider") {
            if (i + 1 >= argc) {
                *error_out = "--provider requires a provider name argument";
                return false;
            }
            opts->provider_override = argv[++i];
        } else if (tok == "--dry-run") {
            opts->dry_run = true;
        } else if (tok == "--no-plugin") {
            opts->no_plugin = true;
        } else if (tok == "--waybar") {
            opts->waybar = true;
        } else if (tok == "--pause") {
            opts->pause_on_exit = true;
        } else if (tok == "--json") {
            opts->json_output = true;
        } else if (opts->command.empty()) {
            const std::string cmd = NormalizeCommand(tok);
            static constexpr std::array<std::string_view, 22> kValid = {
                "watch",         "enable",          "disable",    "rollback",    "status",     "toggle",
                "toggle-output", "toggle-sentence", "set-mode",   "set-startup", "set-prompt", "set-cet",
                "set-schema",    "set-fuzzy",       "sync-theme", "app",         "config",     "list-models",
                "test-api",      "doctor",          "help",       "version",
            };
            const bool valid = std::any_of(kValid.begin(), kValid.end(), [&](std::string_view v) { return v == cmd; });
            if (!valid) {
                *error_out = "Unknown command or option: " + std::string(tok);
                return false;
            }
            opts->command = cmd;
            if (CommandTakesValue(cmd)) {
                if (i + 1 >= argc) {
                    *error_out = std::string(tok) + " requires an argument";
                    return false;
                }
                opts->arg = argv[++i];
            }
        } else if (opts->arg.empty() && CommandTakesValue(opts->command)) {
            opts->arg = std::string(tok);
        } else {
            *error_out = "Unexpected argument: " + std::string(tok);
            return false;
        }
    }

    if (opts->command.empty()) {
        if (opts->waybar) {
            opts->command = "watch";
        } else {
            *error_out = "No command specified (use --help for usage)";
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    Options opts;
    std::string parse_err;
    if (!ParseArgs(argc, argv, &opts, &parse_err)) {
        std::cerr << "arong-studyctl: " << parse_err << '\n';
        return 2;
    }

    int rc = 0;
    if (opts.command == "help") {
        PrintUsage();
        rc = 0;
    } else if (opts.command == "version") {
        std::cout << "arong-studyctl " << ARONG_STUDY_VERSION << '\n';
        rc = 0;
    } else if (opts.command == "watch") {
        rc = RunWatchCommand(opts);
    } else if (opts.command == "status") {
        BusPtr bus = opts.config_root.empty() ? OpenUserBus() : nullptr;
        const nlohmann::json status = BuildStatusJson(opts, bus.get(), nullptr);
        std::cout << (opts.waybar ? FormatWaybarJson(status) : status).dump() << '\n';
        rc = 0;
    } else if (opts.command == "enable") {
        rc = RunEnableCommand(opts);
    } else if (opts.command == "disable") {
        rc = RunDisableCommand(opts);
    } else if (opts.command == "rollback") {
        rc = RunRollbackCommand(opts);
    } else if (opts.command == "toggle") {
        rc = RunToggleCommand(opts);
    } else if (opts.command == "toggle-output") {
        rc = RunToggleOutputCommand(opts);
    } else if (opts.command == "toggle-sentence") {
        rc = RunToggleSentenceCommand(opts);
    } else if (opts.command == "set-mode") {
        rc = RunSetModeCommand(opts);
    } else if (opts.command == "set-startup") {
        rc = RunSetStartupCommand(opts);
    } else if (opts.command == "set-prompt") {
        rc = RunSetPromptCommand(opts);
    } else if (opts.command == "set-cet") {
        rc = RunSetCetCommand(opts);
    } else if (opts.command == "set-schema") {
        rc = RunSetSchemaCommand(opts);
    } else if (opts.command == "set-fuzzy") {
        rc = RunSetFuzzyCommand(opts);
    } else if (opts.command == "sync-theme") {
        rc = RunSyncThemeCommand(opts);
    } else if (opts.command == "app") {
        rc = RunAppCommand(opts);
    } else if (opts.command == "config") {
        rc = RunConfigWizardCommand(opts);
    } else if (opts.command == "list-models") {
        rc = RunListModelsCommand(opts);
    } else if (opts.command == "test-api") {
        rc = RunTestApiCommand(opts);
    } else if (opts.command == "doctor") {
        rc = RunDoctorCommand(opts);
    } else {
        PrintUsage();
        rc = 2;
    }

    if (opts.pause_on_exit && ::isatty(STDIN_FILENO) == 1) {
        std::cout << "\nPress Enter to close..." << std::flush;
        std::string dummy;
        std::getline(std::cin, dummy);
    }
    return rc;
}
