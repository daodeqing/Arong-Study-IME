#include "core/api_client.h"

#include "core/openai_url.h"
#include "core/translator.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

namespace arong_study {
namespace {

constexpr std::size_t kMaxModelListBytes = 16U * 1024U * 1024U;
constexpr std::size_t kMaxChatTestBytes = 1024U * 1024U;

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

    EnsureCurlGlobalInit();

    CURL *curl = curl_easy_init();
    if (curl == nullptr) {
        out.curl_error = "curl_easy_init failed";
        return out;
    }
    CURLM *multi = curl_multi_init();
    if (multi == nullptr) {
        curl_easy_cleanup(curl);
        out.curl_error = "curl_multi_init failed";
        return out;
    }

    struct curl_slist *raw_headers = nullptr;
    if (body_json != nullptr) {
        raw_headers = curl_slist_append(raw_headers, "Content-Type: application/json");
    }
    raw_headers = curl_slist_append(raw_headers, "Accept: application/json");
    std::string auth_header;
    if (!token.empty()) {
        auth_header = "Authorization: Bearer " + token;
        raw_headers = curl_slist_append(raw_headers, auth_header.c_str());
    }
    const std::unique_ptr<struct curl_slist, decltype(&curl_slist_free_all)> headers(raw_headers, curl_slist_free_all);

    WriteContext write_ctx{&out.body, max_bytes, false};
    char err_buf[CURL_ERROR_SIZE] = {};
    const long connect_ms = static_cast<long>(std::clamp(config.connect_timeout_ms, 200, 30000));
    const long total_ms = static_cast<long>(std::clamp(config.request_timeout_ms, 1000, 120000));

    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
    if (body_json != nullptr) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body_json->c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body_json->size()));
    } else {
        curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    }
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, connect_ms);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, total_ms);
    curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(max_bytes));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &write_ctx);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, err_buf);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, ProgressCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::function<bool()> *>(&is_cancelled));
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "ArongStudyIME-Omarchy/1.0");

    if (openai_url::ShouldBypassProxy(endpoint, config.proxy_mode)) {
        curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
        curl_easy_setopt(curl, CURLOPT_PROXY, "");
    } else if (ToLower(Trim(config.proxy_mode)) == "custom") {
        const std::string proxy_server = Trim(config.proxy_server);
        if (!proxy_server.empty() && !openai_url::HasControlChars(proxy_server)) {
            curl_easy_setopt(curl, CURLOPT_PROXY, proxy_server.c_str());
        }
    }

    const auto t0 = std::chrono::steady_clock::now();
    if (curl_multi_add_handle(multi, curl) == CURLM_OK) {
        int running = 0;
        while ((!is_cancelled || !is_cancelled()) && curl_multi_perform(multi, &running) == CURLM_OK) {
            if (!running) {
                int pending = 0;
                while (auto *message = curl_multi_info_read(multi, &pending)) {
                    if (message->msg == CURLMSG_DONE && message->easy_handle == curl) {
                        out.code = message->data.result;
                    }
                }
                break;
            }
            if (curl_multi_poll(multi, nullptr, 0, 25, nullptr) != CURLM_OK) {
                break;
            }
        }
        if (is_cancelled && is_cancelled()) {
            out.cancelled = true;
            out.code = CURLE_ABORTED_BY_CALLBACK;
        }
        curl_multi_remove_handle(multi, curl);
    }
    const auto t1 = std::chrono::steady_clock::now();
    out.latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();

    if (out.code == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &out.http_code);
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &out.http_code);
    }
    out.overflow = write_ctx.overflow;
    if (err_buf[0] != '\0') {
        out.curl_error = err_buf;
    }

    curl_multi_cleanup(multi);
    curl_easy_cleanup(curl);
    return out;
}

bool ValidateApiKeyForRequest(const Config &config, std::string_view endpoint, std::string *api_key_out,
                              std::string *error_out) {
    const std::string api_key = ResolveApiKey(config);
    if (openai_url::HasControlChars(api_key)) {
        *error_out = "API Key 包含非法控制字符";
        return false;
    }
    const std::string provider = ToLower(Trim(config.provider));
    const bool optional_key = openai_url::IsDirectLocalUrl(endpoint) || provider == "custom";
    if (!api_key.empty() && !IsUsableSecret(api_key)) {
        *error_out = "API Key 格式无效（请勿使用占位符）";
        return false;
    }
    if (!optional_key && !IsUsableSecret(api_key)) {
        *error_out = "远程服务需要填写有效的 API Key（本地、局域网或 Custom 接口可留空）";
        return false;
    }
    *api_key_out = api_key;
    return true;
}

