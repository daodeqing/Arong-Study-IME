#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arong_study {

std::filesystem::path ResolveConfigRoot(const std::filesystem::path &config_root_override = {});
std::filesystem::path ResolveStateRoot(const std::filesystem::path &state_root_override = {});
std::filesystem::path ResolveDataRoot(const std::filesystem::path &data_root_override = {});

// Respects FCITX_CONFIG_HOME when config_root_override is empty.
std::filesystem::path ResolveFcitxConfigDir(const std::filesystem::path &config_root_override = {});

// Searches env override -> XDG_DATA_HOME -> sibling ../share beside /proc/self/exe
// -> compile-time ARONG_INSTALL_DATADIR -> XDG_DATA_DIRS -> /usr/share fallback.
std::filesystem::path ResolveDataFile(const char *env_override_name, std::string_view relative_name);

std::filesystem::path UserDataDir(const std::filesystem::path &data_root_override = {});

// Resolves candidate paths for libarongstudy.so across prefixes and distros.
std::vector<std::filesystem::path> ResolveAddonLibraryPaths();
std::optional<std::filesystem::path> FindExistingAddonLibrary();

// Resolves symlink chains so atomic writes preserve dotfiles symlinks instead of replacing them.
std::filesystem::path ResolveWritableTarget(const std::filesystem::path &path);

// Atomically writes bytes through ResolveWritableTarget with explicit permissions and fsync.
bool WriteBytesAtomic(const std::filesystem::path &path, std::string_view content, unsigned int mode,
                      std::string *error_out = nullptr);

// Reads a regular file into memory while enforcing a hard byte cap before and during reads.
// Returns false on I/O errors, non-regular files (FIFO/device/directory), or size overflow.
bool ReadFileBounded(const std::filesystem::path &path, std::size_t max_bytes, std::string *out,
                     std::string *error_out = nullptr);

} // namespace arong_study
