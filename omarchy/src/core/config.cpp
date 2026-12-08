#include "core/config.h"
#include "core/openai_url.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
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

std::string EscapeTomlString(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    for (const char ch : value) {
        switch (ch) {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            out.push_back(ch);
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string UnescapeTomlString(std::string_view body) {
    std::string out;
    out.reserve(body.size());
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (body[i] == '\\' && i + 1 < body.size()) {
            ++i;
            switch (body[i]) {
            case '\\':
                out.push_back('\\');
                break;
            case '"':
                out.push_back('"');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            default:
                out.push_back(body[i]);
                break;
            }
        } else {
            out.push_back(body[i]);
        }
    }
    return out;
}

std::string StripInlineComment(std::string_view raw) {
    bool in_double = false;
    bool in_single = false;
    bool escaped = false;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char ch = raw[i];
        if (in_double) {
            if (escaped) {
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                in_double = false;
            }
        } else if (in_single) {
            if (ch == '\'') {
                in_single = false;
            }
        } else {
            if (ch == '"') {
                in_double = true;
            } else if (ch == '\'') {
                in_single = true;
            } else if (ch == '#') {
                return Trim(raw.substr(0, i));
            }
        }
    }
    return Trim(raw);
}

bool ParseBool(std::string_view value, bool fallback) {
    const std::string lower = ToLower(Trim(value));
    if (lower == "true" || lower == "1" || lower == "yes" || lower == "on") {
        return true;
    }
    if (lower == "false" || lower == "0" || lower == "no" || lower == "off") {
        return false;
    }
    return fallback;
}

int ParseClampedInt(std::string_view value, int fallback, int min_val, int max_val) {
    const std::string trimmed = Trim(value);
    if (trimmed.empty()) {
        return fallback;
    }
    char *end = nullptr;
    errno = 0;
    const long parsed = std::strtol(trimmed.c_str(), &end, 10);
    if (errno != 0 || end == trimmed.c_str() || *end != '\0') {
        return fallback;
    }
    if (parsed < min_val) {
        return min_val;
    }
    if (parsed > max_val) {
        return max_val;
    }
    return static_cast<int>(parsed);
}

std::string ParseStringValue(std::string_view raw) {
    const std::string trimmed = Trim(raw);
    if (trimmed.size() >= 2 && trimmed.front() == '"' && trimmed.back() == '"') {
        return UnescapeTomlString(std::string_view(trimmed).substr(1, trimmed.size() - 2));
    }
    if (trimmed.size() >= 2 && trimmed.front() == '\'' && trimmed.back() == '\'') {
        return trimmed.substr(1, trimmed.size() - 2);
    }
    return trimmed;
}

std::filesystem::path EnvPathOrSubdir(const char *xdg_var, std::string_view fallback_rel) {
    if (const char *xdg = std::getenv(xdg_var); xdg != nullptr && xdg[0] != '\0') {
        return std::filesystem::path(xdg);
    }
    if (const char *home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        return std::filesystem::path(home) / fallback_rel;
    }
    return std::filesystem::path(".") / fallback_rel;
}

} // namespace

std::filesystem::path DefaultConfigPath(const std::filesystem::path &config_root_override) {
    if (!config_root_override.empty()) {
        return config_root_override / "arong-study-ime" / "config.toml";
    }
    if (const char *override_path = std::getenv("ARONG_STUDY_CONFIG");
        override_path != nullptr && override_path[0] != '\0') {
        return std::filesystem::path(override_path);
    }
    return EnvPathOrSubdir("XDG_CONFIG_HOME", ".config") / "arong-study-ime" / "config.toml";
}

std::filesystem::path DefaultStateDir(const std::filesystem::path &state_root_override) {
    if (!state_root_override.empty()) {
        return state_root_override / "community.arong-study-ime";
    }
    return EnvPathOrSubdir("XDG_STATE_HOME", ".local/state") / "community.arong-study-ime";
}

std::filesystem::path DefaultCetDictPath() {
    if (const char *override_path = std::getenv("ARONG_CET_BIN_PATH");
        override_path != nullptr && override_path[0] != '\0') {
        return std::filesystem::path(override_path);
    }
    const auto user_path = EnvPathOrSubdir("XDG_DATA_HOME", ".local/share") / "arong-study-ime" / "cet.bin";
    std::error_code ec;
    if (std::filesystem::exists(user_path, ec)) {
        return user_path;
    }
    return std::filesystem::path("/usr/share/arong-study-ime/cet.bin");
}

