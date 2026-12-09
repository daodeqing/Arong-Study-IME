#include "core/paths.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace arong_study {
namespace {

std::filesystem::path EnvPathOrSubdir(const char *xdg_var, std::string_view fallback_rel) {
    if (const char *xdg = std::getenv(xdg_var); xdg != nullptr && xdg[0] != '\0') {
        return std::filesystem::path(xdg);
    }
    if (const char *home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        return std::filesystem::path(home) / fallback_rel;
    }
    return std::filesystem::path(".") / fallback_rel;
}

std::optional<std::filesystem::path> SelfExecutableDir() {
#ifndef _WIN32
    std::error_code ec;
    const auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec && !exe.empty()) {
        return exe.parent_path();
    }
#endif
    return std::nullopt;
}

void AppendUnique(std::vector<std::filesystem::path> &list, const std::filesystem::path &path) {
    if (path.empty()) {
        return;
    }
    if (std::find(list.begin(), list.end(), path) == list.end()) {
        list.push_back(path);
    }
}

std::vector<std::filesystem::path> SplitDataDirs(const char *raw) {
    std::vector<std::filesystem::path> dirs;
    const std::string_view sv =
        (raw != nullptr && raw[0] != '\0') ? std::string_view(raw) : std::string_view("/usr/local/share:/usr/share");
    std::size_t start = 0;
    while (start <= sv.size()) {
        const std::size_t colon = sv.find(':', start);
        const std::string_view item =
            (colon == std::string_view::npos) ? sv.substr(start) : sv.substr(start, colon - start);
        if (!item.empty()) {
            AppendUnique(dirs, std::filesystem::path(item));
        }
        if (colon == std::string_view::npos) {
            break;
        }
        start = colon + 1;
    }
    AppendUnique(dirs, std::filesystem::path("/usr/local/share"));
    AppendUnique(dirs, std::filesystem::path("/usr/share"));
    return dirs;
}

} // namespace

std::filesystem::path ResolveConfigRoot(const std::filesystem::path &config_root_override) {
    if (!config_root_override.empty()) {
        return config_root_override;
    }
    return EnvPathOrSubdir("XDG_CONFIG_HOME", ".config");
}

std::filesystem::path ResolveStateRoot(const std::filesystem::path &state_root_override) {
    if (!state_root_override.empty()) {
        return state_root_override;
    }
    return EnvPathOrSubdir("XDG_STATE_HOME", ".local/state");
}

std::filesystem::path ResolveDataRoot(const std::filesystem::path &data_root_override) {
    if (!data_root_override.empty()) {
        return data_root_override;
    }
    return EnvPathOrSubdir("XDG_DATA_HOME", ".local/share");
}

std::filesystem::path ResolveFcitxConfigDir(const std::filesystem::path &config_root_override) {
    if (!config_root_override.empty()) {
        return config_root_override / "fcitx5";
    }
    if (const char *fcitx_home = std::getenv("FCITX_CONFIG_HOME"); fcitx_home != nullptr && fcitx_home[0] != '\0') {
        return std::filesystem::path(fcitx_home);
    }
    return ResolveConfigRoot() / "fcitx5";
}

std::filesystem::path UserDataDir(const std::filesystem::path &data_root_override) {
    return ResolveDataRoot(data_root_override) / "arong-study-ime";
}

std::filesystem::path ResolveDataFile(const char *env_override_name, std::string_view relative_name) {
    if (env_override_name != nullptr) {
        if (const char *override_path = std::getenv(env_override_name);
            override_path != nullptr && override_path[0] != '\0') {
            return std::filesystem::path(override_path);
        }
    }

    std::vector<std::filesystem::path> candidates;
    AppendUnique(candidates, UserDataDir() / relative_name);

    if (const auto exe_dir = SelfExecutableDir(); exe_dir.has_value()) {
        const auto prefix = exe_dir->parent_path();
        if (!prefix.empty()) {
            AppendUnique(candidates, prefix / "share" / "arong-study-ime" / relative_name);
        }
    }

#ifdef ARONG_INSTALL_DATADIR
    if (std::string_view(ARONG_INSTALL_DATADIR).size() > 0) {
        AppendUnique(candidates, std::filesystem::path(ARONG_INSTALL_DATADIR) / "arong-study-ime" / relative_name);
    }
#endif

    for (const auto &dir : SplitDataDirs(std::getenv("XDG_DATA_DIRS"))) {
        AppendUnique(candidates, dir / "arong-study-ime" / relative_name);
    }

    std::error_code ec;
    for (const auto &candidate : candidates) {
        ec.clear();
        if (std::filesystem::exists(candidate, ec) && !ec) {
            return candidate;
        }
    }
    return std::filesystem::path("/usr/share/arong-study-ime") / relative_name;
}

