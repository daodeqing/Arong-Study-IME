#include "core/api_client.h"

#include "core/openai_url.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include <curl/curl.h>
#include <dlfcn.h>
#include <nlohmann/json.hpp>

namespace arong_study {
namespace {

constexpr std::size_t kMaxModelListBytes = 4U * 1024U * 1024U;
constexpr std::size_t kMaxChatTestBytes = 1024U * 1024U;
constexpr std::size_t kMaxParsedModels = 2000U;
constexpr std::size_t kMaxModelIdBytes = 256U;
constexpr std::size_t kMaxErrorTextBytes = 512U;
constexpr std::size_t kMaxSampleTextBytes = 512U;

std::string SanitizeSingleLine(std::string_view text, std::size_t max_bytes) {
    std::string out;
    out.reserve(std::min(text.size(), max_bytes));
    for (const unsigned char ch : text) {
        if (out.size() >= max_bytes) {
            break;
        }
        if (ch < 0x20U || ch == 0x7FU) {
            if (ch == '\t' || ch == '\n' || ch == '\r') {
                out.push_back(' ');
            }
            continue;
        }
        out.push_back(static_cast<char>(ch));
    }
    return openai_url::Trim(out);
}

std::string FormatRedactedError(std::string_view text, std::string_view api_key) {
    return SanitizeSingleLine(openai_url::RedactSecretText(text, api_key), kMaxErrorTextBytes);
}

// Lazy runtime libcurl loader so resident CLI/watcher and settings UI processes
// never map libcurl/OpenSSL/Kerberos until an actual HTTP request is invoked.
struct CurlApi {
    void *handle = nullptr;
    CURLcode (*global_init)(long) = nullptr;
    CURL *(*easy_init)() = nullptr;
    void (*easy_cleanup)(CURL *) = nullptr;
    CURLcode (*easy_setopt)(CURL *, CURLoption, ...) = nullptr;
    CURLcode (*easy_getinfo)(CURL *, CURLINFO, ...) = nullptr;
    const char *(*easy_strerror)(CURLcode) = nullptr;
    struct curl_slist *(*slist_append)(struct curl_slist *, const char *) = nullptr;
    void (*slist_free_all)(struct curl_slist *) = nullptr;
    CURLM *(*multi_init)() = nullptr;
    CURLMcode (*multi_cleanup)(CURLM *) = nullptr;
    CURLMcode (*multi_add_handle)(CURLM *, CURL *) = nullptr;
    CURLMcode (*multi_remove_handle)(CURLM *, CURL *) = nullptr;
    CURLMcode (*multi_perform)(CURLM *, int *) = nullptr;
    CURLMcode (*multi_poll)(CURLM *, struct curl_waitfd *, unsigned int, int, int *) = nullptr;
    CURLMsg *(*multi_info_read)(CURLM *, int *) = nullptr;

    bool loaded = false;

    template <typename Fn> bool LoadSym(Fn &out, const char *name) noexcept {
        void *sym = ::dlsym(handle, name);
        if (sym == nullptr) {
            return false;
        }
        std::memcpy(&out, &sym, sizeof(out));
        return true;
    }