std::filesystem::path DefaultDevSpokenDictPath() {
    if (const char *override_path = std::getenv("ARONG_DEV_SPOKEN_DICT_PATH");
        override_path != nullptr && override_path[0] != '\0') {
        return std::filesystem::path(override_path);
    }
    const auto user_path =
        EnvPathOrSubdir("XDG_DATA_HOME", ".local/share") / "arong-study-ime" / "arong_dev_spoken.dict";
    std::error_code ec;
    if (std::filesystem::exists(user_path, ec)) {
        return user_path;
    }
    return std::filesystem::path("/usr/share/arong-study-ime/arong_dev_spoken.dict");
}

Config ParseConfigToml(std::string_view content) {
    Config cfg;
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB && static_cast<unsigned char>(content[2]) == 0xBF) {
        content.remove_prefix(3);
    }

    std::string section;
    std::size_t pos = 0;
    while (pos < content.size()) {
        const std::size_t line_end = content.find('\n', pos);
        std::string_view raw_line =
            line_end == std::string_view::npos ? content.substr(pos) : content.substr(pos, line_end - pos);
        pos = line_end == std::string_view::npos ? content.size() : line_end + 1;
        if (!raw_line.empty() && raw_line.back() == '\r') {
            raw_line.remove_suffix(1);
        }

        const std::string trimmed = Trim(raw_line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }
        if (trimmed.front() == '[') {
            const std::size_t close = trimmed.find(']');
            if (close != std::string::npos) {
                section = ToLower(Trim(std::string_view(trimmed).substr(1, close - 1)));
            }
            continue;
        }

        const std::size_t eq = raw_line.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string key = ToLower(Trim(raw_line.substr(0, eq)));
        std::string val_raw = Trim(raw_line.substr(eq + 1));

        // Handle TOML multiline basic strings """..."""
        std::string value;
        bool is_multiline = false;
        if (val_raw.size() >= 3 && val_raw.compare(0, 3, "\"\"\"") == 0) {
            is_multiline = true;
            std::string body = val_raw.substr(3);
            const std::size_t inline_end = body.find("\"\"\"");
            if (inline_end != std::string::npos) {
                value = UnescapeTomlString(std::string_view(body).substr(0, inline_end));
            } else {
                std::string accum;
                if (!body.empty()) {
                    accum += body;
                    accum.push_back('\n');
                }
                while (pos < content.size()) {
                    const std::size_t nl = content.find('\n', pos);
                    std::string_view next_line =
                        nl == std::string_view::npos ? content.substr(pos) : content.substr(pos, nl - pos);
                    pos = nl == std::string_view::npos ? content.size() : nl + 1;
                    if (!next_line.empty() && next_line.back() == '\r') {
                        next_line.remove_suffix(1);
                    }
                    const std::size_t end_quotes = next_line.find("\"\"\"");
                    if (end_quotes != std::string_view::npos) {
                        accum.append(next_line.data(), end_quotes);
                        break;
                    }
                    accum.append(next_line.data(), next_line.size());
                    accum.push_back('\n');
                }
                value = UnescapeTomlString(accum);
            }
        } else {
            val_raw = StripInlineComment(val_raw);
            value = ParseStringValue(val_raw);
        }

        if (section == "general") {
            if (key == "sentence_translation") {
                cfg.sentence_translation = ParseBool(val_raw, cfg.sentence_translation);
            } else if (key == "sentence_vocabulary") {
                cfg.sentence_vocabulary = ParseBool(val_raw, cfg.sentence_vocabulary);
            } else if (key == "page_size") {
                cfg.page_size = ParseClampedInt(val_raw, cfg.page_size, 3, 9);
            }
        } else if (section == "input") {
            if (key == "schema") {
                const std::string lower = ToLower(value);
                if (lower == "quanpin" || lower == "shuangpin") {
                    cfg.schema = lower;
                }
            } else if (key == "shuangpin_schema") {
                if (!value.empty()) {
                    cfg.shuangpin_schema = ToLower(value);
                }
            } else if (key == "default_output_english") {
                cfg.default_output_english = ParseBool(val_raw, cfg.default_output_english);
            } else if (key == "punctuation_lock") {
                const std::string lower = ToLower(value);
                if (lower == "follow" || lower == "chinese" || lower == "english") {
                    cfg.punctuation_lock = lower;
                }
            } else if (key == "fuzzy_pinyin") {
                cfg.fuzzy_pinyin = ParseBool(val_raw, cfg.fuzzy_pinyin);
            }
        } else if (section == "ai_assistant") {
            if (key == "provider") {
                if (!value.empty()) {
                    cfg.provider = ToLower(value);
                }
            } else if (key == "endpoint") {
                cfg.endpoint = value;
            } else if (key == "token") {
                cfg.token = value;
            } else if (key == "model") {
                cfg.model = value;
            } else if (key == "prompt_id") {
                if (!value.empty()) {
                    cfg.prompt_id = ToLower(value);
                }
            } else if (key == "prompt_custom_1" || (key == "prompt" && cfg.prompt_custom_1.empty())) {
                cfg.prompt_custom_1 = value;
            } else if (key == "prompt_custom_2") {
                cfg.prompt_custom_2 = value;
            } else if (key == "prompt_custom_3") {
                cfg.prompt_custom_3 = value;
            } else if (key == "connect_timeout_ms" && !is_multiline) {
                cfg.connect_timeout_ms = ParseClampedInt(val_raw, cfg.connect_timeout_ms, 200, 30000);
            } else if (key == "request_timeout_ms" && !is_multiline) {
                cfg.request_timeout_ms = ParseClampedInt(val_raw, cfg.request_timeout_ms, 1000, 120000);
            } else if (key == "debounce_ms" && !is_multiline) {
                cfg.debounce_ms = ParseClampedInt(val_raw, cfg.debounce_ms, 0, 2000);
            }
        } else if (section == "network") {
            if (key == "proxy_mode") {
                const std::string lower = ToLower(value);
                if (lower == "system" || lower == "none" || lower == "custom") {
                    cfg.proxy_mode = lower;
                }
            } else if (key == "proxy_server") {
                cfg.proxy_server = value;
            }
        }
    }
    return cfg;
}

