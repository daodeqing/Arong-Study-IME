#include "core/translator.h"

#include "core/openai_url.h"
#include "core/prompt_presets.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <memory>
#include <mutex>
#include <utility>

#include <curl/curl.h>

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

struct CurlWriteContext {
    std::string *buffer = nullptr;
    std::size_t max_bytes = SentenceTranslator::kMaxResponseBytes;
    bool overflow = false;
};

std::size_t CurlWriteCallback(char *ptr, std::size_t size, std::size_t nmemb, void *userdata) {
    auto *ctx = static_cast<CurlWriteContext *>(userdata);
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

int CurlProgressCallback(void *clientp, curl_off_t /*dltotal*/, curl_off_t /*dlnow*/, curl_off_t /*ultotal*/,
                         curl_off_t /*ulnow*/) {
    const auto *cancelled = static_cast<const std::function<bool()> *>(clientp);
    if (cancelled != nullptr && *cancelled && (*cancelled)()) {
        return 1; // Non-zero aborts curl immediately (CURLE_ABORTED_BY_CALLBACK).
    }
    return 0;
}

std::string StripMarkdownFence(std::string_view text) {
    std::string trimmed = Trim(text);
    if (trimmed.rfind("```", 0) != 0) {
        return trimmed;
    }
    const std::size_t first_nl = trimmed.find('\n');
    if (first_nl == std::string::npos) {
        return trimmed;
    }
    std::string inner = trimmed.substr(first_nl + 1);
    const std::size_t closing = inner.rfind("```");
    if (closing != std::string::npos) {
        inner.resize(closing);
    }
    return Trim(inner);
}

bool ConfigChangedCacheScope(const Config &a, const Config &b) {
    return a.provider != b.provider || a.endpoint != b.endpoint || a.token != b.token || a.proxy_mode != b.proxy_mode ||
           a.proxy_server != b.proxy_server || a.model != b.model || a.prompt_id != b.prompt_id ||
           a.prompt_custom_1 != b.prompt_custom_1 || a.prompt_custom_2 != b.prompt_custom_2 ||
           a.prompt_custom_3 != b.prompt_custom_3;
}

struct ThreadCurlHandles {
    CURL *easy = nullptr;
    CURLM *multi = nullptr;

    ~ThreadCurlHandles() {
        if (easy != nullptr) {
            curl_easy_cleanup(easy);
        }
        if (multi != nullptr) {
            curl_multi_cleanup(multi);
        }
    }

    CURL *Easy() {
        if (easy == nullptr) {
            easy = curl_easy_init();
        } else {
            curl_easy_reset(easy);
        }
        return easy;
    }

    CURLM *Multi() {
        if (multi == nullptr) {
            multi = curl_multi_init();
        }
        return multi;
    }
};

ThreadCurlHandles &GetThreadCurlHandles() {
    thread_local ThreadCurlHandles handles;
    return handles;
}

void EnsureTranslatorCurlGlobalInit() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

HttpResponse ExecuteCurlTransport(const std::string &endpoint, const std::string &token, const std::string &body_json,
                                  const Config &config, const std::function<bool()> &is_cancelled,
                                  void **active_multi_slot, std::mutex *wake_mutex) {
    if (openai_url::HasControlChars(endpoint) || openai_url::HasControlChars(token) ||
        !openai_url::IsAllowedEndpointUrl(endpoint)) {
        return {std::nullopt};
    }

    EnsureTranslatorCurlGlobalInit();

    auto &handles = GetThreadCurlHandles();
    CURL *curl = handles.Easy();
    if (curl == nullptr) {
        return {std::nullopt};
    }

    struct curl_slist *raw_headers = nullptr;
    raw_headers = curl_slist_append(raw_headers, "Content-Type: application/json");
    raw_headers = curl_slist_append(raw_headers, "Accept: application/json");
    std::string auth_header;
    if (!token.empty()) {
        auth_header = "Authorization: Bearer " + token;
        raw_headers = curl_slist_append(raw_headers, auth_header.c_str());
    }
    const std::unique_ptr<struct curl_slist, decltype(&curl_slist_free_all)> headers(raw_headers, curl_slist_free_all);

    std::string response_body;
    response_body.reserve(1024);
    CurlWriteContext write_ctx{&response_body, SentenceTranslator::kMaxResponseBytes, false};

    const long connect_ms = std::clamp(config.connect_timeout_ms, 200, 30000);
    const long total_ms = std::clamp(config.request_timeout_ms, 1000, 120000);

    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body_json.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body_json.size()));
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
    curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(curl, CURLOPT_DNS_CACHE_TIMEOUT, 300L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, connect_ms);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, total_ms);
    curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(SentenceTranslator::kMaxResponseBytes));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &write_ctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, CurlProgressCallback);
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

    CURLcode rc = CURLE_FAILED_INIT;
    // Reuse thread-local CURL* & CURLM* to keep TCP/TLS/HTTP2 connections warm across requests.
    CURLM *multi = handles.Multi();
    if (multi != nullptr && curl_multi_add_handle(multi, curl) == CURLM_OK) {
        const int poll_timeout_ms = (active_multi_slot != nullptr && wake_mutex != nullptr) ? 1000 : 25;
        if (active_multi_slot != nullptr && wake_mutex != nullptr) {
            std::lock_guard wake_lock(*wake_mutex);
            *active_multi_slot = multi;
        }
        int running = 0;
        while ((!is_cancelled || !is_cancelled()) && curl_multi_perform(multi, &running) == CURLM_OK) {
            if (!running) {
                int pending = 0;
                while (auto *message = curl_multi_info_read(multi, &pending)) {
                    if (message->msg == CURLMSG_DONE && message->easy_handle == curl) {
                        rc = message->data.result;
                    }
                }
                break;
            }
            if (curl_multi_poll(multi, nullptr, 0, poll_timeout_ms, nullptr) != CURLM_OK) {
                break;
            }
        }
        if (active_multi_slot != nullptr && wake_mutex != nullptr) {
            std::lock_guard wake_lock(*wake_mutex);
            *active_multi_slot = nullptr;
        }
        curl_multi_remove_handle(multi, curl);
    }
    long http_code = 0;
    if (rc == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    }
    curl_easy_reset(curl);

    if (rc == CURLE_OPERATION_TIMEDOUT) {
        return {std::nullopt, TranslationPhase::TimedOut};
    }
    if (rc == CURLE_COULDNT_RESOLVE_HOST || rc == CURLE_COULDNT_RESOLVE_PROXY || rc == CURLE_COULDNT_CONNECT) {
        return {std::nullopt, TranslationPhase::Offline};
    }
    if (rc != CURLE_OK || write_ctx.overflow || http_code < 200 || http_code >= 300) {
        return {std::nullopt};
    }
    return {std::move(response_body)};
}

} // namespace

