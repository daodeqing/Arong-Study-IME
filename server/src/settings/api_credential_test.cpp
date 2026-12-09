#include "api_credential_test.h"
#include "ai/ai_provider_store.h"
#include "ai/bearer_auth_header.h"
#include "ai/openai_compatible_url.h"
#include "ai/provider_utils.h"
#include "api_credential_test_request.h"

#include "cloud/ai_translation.h"
#include "cloud/translation_gloss.h"
#include "config/ime_config.h"

#include "utils/network_proxy.h"
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <vector>

namespace
{
constexpr long kConnectTimeoutMs = 5000;
constexpr long kRequestTimeoutMs = 15000;
constexpr std::size_t kMaxResponseBytes = 256 * 1024;
constexpr std::size_t kMaxModelListBytes = 4 * 1024 * 1024;
constexpr std::size_t kMaxParsedModels = 2000;
constexpr std::size_t kMaxModelIdBytes = 256;
constexpr std::size_t kMaxErrorTextBytes = 512;

std::string SanitizeSingleLine(const std::string &text, std::size_t max_bytes)
{
    std::string out;
    out.reserve((std::min)(text.size(), max_bytes));
    for (const unsigned char ch : text)
    {
        if (out.size() >= max_bytes)
            break;
        if (ch < 0x20U || ch == 0x7FU)
        {
            if (ch == '\t' || ch == '\n' || ch == '\r')
                out.push_back(' ');
            continue;
        }
        out.push_back(static_cast<char>(ch));
    }
    return OpenAiCompatibleUrl::Trim(out);
}

struct HttpResponse
{
    CURLcode code = CURLE_FAILED_INIT;
    long status = 0;
    std::string body;
    std::string error;
    std::size_t max_bytes = kMaxResponseBytes;
};

std::string Value(const ApiCredentialTest::Request &request, const char *key)
{
    const auto found = request.config.find(key);
    return found == request.config.end() ? std::string{} : CloudTranslation::TrimSecret(found->second);
}

bool HasHeaderControlChars(std::string_view value)
{
    return value.find_first_of("\r\n\0", 0, 3) != std::string_view::npos;
}

int CancelProgressCallback(void *clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    const auto *is_cancelled = static_cast<const std::function<bool()> *>(clientp);
    return (is_cancelled && *is_cancelled && (*is_cancelled)()) ? 1 : 0;
}

void ApplyCancelCallback(CURL *curl, const std::function<bool()> &is_cancelled)
{
    if (!is_cancelled)
        return;
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, CancelProgressCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::function<bool()> *>(&is_cancelled));
}

size_t WriteResponse(char *data, size_t size, size_t count, void *user)
{
    const size_t bytes = size * count;
    auto *response = static_cast<HttpResponse *>(user);
    if (bytes > response->max_bytes - (std::min)(response->body.size(), response->max_bytes))
        return 0;
    response->body.append(data, bytes);
    return bytes;
}

void InitCurl()
{
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

bool IsFlexibleCustomProvider(std::string_view provider)
{
    return !provider.empty() && (provider == "custom" || !AiAssistant::ProviderStore::IsBuiltinProvider(provider));
}

std::string ErrorDetail(const HttpResponse &response, const std::string &token)
{
    std::string detail;
    if (response.code != CURLE_OK)
        detail = response.error.empty() ? curl_easy_strerror(response.code) : response.error;
    else
    {
        try
        {
            const auto root = nlohmann::json::parse(response.body);
            if (root.contains("error"))
            {
                const auto &error = root.at("error");
                if (error.is_object() && error.contains("message") && error.at("message").is_string())
                    detail = error.at("message").get<std::string>();
                else if (error.is_string())
                    detail = error.get<std::string>();
            }
            if (detail.empty() && root.contains("message") && root.at("message").is_string())
                detail = root.at("message").get<std::string>();
            if (detail.empty() && root.contains("errorMsg") && root.at("errorMsg").is_string())
                detail = root.at("errorMsg").get<std::string>();
        }
        catch (...)
        {
        }
        if (detail.empty())
            detail = "HTTP " + std::to_string(response.status);
    }
    return SanitizeSingleLine(OpenAiCompatibleUrl::RedactSecretText(detail, token), kMaxErrorTextBytes);
}

// payload 为空指针时发 GET，否则以 JSON body 发 POST。
HttpResponse PerformJsonRequest(const std::string &endpoint, const std::string &token, const std::string *payload,
                                const std::function<bool()> &is_cancelled = {},
                                std::size_t max_bytes = kMaxResponseBytes)
{
    InitCurl();
    HttpResponse response;
    response.max_bytes = max_bytes;
    if (HasHeaderControlChars(token) || HasHeaderControlChars(endpoint))
    {
        response.code = CURLE_BAD_FUNCTION_ARGUMENT;
        response.error = "凭据或接口地址包含非法控制字符。";
        return response;
    }
    if (is_cancelled && is_cancelled())
    {
        response.code = CURLE_ABORTED_BY_CALLBACK;
        response.error = "请求已取消。";
        return response;
    }
    CURL *curl = curl_easy_init();
    if (!curl)
        return response;
    char error[CURL_ERROR_SIZE] = {};
    curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, payload ? "Content-Type: application/json" : "Accept: application/json");
    const auto authorization = BearerAuthHeader::ForToken(token);
    if (authorization)
        headers = curl_slist_append(headers, authorization->c_str());
    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    NetworkProxy::ApplyToCurl(curl, endpoint);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    if (payload)
    {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload->c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload->size()));
    }
    else
    {
        curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    }
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteResponse);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, kConnectTimeoutMs);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, kRequestTimeoutMs);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    ApplyCancelCallback(curl, is_cancelled);
    response.code = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);
    response.error = error;
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return response;
}