std::string SerializeConfigToml(const Config &config) {
    std::ostringstream out;
    out << "# Arong Study IME (Omarchy Edition) Configuration\n";
    out << "# File permissions are automatically enforced as 0600 (owner read/write only).\n\n";

    out << "[general]\n";
    out << "sentence_translation = " << (config.sentence_translation ? "true" : "false") << "\n";
    out << "sentence_vocabulary = " << (config.sentence_vocabulary ? "true" : "false") << "\n";
    out << "page_size = " << std::clamp(config.page_size, 3, 9) << "\n\n";

    out << "[input]\n";
    out << "schema = " << EscapeTomlString(config.schema) << "\n";
    out << "shuangpin_schema = " << EscapeTomlString(config.shuangpin_schema) << "\n";
    out << "default_output_english = " << (config.default_output_english ? "true" : "false") << "\n";
    out << "punctuation_lock = " << EscapeTomlString(config.punctuation_lock) << "\n";
    out << "fuzzy_pinyin = " << (config.fuzzy_pinyin ? "true" : "false") << "\n\n";

    out << "[ai_assistant]\n";
    out << "provider = " << EscapeTomlString(config.provider) << "\n";
    out << "endpoint = " << EscapeTomlString(config.endpoint) << "\n";
    out << "token = " << EscapeTomlString(config.token) << "\n";
    out << "model = " << EscapeTomlString(config.model) << "\n";
    out << "prompt_id = " << EscapeTomlString(config.prompt_id) << "\n";
    out << "prompt_custom_1 = " << EscapeTomlString(config.prompt_custom_1) << "\n";
    out << "prompt_custom_2 = " << EscapeTomlString(config.prompt_custom_2) << "\n";
    out << "prompt_custom_3 = " << EscapeTomlString(config.prompt_custom_3) << "\n";
    out << "connect_timeout_ms = " << std::clamp(config.connect_timeout_ms, 200, 30000) << "\n";
    out << "request_timeout_ms = " << std::clamp(config.request_timeout_ms, 1000, 120000) << "\n";
    out << "debounce_ms = " << std::clamp(config.debounce_ms, 0, 2000) << "\n\n";

    out << "[network]\n";
    out << "proxy_mode = " << EscapeTomlString(config.proxy_mode) << "\n";
    out << "proxy_server = " << EscapeTomlString(config.proxy_server) << "\n";
    return out.str();
}