SentenceTranslator::SentenceTranslator(const CetDictionary *cet_dict, HttpTransport transport)
    : cet_dict_(cet_dict != nullptr ? std::shared_ptr<const CetDictionary>(cet_dict, [](const CetDictionary *) {})
                                    : nullptr),
      uses_default_transport_(!static_cast<bool>(transport)),
      transport_(uses_default_transport_ ? HttpTransport(&DefaultCurlTransport) : std::move(transport)) {}

SentenceTranslator::~SentenceTranslator() {
    Stop();
}

void SentenceTranslator::Start() {
    std::lock_guard lock(mutex_);
    if (running_) {
        return;
    }
    running_ = true;
    worker_ = std::thread(&SentenceTranslator::WorkerLoop, this);
}

void SentenceTranslator::WakeActiveCurl() noexcept {
    std::lock_guard wake_lock(wake_mutex_);
    if (active_curl_multi_ != nullptr) {
        curl_multi_wakeup(static_cast<CURLM *>(active_curl_multi_));
    }
}

void SentenceTranslator::Stop() {
    {
        std::lock_guard lock(mutex_);
        running_ = false;
        has_job_ = false;
        pending_job_ = {};
        has_speculative_ = false;
        speculative_job_ = {};
        active_ticket_.fetch_add(1, std::memory_order_acq_rel);
    }
    WakeActiveCurl();
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard lock(mutex_);
    cache_.clear();
    cache_bytes_ = 0;
    consecutive_offline_failures_ = 0;
    breaker_open_until_ = {};
}