    bool Init() noexcept {
        static constexpr std::array<const char *, 3> kSonames = {
            "libcurl.so.4",
            "libcurl-gnutls.so.4",
            "libcurl.so",
        };
        for (const char *soname : kSonames) {
            handle = ::dlopen(soname, RTLD_LAZY | RTLD_LOCAL);
            if (handle != nullptr) {
                break;
            }
        }
        if (handle == nullptr) {
            return false;
        }
        loaded = LoadSym(global_init, "curl_global_init") && LoadSym(easy_init, "curl_easy_init") &&
                 LoadSym(easy_cleanup, "curl_easy_cleanup") && LoadSym(easy_setopt, "curl_easy_setopt") &&
                 LoadSym(easy_getinfo, "curl_easy_getinfo") && LoadSym(easy_strerror, "curl_easy_strerror") &&
                 LoadSym(slist_append, "curl_slist_append") && LoadSym(slist_free_all, "curl_slist_free_all") &&
                 LoadSym(multi_init, "curl_multi_init") && LoadSym(multi_cleanup, "curl_multi_cleanup") &&
                 LoadSym(multi_add_handle, "curl_multi_add_handle") &&
                 LoadSym(multi_remove_handle, "curl_multi_remove_handle") &&
                 LoadSym(multi_perform, "curl_multi_perform") && LoadSym(multi_poll, "curl_multi_poll") &&
                 LoadSym(multi_info_read, "curl_multi_info_read");
        if (loaded) {
            global_init(CURL_GLOBAL_DEFAULT);
        }
        return loaded;
    }
};

const CurlApi &GetCurlApi() {
    static CurlApi api;
    static std::once_flag once;
    std::call_once(once, [] { api.Init(); });
    return api;
}

std::string Trim(std::string_view view) {
    return openai_url::Trim(view);
}

std::string ToLower(std::string_view view) {
    return openai_url::ToLower(view);
}

struct WriteContext {
    std::string *buffer = nullptr;
    std::size_t max_bytes = kMaxChatTestBytes;
    bool overflow = false;
};

std::size_t WriteCallback(char *ptr, std::size_t size, std::size_t nmemb, void *userdata) {
    auto *ctx = static_cast<WriteContext *>(userdata);
    if (ctx == nullptr || ctx->buffer == nullptr) {
        return 0;
    }
    if (size != 0 && nmemb > (ctx->max_bytes / size)) {
        ctx->overflow = true;
        return 0;
    }
    const std::size_t chunk = size * nmemb;
    if (ctx->buffer->size() + chunk > ctx->max_bytes) {
        ctx->overflow = true;
        return 0;
    }
    ctx->buffer->append(ptr, chunk);
    return chunk;
}

int ProgressCallback(void *clientp, curl_off_t /*dltotal*/, curl_off_t /*dlnow*/, curl_off_t /*ultotal*/,
                     curl_off_t /*ulnow*/) {
    const auto *cancelled = static_cast<const std::function<bool()> *>(clientp);
    if (cancelled != nullptr && *cancelled && (*cancelled)()) {
        return 1;
    }
    return 0;
}

struct RawHttpResult {
    CURLcode code = CURLE_FAILED_INIT;
    long http_code = 0;
    long long latency_ms = 0;
    std::string body;
    std::string curl_error;
    bool overflow = false;
    bool cancelled = false;
};

RawHttpResult PerformHttpRequest(const std::string &endpoint, const std::string &token, const std::string *body_json,
                                 const Config &config, std::size_t max_bytes,
                                 const std::function<bool()> &is_cancelled) {
    RawHttpResult out;
    if (is_cancelled && is_cancelled()) {
        out.code = CURLE_ABORTED_BY_CALLBACK;
        out.cancelled = true;
        return out;
    }

    const CurlApi &curl_api = GetCurlApi();
    if (!curl_api.loaded) {
        out.curl_error = "libcurl.so.4 is unavailable";
        return out;
    }

    CURL *curl = curl_api.easy_init();
    if (curl == nullptr) {
        out.curl_error = "curl_easy_init failed";
        return out;
    }
    CURLM *multi = curl_api.multi_init();
    if (multi == nullptr) {
        curl_api.easy_cleanup(curl);
        out.curl_error = "curl_multi_init failed";
        return out;
    }

    struct curl_slist *raw_headers = nullptr;
    if (body_json != nullptr) {
        raw_headers = curl_api.slist_append(raw_headers, "Content-Type: application/json");
    }
    raw_headers = curl_api.slist_append(raw_headers, "Accept: application/json");
    std::string auth_header;
    if (!token.empty()) {
        auth_header = "Authorization: Bearer " + token;
        raw_headers = curl_api.slist_append(raw_headers, auth_header.c_str());
    }
    auto slist_deleter = [&curl_api](struct curl_slist *list) {
        if (list != nullptr) {
            curl_api.slist_free_all(list);
        }
    };
    const std::unique_ptr<struct curl_slist, decltype(slist_deleter)> headers(raw_headers, slist_deleter);

    WriteContext write_ctx{&out.body, max_bytes, false};
    char err_buf[CURL_ERROR_SIZE] = {};
    const long connect_ms = static_cast<long>(std::clamp(config.connect_timeout_ms, 200, 30000));
    const long total_ms = static_cast<long>(std::clamp(config.request_timeout_ms, 1000, 120000));

    curl_api.easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    curl_api.easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
    if (body_json != nullptr) {
        curl_api.easy_setopt(curl, CURLOPT_POST, 1L);
        curl_api.easy_setopt(curl, CURLOPT_POSTFIELDS, body_json->c_str());
        curl_api.easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body_json->size()));
    } else {
        curl_api.easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    }
    curl_api.easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_api.easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
    curl_api.easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_api.easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_api.easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_api.easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_api.easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_api.easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, connect_ms);
    curl_api.easy_setopt(curl, CURLOPT_TIMEOUT_MS, total_ms);
    curl_api.easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(max_bytes));
    curl_api.easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
    curl_api.easy_setopt(curl, CURLOPT_WRITEDATA, &write_ctx);
    curl_api.easy_setopt(curl, CURLOPT_ERRORBUFFER, err_buf);
    curl_api.easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_api.easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, ProgressCallback);
    curl_api.easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::function<bool()> *>(&is_cancelled));
    curl_api.easy_setopt(curl, CURLOPT_USERAGENT, "ArongStudyIME-Omarchy/1.0");

    if (openai_url::ShouldBypassProxy(endpoint, config.proxy_mode)) {
        curl_api.easy_setopt(curl, CURLOPT_NOPROXY, "*");
        curl_api.easy_setopt(curl, CURLOPT_PROXY, "");
    } else if (ToLower(Trim(config.proxy_mode)) == "custom") {
        const std::string proxy_server = Trim(config.proxy_server);
        if (!proxy_server.empty() && !openai_url::HasControlChars(proxy_server)) {
            curl_api.easy_setopt(curl, CURLOPT_PROXY, proxy_server.c_str());
        }
    }

    const auto t0 = std::chrono::steady_clock::now();
    if (curl_api.multi_add_handle(multi, curl) == CURLM_OK) {
        int running = 0;
        while ((!is_cancelled || !is_cancelled()) && curl_api.multi_perform(multi, &running) == CURLM_OK) {
            if (!running) {
                int pending = 0;
                while (auto *message = curl_api.multi_info_read(multi, &pending)) {
                    if (message->msg == CURLMSG_DONE && message->easy_handle == curl) {
                        out.code = message->data.result;
                    }
                }
                break;
            }
            if (curl_api.multi_poll(multi, nullptr, 0, 50, nullptr) != CURLM_OK) {
                break;
            }
        }
        if (is_cancelled && is_cancelled()) {
            out.cancelled = true;
            out.code = CURLE_ABORTED_BY_CALLBACK;
        }
        curl_api.multi_remove_handle(multi, curl);
    }
    const auto t1 = std::chrono::steady_clock::now();
    out.latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();

    curl_api.easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &out.http_code);
    out.overflow = write_ctx.overflow;
    if (err_buf[0] != '\0') {
        out.curl_error = err_buf;
    }

    curl_api.multi_cleanup(multi);
    curl_api.easy_cleanup(curl);
    return out;
}