ConfigLoadStatus LoadConfigStrict(const std::filesystem::path &path, Config *config_out, std::string *error_out) {
    if (config_out != nullptr) {
        *config_out = Config{};
    }
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (ec) {
        if (error_out != nullptr) {
            *error_out = "Cannot access config file " + path.string() + ": " + ec.message();
        }
        return ConfigLoadStatus::Error;
    }
    if (!exists) {
        return ConfigLoadStatus::NotFound;
    }
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        if (error_out != nullptr) {
            *error_out = "Config path is not a regular file: " + path.string();
        }
        return ConfigLoadStatus::Error;
    }

    errno = 0;
    std::ifstream input(path, std::ios::in | std::ios::binary);
    if (!input) {
        if (error_out != nullptr) {
            const int err_no = errno;
            *error_out = "Could not open config file " + path.string() +
                         (err_no != 0 ? (": " + std::string(std::strerror(err_no))) : std::string{});
        }
        return ConfigLoadStatus::Error;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (!input && !input.eof()) {
        if (error_out != nullptr) {
            *error_out = "Failed reading config file: " + path.string();
        }
        return ConfigLoadStatus::Error;
    }
    if (config_out != nullptr) {
        *config_out = ParseConfigToml(buffer.str());
    }
    return ConfigLoadStatus::Loaded;
}

Config LoadConfig(const std::filesystem::path &path, std::string *error_out) {
    Config cfg;
    const auto status = LoadConfigStrict(path, &cfg, error_out);
    if (status == ConfigLoadStatus::NotFound && error_out != nullptr) {
        *error_out = "Could not open config file: " + path.string();
    }
    return cfg;
}

bool SaveConfigAtomic(const std::filesystem::path &path, const Config &config, std::string *error_out) {
    const std::string payload = SerializeConfigToml(config);
    std::error_code ec;
    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (error_out != nullptr) {
                *error_out = "Failed to create config directory: " + ec.message();
            }
            return false;
        }
    }

#ifndef _WIN32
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

    if (::fchmod(fd, S_IRUSR | S_IWUSR) != 0) {
        if (error_out != nullptr) {
            *error_out = std::string("fchmod(0600) failed: ") + std::strerror(errno);
        }
        cleanup_tmp();
        return false;
    }

    std::size_t written = 0;
    while (written < payload.size()) {
        const ssize_t n = ::write(fd, payload.data() + written, payload.size() - written);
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
#else
    const std::filesystem::path tmp = path.string() + ".tmp";
    std::ofstream out(tmp, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!out || !(out << payload)) {
        if (error_out != nullptr) {
            *error_out = "Failed writing temporary config file";
        }
        std::filesystem::remove(tmp, ec);
        return false;
    }
    out.close();
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        if (error_out != nullptr) {
            *error_out = "Failed renaming temporary config file: " + ec.message();
        }
        return false;
    }
    return true;
#endif
}

std::string ResolveApiKey(const Config &config) {
    if (const char *env_key = std::getenv("ARONG_API_KEY"); env_key != nullptr) {
        const std::string trimmed = Trim(env_key);
        if (!trimmed.empty()) {
            return trimmed;
        }
    }
    return Trim(config.token);
}

bool IsUsableSecret(std::string_view token) {
    const std::string trimmed = Trim(token);
    if (trimmed.empty()) {
        return false;
    }
    const std::string lower = ToLower(trimmed);
    static constexpr std::array<std::string_view, 8> kPlaceholders = {
        "your_api_key", "your-api-key", "replace_me", "changeme", "sk-...", "sk-xxxx", "placeholder", "none",
    };
    for (const std::string_view placeholder : kPlaceholders) {
        if (lower == placeholder) {
            return false;
        }
    }
    return true;
}

bool IsUsableApiConfig(const Config &config) {
    if (openai_url::HasControlChars(config.endpoint)) {
        return false;
    }
    const std::string endpoint = openai_url::ChatCompletionsEndpoint(config.endpoint);
    if (!openai_url::IsHttpOrHttpsUrl(endpoint)) {
        return false;
    }
    if (Trim(config.model).empty()) {
        return false;
    }
    const std::string api_key = ResolveApiKey(config);
    if (openai_url::HasControlChars(api_key)) {
        return false;
    }
    const std::string provider = ToLower(Trim(config.provider));
    const bool optional_key = openai_url::IsDirectLocalUrl(endpoint) || provider == "custom";
    if (optional_key) {
        return api_key.empty() || IsUsableSecret(api_key);
    }
    return IsUsableSecret(api_key);
}

} // namespace arong_study