void SentenceTranslator::UpdateConfig(Config config) {
    bool invalidated = false;
    {
        std::lock_guard lock(mutex_);
        const bool api_or_net_changed = ConfigChangedCacheScope(config_, config) ||
                                        config_.connect_timeout_ms != config.connect_timeout_ms ||
                                        config_.request_timeout_ms != config.request_timeout_ms;
        if (ConfigChangedCacheScope(config_, config)) {
            cache_.clear();
            cache_bytes_ = 0;
            has_job_ = false;
            pending_job_ = {};
            has_speculative_ = false;
            speculative_job_ = {};
            config_generation_.fetch_add(1, std::memory_order_acq_rel);
            active_ticket_.fetch_add(1, std::memory_order_acq_rel);
            invalidated = true;
        } else if (config_.sentence_vocabulary != config.sentence_vocabulary) {
            for (auto &entry : cache_) {
                cache_bytes_ -= entry.Bytes();
                std::vector<CetEntry>{}.swap(entry.vocabulary);
                cache_bytes_ += entry.Bytes();
            }
        }
        if (api_or_net_changed) {
            consecutive_offline_failures_ = 0;
            breaker_open_until_ = {};
        }
        config_ = std::move(config);
    }
    if (invalidated) {
        WakeActiveCurl();
        cv_.notify_all();
    }
}

void SentenceTranslator::SetCetDictionary(const CetDictionary *cet_dict) {
    SetCetDictionary(cet_dict != nullptr ? std::shared_ptr<const CetDictionary>(cet_dict, [](const CetDictionary *) {})
                                         : nullptr);
}

void SentenceTranslator::SetCetDictionary(std::shared_ptr<const CetDictionary> cet_dict) {
    std::lock_guard lock(mutex_);
    cet_dict_ = std::move(cet_dict);
    for (auto &entry : cache_) {
        cache_bytes_ -= entry.Bytes();
        std::vector<CetEntry>{}.swap(entry.vocabulary);
        cache_bytes_ += entry.Bytes();
    }
}

void SentenceTranslator::SetOfflineCooldownForTesting(std::chrono::milliseconds cooldown) {
    std::lock_guard lock(mutex_);
    offline_cooldown_ = std::clamp(cooldown, std::chrono::milliseconds(50), std::chrono::milliseconds(600000));
}

bool SentenceTranslator::IsCircuitBreakerOpen() const {
    std::lock_guard lock(mutex_);
    return breaker_open_until_ > std::chrono::steady_clock::now();
}

void SentenceTranslator::Cancel(std::uint64_t revision) {
    {
        std::lock_guard lock(mutex_);
        if (revision != 0 && revision != active_revision_) {
            return;
        }
        has_job_ = false;
        pending_job_ = {};
        has_speculative_ = false;
        speculative_job_ = {};
        in_flight_callback_ = {};
        active_revision_ = 0;
        active_ticket_.fetch_add(1, std::memory_order_acq_rel);
    }
    WakeActiveCurl();
    cv_.notify_all();
}

void SentenceTranslator::CancelSpeculative() {
    bool wake = false;
    {
        std::lock_guard lock(mutex_);
        has_speculative_ = false;
        speculative_job_ = {};
        if (in_flight_active_ && in_flight_is_speculative_) {
            active_ticket_.fetch_add(1, std::memory_order_acq_rel);
            wake = true;
        }
    }
    if (wake) {
        WakeActiveCurl();
    }
    cv_.notify_all();
}

