#include "core/config.h"
#include "core/fcitx_ini.h"
#include "core/paths.h"
#include "core/prompt_presets.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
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

} // namespace

int main() {
    using namespace arong_study;

    const std::filesystem::path temp_dir =
        std::filesystem::temp_directory_path() / ("arong-config-test-" + std::to_string(::getpid()));
    std::error_code ec;
    // Fcitx5 [Hotkey/AltTriggerKeys] Shift_L inspection and atomic removal
    {
        const std::filesystem::path fcitx_cfg = temp_dir / "fcitx5" / "config";
        const FcitxAltTriggerInfo missing = InspectFcitxAltTriggerKeys(fcitx_cfg);
        EXPECT(!missing.file_exists);
        EXPECT(!missing.section_exists);
        EXPECT(!missing.has_shift_l);

        std::string ini_err;
        const std::string seed = "# Keep top comment\n"
                                 "[Hotkey/TriggerKeys]\n"
                                 "0=Control+space\n"
                                 "\n"
                                 "[Hotkey/AltTriggerKeys]\n"
                                 "# Keep alt comment\n"
                                 "0=Shift_L\n"
                                 "1=Shift_R\n"
                                 "2=Super+space\n"
                                 "\n"
                                 "[Behavior]\n"
                                 "ActiveByDefault=False\n";
        EXPECT(WriteBytesAtomic(fcitx_cfg, seed, 0600U, &ini_err));

        const FcitxAltTriggerInfo before = InspectFcitxAltTriggerKeys(fcitx_cfg);
        EXPECT(before.file_exists);
        EXPECT(before.section_exists);
        EXPECT(before.has_shift_l);
        EXPECT(before.keys.size() == 3U);

        bool changed = false;
        EXPECT(RemoveShiftLFromFcitxAltTriggerKeys(fcitx_cfg, &changed, &ini_err));
        EXPECT(changed);

        const FcitxAltTriggerInfo after = InspectFcitxAltTriggerKeys(fcitx_cfg);
        EXPECT(after.section_exists);
        EXPECT(!after.has_shift_l);
        EXPECT(after.keys.size() == 2U);
        EXPECT(after.keys[0] == "Shift_R");
        EXPECT(after.keys[1] == "Super+space");
        EXPECT(ReadIniValue(fcitx_cfg, "Hotkey/AltTriggerKeys", "0") == std::optional<std::string>("Shift_R"));
        EXPECT(ReadIniValue(fcitx_cfg, "Hotkey/AltTriggerKeys", "1") == std::optional<std::string>("Super+space"));
        EXPECT(!ReadIniValue(fcitx_cfg, "Hotkey/AltTriggerKeys", "2").has_value());
        EXPECT(ReadIniValue(fcitx_cfg, "Hotkey/TriggerKeys", "0") == std::optional<std::string>("Control+space"));

        // Second call is idempotent (no rewrite needed)
        changed = true;
        EXPECT(RemoveShiftLFromFcitxAltTriggerKeys(fcitx_cfg, &changed, &ini_err));
        EXPECT(!changed);

        // Removing sole Shift_L keeps explicit empty [Hotkey/AltTriggerKeys] section
        const std::filesystem::path sole_cfg = temp_dir / "fcitx5" / "config-sole";
        EXPECT(WriteBytesAtomic(sole_cfg, "[Hotkey/AltTriggerKeys]\n0=Shift_L\n", 0600U, &ini_err));
        EXPECT(RemoveShiftLFromFcitxAltTriggerKeys(sole_cfg, &changed, &ini_err));
        EXPECT(changed);
        const FcitxAltTriggerInfo sole_after = InspectFcitxAltTriggerKeys(sole_cfg);
        EXPECT(sole_after.section_exists);
        EXPECT(!sole_after.has_shift_l);
        EXPECT(sole_after.keys.empty());
    }

    std::filesystem::remove_all(temp_dir, ec);

    {
        const Config defaults;
        EXPECT(!defaults.sentence_translation);
        EXPECT(defaults.connect_timeout_ms == 2500);
        EXPECT(defaults.request_timeout_ms == 15000);
        EXPECT(defaults.debounce_ms == 250);
    }

    Config original;
    original.sentence_translation = true;
    original.sentence_vocabulary = false;
    original.page_size = 7;
    original.schema = "shuangpin";
    original.shuangpin_schema = "sogou";
    original.punctuation_lock = "english";
    original.fuzzy_pinyin = true;
    original.provider = "deepseek";
    original.endpoint = "https://api.deepseek.com/v1";
    original.token = "sk-live-secret-token-1234";
    original.model = "deepseek-chat";
    original.prompt_id = "custom_2";
    original.prompt_custom_2 = "Translate with \"quotes\" and\nnewlines.";
    original.connect_timeout_ms = 3000;
    original.request_timeout_ms = 45000;
    original.debounce_ms = 150;
    original.proxy_mode = "custom";
    original.proxy_server = "http://127.0.0.1:7890";

    const std::filesystem::path cfg_path = temp_dir / "nested" / "config.toml";
    std::string err;
    EXPECT(SaveConfigAtomic(cfg_path, original, &err));
    EXPECT(err.empty());

#ifndef _WIN32
    struct stat st {};
    EXPECT(::stat(cfg_path.c_str(), &st) == 0);
    EXPECT((st.st_mode & 0777) == 0600);
#endif

    const Config loaded = LoadConfig(cfg_path, &err);
    EXPECT(err.empty());
    EXPECT(loaded == original);

    // Clamping & BOM + multiline TOML parsing
    const std::string raw_toml = "\xEF\xBB\xBF"
                                 "[general]\n"
                                 "page_size = 99 # out of bounds\n"
                                 "sentence_translation = true\n"
                                 "[input]\n"
                                 "default_output_english = false # legacy v1 key ignored\n"
                                 "[ai_assistant]\n"
                                 "prompt_id = \"custom_1\"\n"
                                 "prompt_custom_1 = \"\"\"\n"
                                 "Line one\n"
                                 "Line two\n"
                                 "\"\"\"\n"
                                 "debounce_ms = -50\n";
    const Config parsed = ParseConfigToml(raw_toml);
    EXPECT(SerializeConfigToml(parsed).find("default_output_english") == std::string::npos);
    EXPECT(parsed.page_size == 9);
    EXPECT(parsed.sentence_translation);
    EXPECT(parsed.debounce_ms == 0);
    EXPECT(prompts::ResolvePrompt(parsed) == "Line one\nLine two");

    // Built-in presets & fallback
    EXPECT(prompts::IsBuiltinPromptId("daily"));
    EXPECT(prompts::IsBuiltinPromptId("academic"));
    EXPECT(prompts::IsValidPromptId("custom_3"));
    EXPECT(!prompts::IsValidPromptId("nonexistent"));

    Config empty_custom;
    empty_custom.prompt_id = "custom_1";
    EXPECT(prompts::ResolvePrompt(empty_custom) == prompts::BuiltinPresets()[0].prompt);

    // API usability rules (direct-local & custom allow empty token; builtin remote requires real secret)
    Config local_cfg;
    local_cfg.endpoint = "http://127.0.0.1:8317/v1";
    local_cfg.model = "qwen3";
    local_cfg.token = "";
    EXPECT(IsUsableApiConfig(local_cfg));

    Config lan_cfg;
    lan_cfg.provider = "local";
    lan_cfg.endpoint = "http://192.168.1.20:11434/v1";
    lan_cfg.model = "qwen2.5:7b";
    lan_cfg.token = "";
    EXPECT(IsUsableApiConfig(lan_cfg));

    Config custom_remote_cfg;
    custom_remote_cfg.provider = "custom";
    custom_remote_cfg.endpoint = "https://gateway.example.com/v1";
    custom_remote_cfg.model = "my-model";
    custom_remote_cfg.token = "";
    EXPECT(IsUsableApiConfig(custom_remote_cfg));
    custom_remote_cfg.token = "YOUR_API_KEY";
    EXPECT(!IsUsableApiConfig(custom_remote_cfg));
    custom_remote_cfg.token = "sk-good\ninjected";
    EXPECT(!IsUsableApiConfig(custom_remote_cfg));

    Config remote_cfg;
    remote_cfg.provider = "openai";
    remote_cfg.endpoint = "https://api.openai.com/v1";
    remote_cfg.model = "gpt-5-mini";
    remote_cfg.token = "YOUR_API_KEY";
    EXPECT(!IsUsableSecret(remote_cfg.token));
    EXPECT(!IsUsableApiConfig(remote_cfg));
    remote_cfg.token = "";
    EXPECT(!IsUsableApiConfig(remote_cfg));
    remote_cfg.token = "sk-real-key-9999";
    EXPECT(IsUsableApiConfig(remote_cfg));

    // Public remote endpoints must use https://; plaintext http:// is rejected outside local/LAN/Tailscale.
    Config insecure_remote = remote_cfg;
    insecure_remote.endpoint = "http://api.openai.com/v1";
    EXPECT(!IsUsableApiConfig(insecure_remote));
    Config insecure_custom = custom_remote_cfg;
    insecure_custom.endpoint = "http://gateway.example.com/v1";
    insecure_custom.token = "sk-real-key-9999";
    EXPECT(!IsUsableApiConfig(insecure_custom));

    // Oversized config file (> 1 MiB) fails strictly; overlong fields in TOML are bounded.
    {
        const std::filesystem::path huge_cfg = temp_dir / "oversized.toml";
        std::string huge_body(1024U * 1024U + 128U, 'a');
        std::string huge_err;
        EXPECT(WriteBytesAtomic(huge_cfg, huge_body, 0600U, &huge_err));
        Config probe;
        EXPECT(LoadConfigStrict(huge_cfg, &probe, &huge_err) == ConfigLoadStatus::Error);
        EXPECT(!huge_err.empty());

        const std::string long_endpoint(4096, 'x');
        const std::string long_prompt(16384, 'p');
        const Config clamped = ParseConfigToml("[ai_assistant]\nendpoint = \"" + long_endpoint +
                                               "\"\nprompt_custom_1 = \"" + long_prompt + "\"\n");
        EXPECT(clamped.endpoint.size() == 2048U);
        EXPECT(clamped.prompt_custom_1.size() == 8192U);
    }

    // Strict config loading distinguishes NotFound vs Loaded vs Error (unreadable / directory)
    {
        Config probe;
        std::string strict_err;
        EXPECT(LoadConfigStrict(temp_dir / "does-not-exist.toml", &probe, &strict_err) == ConfigLoadStatus::NotFound);
        EXPECT(LoadConfigStrict(cfg_path, &probe, &strict_err) == ConfigLoadStatus::Loaded);
        EXPECT(probe == original);

        const std::filesystem::path dir_as_cfg = temp_dir / "dir_not_a_file";
        std::filesystem::create_directories(dir_as_cfg, ec);
        strict_err.clear();
        EXPECT(LoadConfigStrict(dir_as_cfg, &probe, &strict_err) == ConfigLoadStatus::Error);
        EXPECT(!strict_err.empty());

#ifndef _WIN32
        if (::geteuid() != 0) {
            const std::filesystem::path unreadable = temp_dir / "unreadable.toml";
            EXPECT(SaveConfigAtomic(unreadable, original, &strict_err));
            EXPECT(::chmod(unreadable.c_str(), 0) == 0);
            strict_err.clear();
            EXPECT(LoadConfigStrict(unreadable, &probe, &strict_err) == ConfigLoadStatus::Error);
            EXPECT(!strict_err.empty());
            ::chmod(unreadable.c_str(), 0600);
        }
#endif
    }

    // DefaultDevSpokenDictPath resolves env override, XDG_DATA_HOME file, and /usr/share fallback
    {
        const char *old_dev_env = std::getenv("ARONG_DEV_SPOKEN_DICT_PATH");
        const std::string saved_dev_env = old_dev_env != nullptr ? old_dev_env : "";
        const char *old_xdg_env = std::getenv("XDG_DATA_HOME");
        const std::string saved_xdg_env = old_xdg_env != nullptr ? old_xdg_env : "";

        const std::filesystem::path custom_dict = temp_dir / "custom_dev_spoken.dict";
        ::setenv("ARONG_DEV_SPOKEN_DICT_PATH", custom_dict.c_str(), 1);
        EXPECT(DefaultDevSpokenDictPath() == custom_dict);

        ::unsetenv("ARONG_DEV_SPOKEN_DICT_PATH");
        const std::filesystem::path xdg_data = temp_dir / "xdg_data";
        const std::filesystem::path user_dict = xdg_data / "arong-study-ime" / "arong_dev_spoken.dict";
        std::filesystem::create_directories(user_dict.parent_path(), ec);
        {
            const std::filesystem::path marker_dir = user_dict.parent_path();
            EXPECT(std::filesystem::exists(marker_dir));
            if (FILE *fp = std::fopen(user_dict.c_str(), "wb"); fp != nullptr) {
                std::fputs("stub", fp);
                std::fclose(fp);
            }
        }
        ::setenv("XDG_DATA_HOME", xdg_data.c_str(), 1);
        EXPECT(DefaultDevSpokenDictPath() == user_dict);

        std::filesystem::remove(user_dict, ec);
        EXPECT(DefaultDevSpokenDictPath() == std::filesystem::path("/usr/share/arong-study-ime/arong_dev_spoken.dict"));

        if (old_dev_env != nullptr) {
            ::setenv("ARONG_DEV_SPOKEN_DICT_PATH", saved_dev_env.c_str(), 1);
        } else {
            ::unsetenv("ARONG_DEV_SPOKEN_DICT_PATH");
        }
        if (old_xdg_env != nullptr) {
            ::setenv("XDG_DATA_HOME", saved_xdg_env.c_str(), 1);
        } else {
            ::unsetenv("XDG_DATA_HOME");
        }
    }

    // Fcitx5 [Hotkey/AltTriggerKeys] Shift_L inspection and atomic removal
    {
        const std::filesystem::path fcitx_cfg = temp_dir / "fcitx5" / "config";
        const FcitxAltTriggerInfo missing = InspectFcitxAltTriggerKeys(fcitx_cfg);
        EXPECT(!missing.file_exists);
        EXPECT(!missing.section_exists);
        EXPECT(!missing.has_shift_l);

        std::string ini_err;
        const std::string seed = "# Keep top comment\n"
                                 "[Hotkey/TriggerKeys]\n"
                                 "0=Control+space\n"
                                 "\n"
                                 "[Hotkey/AltTriggerKeys]\n"
                                 "# Keep alt comment\n"
                                 "0=Shift_L\n"
                                 "1=Shift_R\n"
                                 "2=Super+space\n"
                                 "\n"
                                 "[Behavior]\n"
                                 "ActiveByDefault=False\n";
        EXPECT(WriteBytesAtomic(fcitx_cfg, seed, 0600U, &ini_err));

        const FcitxAltTriggerInfo before = InspectFcitxAltTriggerKeys(fcitx_cfg);
        EXPECT(before.file_exists);
        EXPECT(before.section_exists);
        EXPECT(before.has_shift_l);
        EXPECT(before.keys.size() == 3U);

        bool changed = false;
        EXPECT(RemoveShiftLFromFcitxAltTriggerKeys(fcitx_cfg, &changed, &ini_err));
        EXPECT(changed);

        const FcitxAltTriggerInfo after = InspectFcitxAltTriggerKeys(fcitx_cfg);
        EXPECT(after.section_exists);
        EXPECT(!after.has_shift_l);
        EXPECT(after.keys.size() == 2U);
        EXPECT(after.keys[0] == "Shift_R");
        EXPECT(after.keys[1] == "Super+space");
        EXPECT(ReadIniValue(fcitx_cfg, "Hotkey/AltTriggerKeys", "0") == std::optional<std::string>("Shift_R"));
        EXPECT(ReadIniValue(fcitx_cfg, "Hotkey/AltTriggerKeys", "1") == std::optional<std::string>("Super+space"));
        EXPECT(!ReadIniValue(fcitx_cfg, "Hotkey/AltTriggerKeys", "2").has_value());
        EXPECT(ReadIniValue(fcitx_cfg, "Hotkey/TriggerKeys", "0") == std::optional<std::string>("Control+space"));

        // Second call is idempotent (no rewrite needed)
        changed = true;
        EXPECT(RemoveShiftLFromFcitxAltTriggerKeys(fcitx_cfg, &changed, &ini_err));
        EXPECT(!changed);

        // Removing sole Shift_L keeps explicit empty [Hotkey/AltTriggerKeys] section
        const std::filesystem::path sole_cfg = temp_dir / "fcitx5" / "config-sole";
        EXPECT(WriteBytesAtomic(sole_cfg, "[Hotkey/AltTriggerKeys]\n0=Shift_L\n", 0600U, &ini_err));
        EXPECT(RemoveShiftLFromFcitxAltTriggerKeys(sole_cfg, &changed, &ini_err));
        EXPECT(changed);
        const FcitxAltTriggerInfo sole_after = InspectFcitxAltTriggerKeys(sole_cfg);
        EXPECT(sole_after.section_exists);
        EXPECT(!sole_after.has_shift_l);
        EXPECT(sole_after.keys.empty());
    }

    std::filesystem::remove_all(temp_dir, ec);

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_config passed\n";
    return EXIT_SUCCESS;
}