void AppendModelEntry(const nlohmann::json &item, std::vector<std::string> &models) {
    if (item.is_string()) {
        const std::string id = Trim(item.get<std::string>());
        if (!id.empty()) {
            models.push_back(id);
        }
        return;
    }
    if (!item.is_object()) {
        return;
    }
    if (item.contains("id") && item["id"].is_string()) {
        const std::string id = Trim(item["id"].get<std::string>());
        if (!id.empty()) {
            models.push_back(id);
            return;
        }
    }
    if (item.contains("name") && item["name"].is_string()) {
        const std::string name = Trim(item["name"].get<std::string>());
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
    if (SentenceTranslator::IsOpenAiReasoningRequest(provider, model)) {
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
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

std::vector<std::string> ParseModelListJson(std::string_view response_body) {
    const auto root = nlohmann::json::parse(response_body.begin(), response_body.end(), nullptr, false);
    if (root.is_discarded()) {
        return {};
    }

    std::vector<std::string> models;
    if (root.is_object()) {
        if (root.contains("data") && root["data"].is_array()) {
            for (const auto &item : root["data"]) {
                AppendModelEntry(item, models);
            }
        } else if (root.contains("models") && root["models"].is_array()) {
            for (const auto &item : root["models"]) {
                AppendModelEntry(item, models);
            }
        }
    } else if (root.is_array()) {
        for (const auto &item : root) {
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
        return msg;
    }
    return detail.empty() ? std::string("Request failed") : detail;
}

ModelListResult FetchModels(const Config &config, const std::function<bool()> &is_cancelled) {
    ModelListResult result;
    const std::string endpoint = openai_url::ModelsEndpoint(config.endpoint);
    result.endpoint = openai_url::StripQueryForDisplay(endpoint.empty() ? config.endpoint : endpoint);

    if (openai_url::HasControlChars(config.endpoint) || openai_url::HasControlChars(endpoint)) {
        result.error = "接口地址包含非法控制字符";
        return result;
    }
    if (!openai_url::IsHttpOrHttpsUrl(endpoint)) {
        result.error = "请输入有效的 http:// 或 https:// 接口地址";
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
        result.error = "已取消获取模型列表";
        return result;
    }
    if (raw.code != CURLE_OK) {
        result.error = raw.overflow
                           ? "模型列表响应超出 16 MiB 安全上限"
                           : (!raw.curl_error.empty() ? raw.curl_error : std::string(curl_easy_strerror(raw.code)));
        return result;
    }
    if (raw.http_code < 200 || raw.http_code >= 300) {
        result.error = ExtractApiErrorMessage(raw.http_code, raw.body);
        if (raw.http_code == 404 && openai_url::HasBareOriginPath(config.endpoint)) {
            result.error += "（当前网址不含路径，OpenAI 兼容接口通常需要 /v1 后缀，例如 " +
                            openai_url::StripQueryForDisplay(openai_url::NormalizeBaseUrl(config.endpoint)) + "/v1）";
        }
        return result;
    }

    result.models = ParseModelListJson(raw.body);
    if (result.models.empty()) {
        result.error = "接口响应成功，但未解析到可用模型列表";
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
        result.error = "接口地址包含非法控制字符";
        return result;
    }
    if (!openai_url::IsHttpOrHttpsUrl(endpoint)) {
        result.error = "请输入有效的 http:// 或 https:// 接口地址";
        return result;
    }
    if (result.model.empty()) {
        result.error = "模型名称不能为空，请先获取并选择模型或手动输入模型名称";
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
        result.error = "已取消连通性测试";
        return result;
    }
    if (raw.code != CURLE_OK) {
        result.error = raw.overflow
                           ? "响应内容超出 1 MiB 安全上限"
                           : (!raw.curl_error.empty() ? raw.curl_error : std::string(curl_easy_strerror(raw.code)));
        return result;
    }
    if (raw.http_code < 200 || raw.http_code >= 300) {
        result.error = ExtractApiErrorMessage(raw.http_code, raw.body);
        if (raw.http_code == 404 && openai_url::HasBareOriginPath(config.endpoint)) {
            result.error += "（当前网址不含路径，OpenAI 兼容接口通常需要 /v1 后缀，例如 " +
                            openai_url::StripQueryForDisplay(openai_url::NormalizeBaseUrl(config.endpoint)) + "/v1）";
        }
        return result;
    }

    const auto parsed = nlohmann::json::parse(raw.body, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object() || !parsed.contains("choices") || !parsed["choices"].is_array() ||
        parsed["choices"].empty()) {
        result.error = "服务返回了非预期的 JSON 响应格式";
        return result;
    }

    const auto &first = parsed["choices"][0];
    if (first.is_object() && first.contains("message") && first["message"].is_object() &&
        first["message"].contains("content") && first["message"]["content"].is_string()) {
        result.sample = Trim(first["message"]["content"].get<std::string>());
    }

    result.ok = true;
    return result;
}

} // namespace arong_study