void SentenceTranslator::Request(std::uint64_t revision, std::string source, bool immediate, bool retry,
                                 ResultCallback on_result) {
    ResultCallback immediate_cb;
    TranslationResult immediate_result;
    bool deliver_immediately = false;
    bool wake_curl = false;

    {
        std::lock_guard lock(mutex_);
        const auto cur_gen = config_generation_.load(std::memory_order_acquire);
        const std::string norm_key = SentenceState::NormalizeCacheKey(source);

        if (running_ && !retry && in_flight_active_ && !in_flight_is_speculative_ && in_flight_revision_ == revision &&
            in_flight_generation_ == cur_gen && in_flight_ticket_ == active_ticket_.load(std::memory_order_acquire) &&
            in_flight_source_ == source) {
            in_flight_callback_ = std::move(on_result);
            return;
        }
        if (running_ && retry && in_flight_active_ && !in_flight_is_speculative_ && in_flight_revision_ == revision &&
            in_flight_generation_ == cur_gen && in_flight_ticket_ == active_ticket_.load(std::memory_order_acquire) &&
            in_flight_source_ == source) {
            in_flight_callback_ = std::move(on_result);
            return;
        }

        has_speculative_ = false;
        speculative_job_ = {};
        active_revision_ = revision;

        if (source.empty() || source.size() > SentenceState::kMaxTranslationBytes) {
            has_job_ = false;
            pending_job_ = {};
            active_ticket_.fetch_add(1, std::memory_order_acq_rel);
            wake_curl = in_flight_active_;
            if (wake_curl) {
                WakeActiveCurl();
            }
            cv_.notify_all();
            return;
        }

        if (!IsUsableApiConfig(config_)) {
            has_job_ = false;
            pending_job_ = {};
            active_ticket_.fetch_add(1, std::memory_order_acq_rel);
            wake_curl = in_flight_active_;
            immediate_result.revision = revision;
            immediate_result.source = std::move(source);
            immediate_result.phase = TranslationPhase::Unconfigured;
            immediate_cb = std::move(on_result);
            deliver_immediately = true;
        } else {
            if (!retry && !norm_key.empty()) {
                const auto hit = std::find_if(cache_.begin(), cache_.end(),
                                              [&](const CachedEntry &entry) { return entry.norm_key == norm_key; });
                if (hit != cache_.end()) {
                    active_ticket_.fetch_add(1, std::memory_order_acq_rel);
                    wake_curl = in_flight_active_;
                    immediate_result.revision = revision;
                    immediate_result.source = std::move(source);
                    immediate_result.phase = TranslationPhase::Ready;
                    immediate_result.translation = hit->translation;
                    if (config_.sentence_vocabulary) {
                        if (hit->vocabulary.empty() && cet_dict_ != nullptr && cet_dict_->IsLoaded()) {
                            cache_bytes_ -= hit->Bytes();
                            hit->vocabulary = cet_dict_->Select(hit->translation, 5);
                            cache_bytes_ += hit->Bytes();
                        }
                        immediate_result.vocabulary = hit->vocabulary;
                    }
                    immediate_result.cache_hit = true;
                    CachedEntry promoted = std::move(*hit);
                    cache_.erase(hit);
                    cache_.push_back(std::move(promoted));
                    EvictCacheToBudgetLocked();

                    has_job_ = false;
                    pending_job_ = {};
                    immediate_cb = std::move(on_result);
                    deliver_immediately = true;
                }
            }

            if (!deliver_immediately) {
                const auto now = std::chrono::steady_clock::now();
                if (!immediate && !retry &&
                    SentenceState::CountHanCodepoints(source) < SentenceState::kMinAutoPreviewHanChars) {
                    has_job_ = false;
                    pending_job_ = {};
                    active_ticket_.fetch_add(1, std::memory_order_acq_rel);
                    wake_curl = in_flight_active_;
                    immediate_result.revision = revision;
                    immediate_result.source = std::move(source);
                    immediate_result.phase = TranslationPhase::Idle;
                    immediate_cb = std::move(on_result);
                    deliver_immediately = true;
                } else if (!immediate && !retry && breaker_open_until_ > now) {
                    has_job_ = false;
                    pending_job_ = {};
                    active_ticket_.fetch_add(1, std::memory_order_acq_rel);
                    wake_curl = in_flight_active_;
                    immediate_result.revision = revision;
                    immediate_result.source = std::move(source);
                    immediate_result.phase = TranslationPhase::Offline;
                    immediate_cb = std::move(on_result);
                    deliver_immediately = true;
                } else if (running_) {
                    if (!retry && !norm_key.empty() && in_flight_active_ && in_flight_is_speculative_ &&
                        in_flight_norm_key_ == norm_key && in_flight_generation_ == cur_gen) {
                        // Promote matching in-flight speculative request in-place with zero duplicate HTTP call.
                        in_flight_is_speculative_ = false;
                        in_flight_revision_ = revision;
                        in_flight_source_ = std::move(source);
                        in_flight_callback_ = std::move(on_result);
                        has_job_ = false;
                        pending_job_ = {};
                    } else {
                        const auto ticket = active_ticket_.fetch_add(1, std::memory_order_acq_rel) + 1;
                        wake_curl = in_flight_active_;
                        const int delay_ms = immediate ? 0 : std::clamp(config_.debounce_ms, 0, 2000);
                        pending_job_ = PendingJob{
                            revision,
                            ticket,
                            cur_gen,
                            std::move(source),
                            norm_key,
                            std::move(on_result),
                            now + std::chrono::milliseconds(delay_ms),
                        };
                        has_job_ = true;
                    }
                }
            }
        }
    }

    if (wake_curl) {
        WakeActiveCurl();
    }
    cv_.notify_all();
    if (deliver_immediately && immediate_cb) {
        immediate_cb(std::move(immediate_result));
    }
}