ApiCredentialTest::Result TestChat(const ApiCredentialTest::Request &request, const std::function<bool()> &is_cancelled)
{
    const std::string token = Value(request, "token");
    const std::string provider = Value(request, "provider");
    const bool local = provider == "local";
    const bool flexible_custom = IsFlexibleCustomProvider(provider);
    const std::string configured_endpoint = Value(request, "endpoint");
    const std::string endpoint =
        configured_endpoint.empty() ? std::string{} : OpenAiCompatibleUrl::ChatCompletionsEndpoint(configured_endpoint);
    const std::string model = Value(request, "model");
    if (HasHeaderControlChars(token) || HasHeaderControlChars(endpoint))
        return {false, "API Key 或接口地址包含非法换行或控制字符。"};
    if (local || flexible_custom)
    {
        if (!token.empty() && !CloudTranslation::IsUsableSecret(token))
            return {false, "API Key 格式无效，请检查是否填写了占位符。"};
    }
    else if (!CloudTranslation::IsUsableSecret(token))
    {
        return {false, "请先填写有效的 API Key。"};
    }
    if ((local ? !OpenAiCompatibleUrl::IsLoopbackUrl(endpoint) : !OpenAiCompatibleUrl::IsHttpUrl(endpoint)) ||
        model.empty())
        return {false, local ? "本地模型地址必须使用 localhost、127.0.0.1 或 "
                               "::1，并填写模型名；如需局域网或自定义主机，请切换到 Custom 或新增自定义 API。"
                             : "请填写有效的 HTTP/HTTPS 接口地址和模型名。"};
    if (!local && !OpenAiCompatibleUrl::IsAllowedEndpointUrl(endpoint))
        return {false, "公网远程接口必须使用 https://（明文 http:// 仅限本机、局域网或 Tailscale 地址）。"};
    const std::string payload =
        local ? AiTranslation::detail::BuildRequestBody({"local", endpoint, token, model}, {"测试"}, "zh", "en").dump()
              : ApiCredentialTest::detail::BuildChatProbeRequestBody(provider, model, endpoint).dump();
    const HttpResponse response = PerformJsonRequest(endpoint, token, &payload, is_cancelled);
    if (response.code == CURLE_OK && response.status >= 200 && response.status < 300)
        return {true, local ? "本地模型连接成功，模型配置可用。" : "连接成功，API Key 和模型配置有效。"};
    return {false, "测试失败：" + ErrorDetail(response, token)};
}

ApiCredentialTest::Result TestTranslation(const ApiCredentialTest::Request &request)
{
    if (request.service != "translation.ai")
        return {false, "不支持的翻译测试类型。"};
    const auto configured = GetConfiguredTranslation();
    if (!configured)
        return {false, "请先在「整句翻译」页面填写有效的接口地址、Token 和模型。"};
    const auto config = AiTranslation::FromConfiguredTranslation(*configured);
    if (HasHeaderControlChars(config.token) || HasHeaderControlChars(config.endpoint))
        return {false, "API Key 或接口地址包含非法换行或控制字符。"};
    if (!AiTranslation::IsUsableConfig(config))
        return {false, "请先在「整句翻译」页面填写有效的接口地址、Token 和模型。"};
    const std::vector<std::string> translated = AiTranslation::TextTranslateBatch(config, {"测试"}, "zh", "en");
    if (!translated.empty() && !translated.front().empty())
        return {true, "连接成功，翻译服务配置有效。"};
    return {false, "测试失败：服务未返回有效译文，请检查凭据、接口地址和网络。"};
}
} // namespace

