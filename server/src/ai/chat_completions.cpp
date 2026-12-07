#include "chat_completions.h"

#include "ai/bearer_auth_header.h"
#include "ai/openai_compatible_url.h"
#include "utils/network_proxy.h"
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <exception>
#include <memory>

namespace
{
constexpr size_t kMaxResponseBytes = 1024 * 1024;

struct ResponseBuffer
{
    std::string text;
    bool overflow = false;
};

size_t WriteResponse(char *data, size_t size, size_t count, void *user)
{
    auto *buffer = static_cast<ResponseBuffer *>(user);
    const size_t remaining = kMaxResponseBytes - (std::min)(buffer->text.size(), kMaxResponseBytes);
    if (size != 0 && count > remaining / size)
    {
        buffer->overflow = true;
        return 0;
    }
    const size_t bytes = size * count;
    buffer->text.append(data, bytes);
    return bytes;
}

struct ThreadCurlHandles
{
    CURL *easy = nullptr;
    CURLM *multi = nullptr;

    ~ThreadCurlHandles()
    {
        if (easy)
            curl_easy_cleanup(easy);
        if (multi)
            curl_multi_cleanup(multi);
    }

    CURL *Easy()
    {
        if (!easy)
            easy = curl_easy_init();
        else
            curl_easy_reset(easy);
        return easy;
    }

    CURLM *Multi()
    {
        if (!multi)
            multi = curl_multi_init();
        return multi;
    }
};

ThreadCurlHandles &GetThreadHandles()
{
    thread_local ThreadCurlHandles handles;
    return handles;
}

bool IsAcceptableFinishReason(const nlohmann::json &finish)
{
    if (finish.is_null())
        return true;
    if (!finish.is_string())
        return false;
    std::string reason = finish.get<std::string>();
    std::transform(reason.begin(), reason.end(), reason.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return reason == "stop" || reason == "end_turn";
}
} // namespace

namespace ChatCompletions
{
namespace detail
{
std::optional<std::string> ParseContent(const std::string &response_body)
{
    try
    {
        const auto outer = nlohmann::json::parse(response_body);
        const auto &choice = outer.at("choices").at(0);
        const auto finish = choice.find("finish_reason");
        // Missing or null reasons remain compatible with older endpoints and
        // OpenAI-compatible proxies (Gemini/Anthropic/vLLM). An explicit
        // incomplete/filtered/tool result must never become committed text.
        if (finish != choice.end() && !IsAcceptableFinishReason(*finish))
            return std::nullopt;
        return choice.at("message").at("content").get<std::string>();
    }
    catch (const std::exception &)
    {
        return std::nullopt;
    }
}
} // namespace detail

std::optional<std::string> FetchContent(const std::string &endpoint, const std::string &token,
                                        const std::string &payload, long timeout_ms,
                                        const std::function<bool()> &cancelled, Failure *failure,
                                        long connect_timeout_ms)
{
    if (failure)
        *failure = Failure::Other;
    if (cancelled && cancelled())
        return std::nullopt;
    const auto authorization = BearerAuthHeader::ForToken(token);
    if (!token.empty() && !authorization)
        return std::nullopt;

    auto &handles = GetThreadHandles();
    CURL *curl = handles.Easy();
    if (!curl)
        return std::nullopt;

    // Deliberately exclude the API token and the request body from logs.
    ResponseBuffer response;
    curl_slist *raw_headers = nullptr;
    raw_headers = curl_slist_append(raw_headers, "Content-Type: application/json; charset=utf-8");
    if (authorization)
        raw_headers = curl_slist_append(raw_headers, authorization->c_str());
    const std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(raw_headers, curl_slist_free_all);

    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    if (OpenAiCompatibleUrl::IsLoopbackUrl(endpoint))
        curl_easy_setopt(curl, CURLOPT_PROXY, "");
    else
        NetworkProxy::ApplyToCurl(curl);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload.size()));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteResponse);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, std::clamp(connect_timeout_ms, 200L, 30000L));
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (cancelled)
    {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &cancelled);
        curl_easy_setopt(
            curl, CURLOPT_XFERINFOFUNCTION, +[](void *context, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
                return (*static_cast<const std::function<bool()> *>(context))() ? 1 : 0;
            });
    }

    CURLcode performed = CURLE_FAILED_INIT;
    if (!cancelled)
        performed = curl_easy_perform(curl);
    else
    {
        // A progress callback alone can sleep for a second on an idle socket.
        // Drive cancellable requests in small waits so a new sentence starts promptly.
        // Reusing the thread-local CURLM* preserves the TCP/TLS connection pool across calls.
        CURLM *multi = handles.Multi();
        if (multi)
        {
            if (curl_multi_add_handle(multi, curl) == CURLM_OK)
            {
                int running = 0;
                CURLMcode status = CURLM_OK;
                do
                {
                    if (cancelled())
                    {
                        performed = CURLE_ABORTED_BY_CALLBACK;
                        break;
                    }
                    status = curl_multi_perform(multi, &running);
                    if (status != CURLM_OK || !running)
                        break;
                    status = curl_multi_poll(multi, nullptr, 0, 25, nullptr);
                } while (status == CURLM_OK);
                if (performed != CURLE_ABORTED_BY_CALLBACK && status == CURLM_OK)
                {
                    int remaining = 0;
                    while (auto *message = curl_multi_info_read(multi, &remaining))
                        if (message->msg == CURLMSG_DONE && message->easy_handle == curl)
                            performed = message->data.result;
                }
                curl_multi_remove_handle(multi, curl);
            }
        }
    }
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    // Clear pointers to stack-local headers/buffers while preserving live TCP/TLS connections.
    curl_easy_reset(curl);
    if (failure && performed == CURLE_OPERATION_TIMEDOUT)
        *failure = Failure::TimedOut;
    if (failure && (performed == CURLE_COULDNT_RESOLVE_HOST || performed == CURLE_COULDNT_RESOLVE_PROXY ||
                    performed == CURLE_COULDNT_CONNECT))
        *failure = Failure::Offline;
    if (performed != CURLE_OK || response.overflow || status < 200 || status >= 300)
        return std::nullopt;

    return detail::ParseContent(response.text);
}
} // namespace ChatCompletions