void SentenceTranslator::RequestSpeculative(std::string source, std::chrono::milliseconds delay) {
    if (source.empty() || source.size() > SentenceState::kMaxTranslationBytes ||
        SentenceState::CountHanCodepoints(source) < SentenceState::kMinAutoPreviewHanChars) {
        return;
    }

    bool wake = false;
    {
        std::lock_guard lock(mutex_);
        const auto now = std::chrono::steady_clock::now();
        if (!running_ || !IsUsableApiConfig(config_) || breaker_open_until_ > now) {
            return;
        }
        if (has_job_ || (in_flight_active_ && !in_flight_is_speculative_)) {
            return;
        }
        std::string norm_key = SentenceState::NormalizeCacheKey(source);
        if (norm_key.empty()) {
            return;
        }
        if (std::any_of(cache_.begin(), cache_.end(),
                        [&](const CachedEntry &entry) { return entry.norm_key == norm_key; })) {
            return;
        }
        if (in_flight_active_ && in_flight_is_speculative_ && in_flight_norm_key_ == norm_key) {
            return;
        }
        if (in_flight_active_ && in_flight_is_speculative_) {
            active_ticket_.fetch_add(1, std::memory_order_acq_rel);
            wake = true;
        }
        const auto clamped = std::clamp(delay, std::chrono::milliseconds(0), std::chrono::milliseconds(2000));
        speculative_job_ = SpeculativeJob{
            config_generation_.load(std::memory_order_acquire),
            std::move(source),
            std::move(norm_key),
            now + clamped,
        };
        has_speculative_ = true;
    }
    if (wake) {
        WakeActiveCurl();
    }
    cv_.notify_all();
}

bool SentenceTranslator::IsOpenAiReasoningRequest(std::string_view provider, std::string_view model) {
    return openai_url::IsOpenAiReasoningRequest(provider, model);
}

nlohmann::json SentenceTranslator::BuildRequestBody(const Config &config, std::string_view source) {
    const std::string prompt = prompts::ResolvePrompt(config);
    nlohmann::json body = {
        {"model", config.model},
        {"stream", false},
        {"messages",
         {
             {{"role", "system"}, {"content", prompt}},
             {{"role", "user"}, {"content", std::string(source)}},
         }},
    };

    const bool is_openai = ToLower(config.provider) == "openai";
    const bool is_reasoning = IsOpenAiReasoningRequest(config.provider, config.model);
    const int src_cp = static_cast<int>(SentenceState::CountUtf8Codepoints(source));
    // Bound max output tokens proportionally to source length to cap KV reservation and runaway completions.
    const int token_budget =
        is_reasoning ? std::clamp(src_cp * 8 + 512, 512, 1536) : std::clamp(src_cp * 6 + 128, 256, 1024);
    body[is_openai ? "max_completion_tokens" : "max_tokens"] = token_budget;

    if (is_reasoning) {
        body["reasoning_effort"] = "low";
    } else {
        body["temperature"] = 0.0;
    }

    const std::string model_lower = ToLower(config.model);
    if (ToLower(config.provider) == "deepseek" || model_lower.find("deepseek-") != std::string::npos) {
        body["thinking"] = {{"type", "disabled"}};
    }
    return body;
}

std::string SentenceTranslator::ExtractAssistantContent(std::string_view response_json) {
    try {
        const auto parsed = nlohmann::json::parse(response_json.begin(), response_json.end());
        if (!parsed.is_object() || !parsed.contains("choices") || !parsed["choices"].is_array() ||
            parsed["choices"].empty()) {
            return {};
        }
        const auto &choice = parsed["choices"][0];
        if (!choice.is_object()) {
            return {};
        }
        if (choice.contains("finish_reason") && choice["finish_reason"].is_string()) {
            const std::string reason = ToLower(choice["finish_reason"].get<std::string>());
            if (!reason.empty() && reason != "stop" && reason != "end_turn") {
                return {};
            }
        }
        if (!choice.contains("message") || !choice["message"].is_object()) {
            return {};
        }
        const auto &message = choice["message"];
        if (!message.contains("content") || !message["content"].is_string()) {
            return {};
        }
        return message["content"].get<std::string>();
    } catch (...) {
        return {};
    }
}