namespace ApiCredentialTest
{
Result Run(const Request &request, std::function<bool()> is_cancelled)
{
    if (is_cancelled && is_cancelled())
        return {false, "测试已取消。"};
    if (request.service == "translation.ai")
        return TestTranslation(request);
    if (request.service == "ai.assistant")
        return TestChat(request, is_cancelled);
    return {false, "不支持的配置测试类型。"};
}

ModelListResult FetchModels(const Request &request, std::function<bool()> is_cancelled)
{
    if (is_cancelled && is_cancelled())
        return {false, "请求已取消。", {}};
    if (request.service != "ai.assistant")
        return {false, "不支持的模型列表类型。", {}};
    const std::string token = Value(request, "token");
    const std::string provider = Value(request, "provider");
    const bool local = provider == "local";
    const bool flexible_custom = IsFlexibleCustomProvider(provider);
    const std::string configured_endpoint = Value(request, "endpoint");
    const std::string endpoint =
        configured_endpoint.empty() ? std::string{} : OpenAiCompatibleUrl::ModelsEndpoint(configured_endpoint);
    if (HasHeaderControlChars(token) || HasHeaderControlChars(endpoint))
        return {false, "API Key 或接口地址包含非法换行或控制字符。", {}};
    if (local || flexible_custom)
    {
        if (!token.empty() && !CloudTranslation::IsUsableSecret(token))
            return {false, "API Key 格式无效，请检查是否填写了占位符。", {}};
    }
    else if (!CloudTranslation::IsUsableSecret(token))
    {
        return {false, "请先填写有效的 API Key。", {}};
    }
    if (local ? !OpenAiCompatibleUrl::IsLoopbackUrl(endpoint) : !OpenAiCompatibleUrl::IsHttpUrl(endpoint))
        return {false,
                local ? "本地模型地址必须指向 localhost、127.0.0.1 或 ::1；如需局域网或自定义主机，请切换到 Custom "
                        "或新增自定义 API。"
                      : "请先填写以 http:// 或 https:// 开头的有效接口地址。",
                {}};
    if (!local && !OpenAiCompatibleUrl::IsAllowedEndpointUrl(endpoint))
        return {false, "公网远程接口必须使用 https://（明文 http:// 仅限本机、局域网或 Tailscale 地址）。", {}};

    const HttpResponse response = PerformJsonRequest(endpoint, token, nullptr, is_cancelled, kMaxModelListBytes);
    if (response.code != CURLE_OK || response.status < 200 || response.status >= 300)
    {
        return {false, "获取模型列表失败：" + ErrorDetail(response, token), {}};
    }

    try
    {
        const auto root = nlohmann::json::parse(response.body);
        std::vector<std::string> model_ids;
        const auto push_model = [&](const std::string &raw) {
            if (model_ids.size() >= kMaxParsedModels)
                return;
            const std::string id = SanitizeSingleLine(raw, kMaxModelIdBytes);
            if (!id.empty())
                model_ids.push_back(id);
        };
        if (root.contains("data") && root.at("data").is_array())
        {
            for (const auto &item : root.at("data"))
            {
                if (model_ids.size() >= kMaxParsedModels)
                    break;
                if (item.is_object() && item.contains("id") && item.at("id").is_string())
                {
                    push_model(item.at("id").get<std::string>());
                }
            }
        }
        else if (root.is_array())
        {
            for (const auto &item : root)
            {
                if (model_ids.size() >= kMaxParsedModels)
                    break;
                if (item.is_object() && item.contains("id") && item.at("id").is_string())
                {
                    push_model(item.at("id").get<std::string>());
                }
                else if (item.is_string())
                {
                    push_model(item.get<std::string>());
                }
            }
        }

        if (model_ids.empty())
        {
            return {false, "获取成功但未解析到可用模型。", {}};
        }

        std::sort(model_ids.begin(), model_ids.end());
        model_ids.erase(std::unique(model_ids.begin(), model_ids.end()), model_ids.end());
        return {true, "获取成功", std::move(model_ids)};
    }
    catch (...)
    {
        return {false, "解析服务返回的模型列表失败。", {}};
    }
}
} // namespace ApiCredentialTest
