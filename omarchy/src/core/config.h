#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace arong_study {

struct Config {
    // [general]
    bool sentence_translation = false;
    bool sentence_vocabulary = false;
    int page_size = 6;

    // [input]
    std::string schema = "quanpin"; // "quanpin" | "shuangpin"
    std::string shuangpin_schema =
        "xiaohe"; // "xiaohe"|"ziranma"|"microsoft"|"sogou"|"ziguang"|"zhinengabc"|"zhongwenzhixing"|"guobiao"|"pinyinjiajia"
    bool default_output_english = true;      // Initial output mode in sentence translation mode
    std::string punctuation_lock = "follow"; // "follow" | "chinese" | "english"
    bool fuzzy_pinyin = false;

    // [ai_assistant]
    std::string provider = "local"; // "local"|"openai"|"deepseek"|"siliconflow"|"groq"|"custom"
    std::string endpoint = "http://127.0.0.1:8317/v1";
    std::string token;
    std::string model;
    std::string prompt_id = "daily"; // "daily"|"casual"|"academic"|"creative"|"custom_1"|"custom_2"|"custom_3"
    std::string prompt_custom_1;
    std::string prompt_custom_2;
    std::string prompt_custom_3;
    int connect_timeout_ms = 2500;
    int request_timeout_ms = 15000;
    int debounce_ms = 250;

    // [network]
    std::string proxy_mode = "system"; // "system" | "none" | "custom"
    std::string proxy_server;

    bool operator==(const Config &) const = default;
};

std::filesystem::path DefaultConfigPath(const std::filesystem::path &config_root_override = {});
std::filesystem::path DefaultStateDir(const std::filesystem::path &state_root_override = {});
std::filesystem::path DefaultCetDictPath();
std::filesystem::path DefaultDevSpokenDictPath();
std::filesystem::path DefaultUserHistoryPath(const std::filesystem::path &data_root_override = {});
std::filesystem::path DefaultUserDictPath(const std::filesystem::path &data_root_override = {});

Config ParseConfigToml(std::string_view content);
std::string SerializeConfigToml(const Config &config);

enum class ConfigLoadStatus {
    Loaded,
    NotFound,
    Error,
};

ConfigLoadStatus LoadConfigStrict(const std::filesystem::path &path, Config *config_out,
                                  std::string *error_out = nullptr);
Config LoadConfig(const std::filesystem::path &path, std::string *error_out = nullptr);
bool SaveConfigAtomic(const std::filesystem::path &path, const Config &config, std::string *error_out = nullptr);

std::string ResolveApiKey(const Config &config);
bool IsUsableSecret(std::string_view token);
bool IsUsableApiConfig(const Config &config);

} // namespace arong_study