std::string SentenceTranslator::ParseTranslationText(std::string_view content) {
    std::string candidate = StripMarkdownFence(content);
    if (!candidate.empty() && (candidate.front() == '{' || candidate.front() == '[')) {
        try {
            const auto j = nlohmann::json::parse(candidate);
            if (j.is_object()) {
                if (j.contains("translation") && j["translation"].is_string()) {
                    candidate = Trim(j["translation"].get<std::string>());
                } else if (j.contains("translations") && j["translations"].is_array() && !j["translations"].empty() &&
                           j["translations"][0].is_string()) {
                    candidate = Trim(j["translations"][0].get<std::string>());
                } else {
                    return {};
                }
            } else if (j.is_array() && !j.empty() && j[0].is_string()) {
                candidate = Trim(j[0].get<std::string>());
            } else {
                return {};
            }
        } catch (...) {
            return {};
        }
    }
    return SentenceState::IsValidEnglishTranslation(candidate) ? candidate : std::string{};
}

HttpResponse SentenceTranslator::DefaultCurlTransport(const std::string &endpoint, const std::string &token,
                                                      const std::string &body_json, const Config &config,
                                                      const std::function<bool()> &is_cancelled) {
    return ExecuteCurlTransport(endpoint, token, body_json, config, is_cancelled, nullptr, nullptr);
}

std::size_t SentenceTranslator::CachedEntry::Bytes() const noexcept {
    std::size_t bytes =
        sizeof(*this) + norm_key.capacity() + translation.capacity() + vocabulary.capacity() * sizeof(CetEntry);
    for (const auto &word : vocabulary) {
        bytes += word.word.capacity() + word.level.capacity() + word.phonetic.capacity() + word.pos.capacity() +
                 word.gloss.capacity();
    }
    return bytes;
}

void SentenceTranslator::EvictCacheToBudgetLocked() {
    while (!cache_.empty() && (cache_.size() > kMaxCacheEntries || cache_bytes_ > kMaxCacheBytes)) {
        cache_bytes_ -= cache_.front().Bytes();
        cache_.pop_front();
    }
}

void SentenceTranslator::PutCacheLocked(const std::string &norm_key, const std::string &translation,
                                        const std::vector<CetEntry> &vocabulary) {
    if (norm_key.empty()) {
        return;
    }
    CachedEntry entry{norm_key, translation, vocabulary};
    const std::size_t bytes = entry.Bytes();
    if (bytes > kMaxCacheBytes) {
        return;
    }
    const auto existing =
        std::find_if(cache_.begin(), cache_.end(), [&](const CachedEntry &item) { return item.norm_key == norm_key; });
    if (existing != cache_.end()) {
        cache_bytes_ -= existing->Bytes();
        cache_.erase(existing);
    }
    cache_.push_back(std::move(entry));
    cache_bytes_ += bytes;
    EvictCacheToBudgetLocked();
}