std::vector<std::filesystem::path> ResolveAddonLibraryPaths() {
    if (const char *env_override = std::getenv("ARONG_ADDON_SO_PATH");
        env_override != nullptr && env_override[0] != '\0') {
        return {std::filesystem::path(env_override)};
    }

    std::vector<std::filesystem::path> paths;
#ifdef ARONG_FCITX_ADDONDIR
    if (std::string_view(ARONG_FCITX_ADDONDIR).size() > 0) {
        AppendUnique(paths, std::filesystem::path(ARONG_FCITX_ADDONDIR) / "libarongstudy.so");
    }
#endif
    if (const auto exe_dir = SelfExecutableDir(); exe_dir.has_value()) {
        const auto prefix = exe_dir->parent_path();
        if (!prefix.empty()) {
            AppendUnique(paths, prefix / "lib" / "fcitx5" / "libarongstudy.so");
            AppendUnique(paths, prefix / "lib64" / "fcitx5" / "libarongstudy.so");
        }
    }
    AppendUnique(paths, "/usr/lib/fcitx5/libarongstudy.so");
    AppendUnique(paths, "/usr/lib64/fcitx5/libarongstudy.so");
    AppendUnique(paths, "/usr/local/lib/fcitx5/libarongstudy.so");
    AppendUnique(paths, "/usr/lib/x86_64-linux-gnu/fcitx5/libarongstudy.so");
    AppendUnique(paths, "/usr/lib/aarch64-linux-gnu/fcitx5/libarongstudy.so");
    return paths;
}

std::optional<std::filesystem::path> FindExistingAddonLibrary() {
    std::error_code ec;
    for (const auto &candidate : ResolveAddonLibraryPaths()) {
        ec.clear();
        if (std::filesystem::exists(candidate, ec) && !ec) {
            return candidate;
        }
    }
    return std::nullopt;
}

std::filesystem::path ResolveWritableTarget(const std::filesystem::path &path) {
    std::error_code ec;
    if (!std::filesystem::is_symlink(path, ec) || ec) {
        return path;
    }

    // Follow chained symlinks (including dangling targets) without breaking the link itself.
    std::filesystem::path current = path;
    for (int depth = 0; depth < 32; ++depth) {
        ec.clear();
        if (!std::filesystem::is_symlink(current, ec) || ec) {
            break;
        }
        const auto link_target = std::filesystem::read_symlink(current, ec);
        if (ec || link_target.empty()) {
            break;
        }
        if (link_target.is_absolute()) {
            current = link_target;
        } else {
            current = current.parent_path() / link_target;
        }
    }

    ec.clear();
    const auto canonical = std::filesystem::weakly_canonical(current, ec);
    if (!ec && !canonical.empty()) {
        return canonical;
    }
    return current.lexically_normal();
}

bool WriteBytesAtomic(const std::filesystem::path &path, std::string_view content, unsigned int mode,
                      std::string *error_out) {
    const std::filesystem::path target = ResolveWritableTarget(path);
    std::error_code ec;
    const std::filesystem::path parent = target.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (error_out != nullptr) {
                *error_out = "Failed to create directory " + parent.string() + ": " + ec.message();
            }
            return false;
        }
    }