bool ValidateApiKeyForRequest(const Config &config, std::string_view endpoint, std::string *api_key_out,
                              std::string *error_out) {
    const std::string api_key = ResolveApiKey(config);
    if (openai_url::HasControlChars(api_key)) {
        *error_out = "API key contains invalid control characters.";
        return false;
    }
    const std::string provider = ToLower(Trim(config.provider));
    const bool optional_key = openai_url::IsDirectLocalUrl(endpoint) || provider == "custom";
    if (!api_key.empty() && !IsUsableSecret(api_key)) {
        *error_out = "Invalid API key placeholder. Enter a real key or leave blank for local services.";
        return false;
    }
    if (!optional_key && !IsUsableSecret(api_key)) {
        *error_out = "Remote provider requires a valid API key (local, LAN, or custom endpoints may leave it empty).";
        return false;
    }
    *api_key_out = api_key;
    return true;
}

void AppendModelEntry(const nlohmann::json &item, std::vector<std::string> &models) {
    if (item.is_string()) {
        const std::string id = SanitizeSingleLine(item.get<std::string>(), kMaxModelIdBytes);
        if (!id.empty()) {
            models.push_back(id);
        }
        return;
    }
    if (!item.is_object()) {
        return;
    }
    if (item.contains("id") && item["id"].is_string()) {
        const std::string id = SanitizeSingleLine(item["id"].get<std::string>(), kMaxModelIdBytes);
        if (!id.empty()) {
            models.push_back(id);
            return;
        }
    }
    if (item.contains("name") && item["name"].is_string()) {
        const std::string name = SanitizeSingleLine(item["name"].get<std::string>(), kMaxModelIdBytes);
        if (!name.empty()) {
            models.push_back(name);
        }
    }
}

nlohmann::json BuildChatProbeRequestBody(const Config &config) {
    const std::string model = Trim(config.model);
    const std::string provider = ToLower(Trim(config.provider));
    const std::string model_lower = ToLower(model);

    nlohmann::json req = {
        {"model", model},
        {"stream", false},
        {"messages",
         nlohmann::json::array({
             {{"role", "system"},
              {"content", "Translate Chinese to natural English. Return only the translation without notes."}},
             {{"role", "user"}, {"content", "你好，今天天气不错。"}},
         })},
    };

    const bool is_openai = (provider == "openai");
    req[is_openai ? "max_completion_tokens" : "max_tokens"] = 64;
    if (openai_url::IsOpenAiReasoningRequest(provider, model)) {
        req["reasoning_effort"] = "low";
    } else {
        req["temperature"] = 0.0;
    }
    if (provider == "deepseek" || model_lower.find("deepseek-") != std::string::npos) {
        req["thinking"] = {{"type", "disabled"}};
    }
    return req;
}

} // namespace