void SentenceTranslator::WorkerLoop() {
    for (;;) {
        PendingJob job;
        Config cfg_snapshot;
        std::shared_ptr<const CetDictionary> cet_snapshot;

        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [this] { return !running_ || has_job_ || has_speculative_; });
            if (!running_) {
                return;
            }
            const auto now = std::chrono::steady_clock::now();
            if (has_job_) {
                if (now < pending_job_.ready_at) {
                    cv_.wait_until(lock, pending_job_.ready_at);
                    continue;
                }
                job = std::move(pending_job_);
                has_job_ = false;
                has_speculative_ = false;
                speculative_job_ = {};
                cfg_snapshot = config_;
                cet_snapshot = cet_dict_;
                if (active_ticket_.load(std::memory_order_acquire) != job.ticket ||
                    config_generation_.load(std::memory_order_acquire) != job.generation) {
                    continue;
                }
                in_flight_active_ = true;
                in_flight_is_speculative_ = false;
                in_flight_revision_ = job.revision;
                in_flight_ticket_ = job.ticket;
                in_flight_generation_ = job.generation;
                in_flight_source_ = job.source;
                in_flight_norm_key_ = job.norm_key;
                in_flight_callback_ = std::move(job.callback);
            } else if (has_speculative_) {
                if (now < speculative_job_.ready_at) {
                    cv_.wait_until(lock, speculative_job_.ready_at);
                    continue;
                }
                SpeculativeJob spec = std::move(speculative_job_);
                has_speculative_ = false;
                cfg_snapshot = config_;
                cet_snapshot = cet_dict_;
                if (!IsUsableApiConfig(cfg_snapshot) || breaker_open_until_ > now ||
                    config_generation_.load(std::memory_order_acquire) != spec.generation || spec.norm_key.empty() ||
                    std::any_of(cache_.begin(), cache_.end(),
                                [&](const CachedEntry &item) { return item.norm_key == spec.norm_key; })) {
                    continue;
                }
                job.revision = 0;
                job.ticket = active_ticket_.fetch_add(1, std::memory_order_acq_rel) + 1;
                job.generation = spec.generation;
                job.source = std::move(spec.source);
                job.norm_key = std::move(spec.norm_key);
                in_flight_active_ = true;
                in_flight_is_speculative_ = true;
                in_flight_revision_ = 0;
                in_flight_ticket_ = job.ticket;
                in_flight_generation_ = job.generation;
                in_flight_source_ = job.source;
                in_flight_norm_key_ = job.norm_key;
                in_flight_callback_ = {};
            }
        }

        const auto started = std::chrono::steady_clock::now();
        TranslationResult result;
        result.revision = job.revision;
        result.source = job.source;

        try {
            const std::string endpoint = openai_url::ChatCompletionsEndpoint(cfg_snapshot.endpoint);
            const std::string token = ResolveApiKey(cfg_snapshot);
            const std::string payload = BuildRequestBody(cfg_snapshot, job.source).dump();
            const auto cancel_check = [this, ticket = job.ticket, gen = job.generation] {
                return active_ticket_.load(std::memory_order_acquire) != ticket ||
                       config_generation_.load(std::memory_order_acquire) != gen;
            };
            const auto response = uses_default_transport_
                                      ? ExecuteCurlTransport(endpoint, token, payload, cfg_snapshot, cancel_check,
                                                             &active_curl_multi_, &wake_mutex_)
                                      : transport_(endpoint, token, payload, cfg_snapshot, cancel_check);

            if (response.body) {
                const std::string content = ExtractAssistantContent(*response.body);
                const std::string translated = ParseTranslationText(content);
                if (!translated.empty()) {
                    result.phase = TranslationPhase::Ready;
                    result.translation = translated;
                    if (cfg_snapshot.sentence_vocabulary && cet_snapshot != nullptr && cet_snapshot->IsLoaded()) {
                        result.vocabulary = cet_snapshot->Select(result.translation, 5);
                    }
                } else {
                    result.phase = TranslationPhase::Failed;
                }
            } else {
                result.phase = response.failure;
            }
        } catch (...) {
            // Never log user input, secrets, or service payload; fail cleanly.
            result.phase = TranslationPhase::Failed;
        }

        result.elapsed_ms = static_cast<long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());

        bool should_deliver = false;
        ResultCallback delivery_cb;
        {
            std::lock_guard lock(mutex_);
            const bool promoted_to_primary = !in_flight_is_speculative_;
            result.revision = in_flight_revision_;
            result.source = in_flight_source_;
            in_flight_active_ = false;
            in_flight_is_speculative_ = false;
            in_flight_revision_ = 0;
            in_flight_source_.clear();
            in_flight_norm_key_.clear();
            delivery_cb = std::move(in_flight_callback_);
            if (running_ && active_ticket_.load(std::memory_order_acquire) == job.ticket &&
                config_generation_.load(std::memory_order_acquire) == job.generation) {
                if (result.phase == TranslationPhase::Ready) {
                    consecutive_offline_failures_ = 0;
                    breaker_open_until_ = {};
                    PutCacheLocked(job.norm_key, result.translation, result.vocabulary);
                } else if (result.phase == TranslationPhase::Offline) {
                    ++consecutive_offline_failures_;
                    if (consecutive_offline_failures_ >= kOfflineBreakerThreshold) {
                        breaker_open_until_ = std::chrono::steady_clock::now() + offline_cooldown_;
                    }
                } else {
                    consecutive_offline_failures_ = 0;
                    breaker_open_until_ = {};
                }
                should_deliver = promoted_to_primary;
            }
        }

        if (should_deliver && delivery_cb) {
            delivery_cb(std::move(result));
        }
    }
}

} // namespace arong_study