#ifndef _WIN32
    std::string tmpl = target.string() + ".tmp.XXXXXX";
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

    if (::fchmod(fd, static_cast<mode_t>(mode & 0777U)) != 0) {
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
    if (::rename(tmp_path.c_str(), target.c_str()) != 0) {
        ::unlink(tmp_path.c_str());
        if (error_out != nullptr) {
            *error_out = std::string("rename failed: ") + std::strerror(errno);
        }
        return false;
    }
    return true;
#else
    (void)mode;
    const std::filesystem::path tmp = target.string() + ".tmp";
    std::ofstream out(tmp, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!out || !(out << content)) {
        if (error_out != nullptr) {
            *error_out = "Failed writing temporary file";
        }
        std::filesystem::remove(tmp, ec);
        return false;
    }
    out.close();
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        if (error_out != nullptr) {
            *error_out = "Failed renaming temporary file: " + ec.message();
        }
        return false;
    }
    return true;
#endif
}

bool ReadFileBounded(const std::filesystem::path &path, std::size_t max_bytes, std::string *out,
                     std::string *error_out) {
    if (out != nullptr) {
        out->clear();
    }
#ifndef _WIN32
    errno = 0;
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        if (error_out != nullptr) {
            *error_out = "Could not open file " + path.string() + ": " + std::strerror(errno);
        }
        return false;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        const int err = errno;
        ::close(fd);
        if (error_out != nullptr) {
            *error_out = "Could not stat file " + path.string() + ": " + std::strerror(err);
        }
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        ::close(fd);
        if (error_out != nullptr) {
            *error_out = "Path is not a regular file: " + path.string();
        }
        return false;
    }
    if (st.st_size < 0 || static_cast<std::uintmax_t>(st.st_size) > static_cast<std::uintmax_t>(max_bytes)) {
        ::close(fd);
        if (error_out != nullptr) {
            *error_out =
                "File exceeds maximum allowed size (" + std::to_string(max_bytes) + " bytes): " + path.string();
        }
        return false;
    }

    std::string buffer;
    if (st.st_size > 0) {
        buffer.reserve(static_cast<std::size_t>(st.st_size));
    }
    char chunk[16384];
    for (;;) {
        const ssize_t n = ::read(fd, chunk, sizeof(chunk));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            const int err = errno;
            ::close(fd);
            if (error_out != nullptr) {
                *error_out = "Failed reading file " + path.string() + ": " + std::strerror(err);
            }
            return false;
        }
        if (n == 0) {
            break;
        }
        const auto count = static_cast<std::size_t>(n);
        if (count > max_bytes - buffer.size()) {
            ::close(fd);
            if (error_out != nullptr) {
                *error_out =
                    "File exceeds maximum allowed size (" + std::to_string(max_bytes) + " bytes): " + path.string();
            }
            return false;
        }
        buffer.append(chunk, count);
    }
    ::close(fd);
    if (out != nullptr) {
        *out = std::move(buffer);
    }
    return true;
#else
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        if (error_out != nullptr) {
            *error_out = "Path is not a regular file: " + path.string();
        }
        return false;
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > max_bytes) {
        if (error_out != nullptr) {
            *error_out =
                "File exceeds maximum allowed size (" + std::to_string(max_bytes) + " bytes): " + path.string();
        }
        return false;
    }
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in) {
        if (error_out != nullptr) {
            *error_out = "Could not open file: " + path.string();
        }
        return false;
    }
    std::string buffer;
    buffer.reserve(static_cast<std::size_t>(size));
    char chunk[16384];
    while (in) {
        in.read(chunk, sizeof(chunk));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) {
            break;
        }
        if (got > max_bytes - buffer.size()) {
            if (error_out != nullptr) {
                *error_out =
                    "File exceeds maximum allowed size (" + std::to_string(max_bytes) + " bytes): " + path.string();
            }
            return false;
        }
        buffer.append(chunk, got);
    }
    if (!in && !in.eof()) {
        if (error_out != nullptr) {
            *error_out = "Failed reading file: " + path.string();
        }
        return false;
    }
    if (out != nullptr) {
        *out = std::move(buffer);
    }
    return true;
#endif
}

} // namespace arong_study