void EnsureCurlGlobalInit() {
    (void)GetCurlApi();
}

std::vector<std::string> ParseModelListJson(std::string_view response_body) {
    const auto root = nlohmann::json::parse(response_body.begin(), response_body.end(), nullptr, false);
    if (root.is_discarded()) {
        return {};
    }

    std::vector<std::string> models;
    if (root.is_object()) {
        if (root.contains("data") && root["data"].is_array()) {
            models.reserve(std::min<std::size_t>(root["data"].size(), kMaxParsedModels));
            for (const auto &item : root["data"]) {
                if (models.size() >= kMaxParsedModels) {
                    break;
                }
                AppendModelEntry(item, models);
            }
        } else if (root.contains("models") && root["models"].is_array()) {
            models.reserve(std::min<std::size_t>(root["models"].size(), kMaxParsedModels));
            for (const auto &item : root["models"]) {
                if (models.size() >= kMaxParsedModels) {
                    break;
                }
                AppendModelEntry(item, models);
            }
        }
    } else if (root.is_array()) {
        models.reserve(std::min<std::size_t>(root.size(), kMaxParsedModels));
        for (const auto &item : root) {
            if (models.size() >= kMaxParsedModels) {
                break;
            }
            AppendModelEntry(item, models);
        }
    }

    std::sort(models.begin(), models.end());
    models.erase(std::unique(models.begin(), models.end()), models.end());
    return models;
}

std::string ExtractApiErrorMessage(long http_code, std::string_view response_body) {
    std::string detail;
    if (!response_body.empty()) {
        const auto root = nlohmann::json::parse(response_body.begin(), response_body.end(), nullptr, false);
        if (!root.is_discarded() && root.is_object()) {
            if (root.contains("error")) {
                const auto &err = root["error"];
                if (err.is_object() && err.contains("message") && err["message"].is_string()) {
                    detail = Trim(err["message"].get<std::string>());
                } else if (err.is_string()) {
                    detail = Trim(err.get<std::string>());
                }
            }
            if (detail.empty() && root.contains("message") && root["message"].is_string()) {
                detail = Trim(root["message"].get<std::string>());
            }
            if (detail.empty() && root.contains("errorMsg") && root["errorMsg"].is_string()) {
                detail = Trim(root["errorMsg"].get<std::string>());
            }
            if (detail.empty() && root.contains("detail") && root["detail"].is_string()) {
                detail = Trim(root["detail"].get<std::string>());
            }
        }
    }

    if (http_code > 0) {
        std::string msg = "HTTP " + std::to_string(http_code);
        if (!detail.empty()) {
            msg += ": " + detail;
        }
        return FormatRedactedError(msg, {});
    }
    return detail.empty() ? std::string("Request failed") : FormatRedactedError(detail, {});
}

ModelListResult FetchModels(const Config &config, const std::function<bool()> &is_cancelled) {
    ModelListResult result;
    const std::string endpoint = openai_url::ModelsEndpoint(config.endpoint);
    result.endpoint = openai_url::StripQueryForDisplay(endpoint.empty() ? config.endpoint : endpoint);

    if (openai_url::HasControlChars(config.endpoint) || openai_url::HasControlChars(endpoint)) {
        result.error = "Endpoint URL contains invalid control characters.";
        return result;
    }
    if (!openai_url::IsHttpOrHttpsUrl(endpoint)) {
        result.error = "Enter a valid http:// or https:// endpoint URL.";
        return result;
    }
    if (!openai_url::IsAllowedEndpointUrl(endpoint)) {
        result.error = "Public remote endpoints must use https:// (plaintext http:// is allowed only for "
                       "local/LAN/Tailscale hosts).";
        return result;
    }

    std::string api_key;
    if (!ValidateApiKeyForRequest(config, endpoint, &api_key, &result.error)) {
        return result;
    }

    const RawHttpResult raw = PerformHttpRequest(endpoint, api_key, nullptr, config, kMaxModelListBytes, is_cancelled);
    result.http_code = raw.http_code;
    result.latency_ms = raw.latency_ms;
    result.cancelled = raw.cancelled;

    if (raw.cancelled) {
        result.error = "Model list request cancelled.";
        return result;
    }
    if (raw.code != CURLE_OK) {
        const CurlApi &curl_api = GetCurlApi();
        const char *fallback = curl_api.loaded ? curl_api.easy_strerror(raw.code) : "libcurl error";
        result.error = raw.overflow ? "Model list response exceeded the 4 MiB safety limit."
                                    : FormatRedactedError(!raw.curl_error.empty() ? raw.curl_error : fallback, api_key);
        return result;
    }
    if (raw.http_code < 200 || raw.http_code >= 300) {
        result.error = FormatRedactedError(ExtractApiErrorMessage(raw.http_code, raw.body), api_key);
        if (raw.http_code == 404 && openai_url::HasBareOriginPath(config.endpoint)) {
            result.error = SanitizeSingleLine(
                result.error + " (URL has no path; OpenAI-compatible APIs usually require /v1, e.g. " +
                    openai_url::StripQueryForDisplay(openai_url::NormalizeBaseUrl(config.endpoint)) + "/v1)",
                kMaxErrorTextBytes);
        }
        return result;
    }

    result.models = ParseModelListJson(raw.body);
    if (result.models.empty()) {
        result.error = "Endpoint responded, but no usable models were parsed.";
        return result;
    }

    result.ok = true;
    return result;
}

