#include "core/config.h"
#include "core/fcitx_ini.h"
#include "core/paths.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

int g_failures = 0;

void Expect(bool cond, const char *expr, int line) {
    if (!cond) {
        std::cerr << "FAIL at line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define EXPECT(expr) Expect(static_cast<bool>(expr), #expr, __LINE__)

class ScopedEnv {
public:
    ScopedEnv(const char *name, const std::string &value) : name_(name) {
        if (const char *prev = std::getenv(name); prev != nullptr) {
            had_prev_ = true;
            prev_ = prev;
        }
        if (value.empty()) {
            ::unsetenv(name);
        } else {
            ::setenv(name, value.c_str(), 1);
        }
    }

    ~ScopedEnv() {
        if (had_prev_) {
            ::setenv(name_.c_str(), prev_.c_str(), 1);
        } else {
            ::unsetenv(name_.c_str());
        }
    }

private:
    std::string name_;
    bool had_prev_ = false;
    std::string prev_;
};

std::string ReadAll(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::in | std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

int main() {
    using namespace arong_study;

    const std::filesystem::path temp_dir =
        std::filesystem::temp_directory_path() / ("arong-paths-test-" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::remove_all(temp_dir, ec);
    std::filesystem::create_directories(temp_dir, ec);

    // 1. FCITX_CONFIG_HOME is respected when no explicit override is passed
    {
        const auto custom_fcitx = temp_dir / "custom-fcitx";
        ScopedEnv fcitx_env("FCITX_CONFIG_HOME", custom_fcitx.string());
        EXPECT(ResolveFcitxConfigDir() == custom_fcitx);
        EXPECT(ResolveFcitxConfigDir(temp_dir / "override-cfg") == (temp_dir / "override-cfg" / "fcitx5"));
    }

    // 2. ResolveDataFile checks env override -> XDG_DATA_HOME -> XDG_DATA_DIRS
    {
        const auto xdg_data_home = temp_dir / "xdg-data-home";
        const auto xdg_data_dir1 = temp_dir / "xdg-dir-1";
        const auto xdg_data_dir2 = temp_dir / "xdg-dir-2";
        const auto env_override_file = temp_dir / "override.bin";
        const auto home_file = xdg_data_home / "arong-study-ime" / "sample.bin";
        const auto dir2_file = xdg_data_dir2 / "arong-study-ime" / "sample.bin";

        std::filesystem::create_directories(home_file.parent_path(), ec);
        std::filesystem::create_directories(dir2_file.parent_path(), ec);
        EXPECT(WriteBytesAtomic(dir2_file, "from-dir2", 0644U));

        ScopedEnv home_env("XDG_DATA_HOME", xdg_data_home.string());
        ScopedEnv dirs_env("XDG_DATA_DIRS", xdg_data_dir1.string() + ":" + xdg_data_dir2.string());
        ScopedEnv file_env("ARONG_TEST_DATA_OVERRIDE", "");

        EXPECT(ResolveDataFile("ARONG_TEST_DATA_OVERRIDE", "sample.bin") == dir2_file);

        EXPECT(WriteBytesAtomic(home_file, "from-home", 0644U));
        EXPECT(ResolveDataFile("ARONG_TEST_DATA_OVERRIDE", "sample.bin") == home_file);

        {
            ScopedEnv override_env("ARONG_TEST_DATA_OVERRIDE", env_override_file.string());
            EXPECT(ResolveDataFile("ARONG_TEST_DATA_OVERRIDE", "sample.bin") == env_override_file);
        }
    }

    // 3. ResolveWritableTarget and SaveConfigAtomic write through dotfiles symlinks without replacing them
    {
        const auto dotfiles_dir = temp_dir / "dotfiles";
        const auto link_dir = temp_dir / "config-link";
        std::filesystem::create_directories(dotfiles_dir, ec);
        std::filesystem::create_directories(link_dir, ec);

        const auto real_config = dotfiles_dir / "config.toml";
        const auto symlink_config = link_dir / "config.toml";
        EXPECT(WriteBytesAtomic(real_config, "[general]\npage_size = 5\n", 0600U));
        std::filesystem::create_symlink(real_config, symlink_config, ec);
        EXPECT(!ec);
        EXPECT(std::filesystem::is_symlink(symlink_config));
        EXPECT(ResolveWritableTarget(symlink_config) == std::filesystem::weakly_canonical(real_config));

        Config cfg;
        cfg.page_size = 8;
        cfg.model = "symlink-test-model";
        std::string err;
        EXPECT(SaveConfigAtomic(symlink_config, cfg, &err));
        EXPECT(err.empty());

        // Symlink itself must remain intact, while target holds the updated 0600 content
        EXPECT(std::filesystem::is_symlink(symlink_config));
        EXPECT(std::filesystem::read_symlink(symlink_config) == real_config);
        const Config reloaded = LoadConfig(real_config);
        EXPECT(reloaded.page_size == 8);
        EXPECT(reloaded.model == "symlink-test-model");

#ifndef _WIN32
        struct stat st {};
        EXPECT(::stat(real_config.c_str(), &st) == 0);
        EXPECT((st.st_mode & 0777) == 0600);
#endif
    }

    // 4. SetFcitxActiveByDefault writes through symlinks and preserves unrelated sections
    {
        const auto real_fcitx = temp_dir / "dotfiles" / "fcitx-config";
        const auto link_fcitx = temp_dir / "config-link" / "fcitx-config";
        EXPECT(WriteBytesAtomic(real_fcitx, "[Behavior]\nShareInputState=No\nActiveByDefault=False\n", 0644U));
        std::filesystem::create_symlink(real_fcitx, link_fcitx, ec);
        EXPECT(!ec);

        EXPECT(!ReadFcitxActiveByDefault(link_fcitx));
        std::string err;
        EXPECT(SetFcitxActiveByDefault(link_fcitx, true, &err));
        EXPECT(err.empty());
        EXPECT(std::filesystem::is_symlink(link_fcitx));
        EXPECT(ReadFcitxActiveByDefault(real_fcitx));
        const std::string content = ReadAll(real_fcitx);
        EXPECT(content.find("ShareInputState=No") != std::string::npos);
        EXPECT(content.find("ActiveByDefault=True") != std::string::npos);
    }

    // 5. ReadFileBounded enforces hard byte cap and rejects non-regular files
    {
        const auto small_file = temp_dir / "small.txt";
        EXPECT(WriteBytesAtomic(small_file, "hello world", 0600U));
        std::string out;
        std::string err;
        EXPECT(ReadFileBounded(small_file, 32U, &out, &err));
        EXPECT(out == "hello world");

        // Exceeds limit
        EXPECT(!ReadFileBounded(small_file, 5U, &out, &err));
        EXPECT(out.empty());
        EXPECT(!err.empty());

        // Directory (non-regular)
        EXPECT(!ReadFileBounded(temp_dir, 1024U, &out, &err));
        EXPECT(!err.empty());

#ifndef _WIN32
        // Character device (non-regular)
        EXPECT(!ReadFileBounded("/dev/null", 1024U, &out, &err));
        EXPECT(!err.empty());
#endif
    }

    std::filesystem::remove_all(temp_dir, ec);

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_paths passed\n";
    return EXIT_SUCCESS;
}