ApiConnectionResult TestChatConnection(const Config &config, const std::function<bool()> &is_cancelled) {
    ApiConnectionResult result;
    const std::string endpoint = openai_url::ChatCompletionsEndpoint(config.endpoint);
    result.endpoint = openai_url::StripQueryForDisplay(endpoint.empty() ? config.endpoint : endpoint);
    result.model = Trim(config.model);

    if (openai_url::HasControlChars(config.endpoint) || openai_url::HasControlChars(endpoint)) {
        result.error = "Endpoint URL contains invalid control characters.";
        return result;
    }
    if (!openai_url::IsHttpOrHttpsUrl(endpoint)) {
        result.error = "Enter a valid http:// or https:// endpoint URL.";
        return result;
    }
    if (!openai_url::IsAllowedEndpointUrl(endpoint)) {
        result.error = "Public remote endpoints must use https:// (plaintext http:// is allowed only for "
                       "local/LAN/Tailscale hosts).";
        return result;
    }
    if (result.model.empty()) {
        result.error = "Model name cannot be empty. Fetch models or enter a model ID first.";
        return result;
    }

    std::string api_key;
    if (!ValidateApiKeyForRequest(config, endpoint, &api_key, &result.error)) {
        return result;
    }

    const std::string req_body = BuildChatProbeRequestBody(config).dump();
    const RawHttpResult raw = PerformHttpRequest(endpoint, api_key, &req_body, config, kMaxChatTestBytes, is_cancelled);
    result.http_code = raw.http_code;
    result.latency_ms = raw.latency_ms;
    result.cancelled = raw.cancelled;

    if (raw.cancelled) {
        result.error = "Connection test cancelled.";
        return result;
    }
    if (raw.code != CURLE_OK) {
        const CurlApi &curl_api = GetCurlApi();
        const char *fallback = curl_api.loaded ? curl_api.easy_strerror(raw.code) : "libcurl error";
        result.error = raw.overflow ? "Response exceeded the 1 MiB safety limit."
                                    : FormatRedactedError(!raw.curl_error.empty() ? raw.curl_error : fallback, api_key);
        return result;
    }
    if (raw.http_code < 200 || raw.http_code >= 300) {
        result.error = FormatRedactedError(ExtractApiErrorMessage(raw.http_code, raw.body), api_key);
        if (raw.http_code == 404 && openai_url::HasBareOriginPath(config.endpoint)) {
            result.error = SanitizeSingleLine(
                result.error + " (URL has no path; OpenAI-compatible APIs usually require /v1, e.g. " +
                    openai_url::StripQueryForDisplay(openai_url::NormalizeBaseUrl(config.endpoint)) + "/v1)",
                kMaxErrorTextBytes);
        }
        return result;
    }

    const auto parsed = nlohmann::json::parse(raw.body, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object() || !parsed.contains("choices") || !parsed["choices"].is_array() ||
        parsed["choices"].empty()) {
        result.error = "Service returned an unexpected JSON response format.";
        return result;
    }

    const auto &first = parsed["choices"][0];
    if (first.is_object() && first.contains("message") && first["message"].is_object() &&
        first["message"].contains("content") && first["message"]["content"].is_string()) {
        result.sample = SanitizeSingleLine(
            openai_url::RedactSecretText(first["message"]["content"].get<std::string>(), api_key), kMaxSampleTextBytes);
    }

    result.ok = true;
    return result;
}

} // namespace arong_study
