#include "core/translator.h"

#include "core/openai_url.h"
#include "core/prompt_presets.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <memory>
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

} // namespace

SentenceTranslator::SentenceTranslator(const CetDictionary *cet_dict, HttpTransport transport)
    : cet_dict_(cet_dict), transport_(transport ? std::move(transport) : HttpTransport(&DefaultCurlTransport)) {}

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

void SentenceTranslator::Stop() {
    {
        std::lock_guard lock(mutex_);
        running_ = false;
        has_job_ = false;
        pending_job_ = {};
        active_ticket_.fetch_add(1, std::memory_order_acq_rel);
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard lock(mutex_);
    cache_.clear();
    cache_bytes_ = 0;
}

void SentenceTranslator::UpdateConfig(Config config) {
    bool invalidated = false;
    {
        std::lock_guard lock(mutex_);
        if (ConfigChangedCacheScope(config_, config)) {
            cache_.clear();
            cache_bytes_ = 0;
            has_job_ = false;
            pending_job_ = {};
            config_generation_.fetch_add(1, std::memory_order_acq_rel);
            invalidated = true;
        }
        config_ = std::move(config);
    }
    if (invalidated) {
        cv_.notify_all();
    }
}

void SentenceTranslator::SetCetDictionary(const CetDictionary *cet_dict) {
    std::lock_guard lock(mutex_);
    if (cet_dict_ != cet_dict) {
        cet_dict_ = cet_dict;
        for (auto &entry : cache_) {
            cache_bytes_ -= entry.Bytes();
            std::vector<CetEntry>{}.swap(entry.vocabulary);
            cache_bytes_ += entry.Bytes();
        }
    }
}

void SentenceTranslator::Cancel(std::uint64_t revision) {
    {
        std::lock_guard lock(mutex_);
        if (revision != 0 && revision != active_revision_) {
            return;
        }
        has_job_ = false;
        pending_job_ = {};
        in_flight_callback_ = {};
        active_revision_ = 0;
        active_ticket_.fetch_add(1, std::memory_order_acq_rel);
    }
    cv_.notify_all();
}

void SentenceTranslator::Request(std::uint64_t revision, std::string source, bool immediate, bool retry,
                                 ResultCallback on_result) {
    ResultCallback immediate_cb;
    TranslationResult immediate_result;
    bool deliver_immediately = false;

    {
        std::lock_guard lock(mutex_);
        const auto cur_gen = config_generation_.load(std::memory_order_acquire);
        if (running_ && in_flight_active_ && in_flight_revision_ == revision && in_flight_generation_ == cur_gen &&
            in_flight_ticket_ == active_ticket_.load(std::memory_order_acquire) && in_flight_source_ == source) {
            in_flight_callback_ = std::move(on_result);
            return;
        }
        active_revision_ = revision;
        const auto ticket = active_ticket_.fetch_add(1, std::memory_order_acq_rel) + 1;

        if (source.empty() || source.size() > SentenceState::kMaxTranslationBytes) {
            has_job_ = false;
            pending_job_ = {};
            cv_.notify_all();
            return;
        }

        if (!IsUsableApiConfig(config_)) {
            has_job_ = false;
            pending_job_ = {};
            immediate_result.revision = revision;
            immediate_result.source = std::move(source);
            immediate_result.phase = TranslationPhase::Unconfigured;
            immediate_cb = std::move(on_result);
            deliver_immediately = true;
        } else {
            if (!retry) {
                const auto hit = std::find_if(cache_.begin(), cache_.end(),
                                              [&](const CachedEntry &entry) { return entry.source == source; });
                if (hit != cache_.end()) {
                    immediate_result.revision = revision;
                    immediate_result.source = source;
                    immediate_result.phase = TranslationPhase::Ready;
                    immediate_result.translation = hit->translation;
                    if (config_.sentence_vocabulary) {
                        immediate_result.vocabulary = hit->vocabulary.empty() && cet_dict_ && cet_dict_->IsLoaded()
                                                          ? cet_dict_->Select(hit->translation, 5)
                                                          : hit->vocabulary;
                    }
                    immediate_result.cache_hit = true;
                    // Move hit to LRU back
                    CachedEntry promoted = std::move(*hit);
                    cache_.erase(hit);
                    cache_.push_back(std::move(promoted));

                    has_job_ = false;
                    pending_job_ = {};
                    immediate_cb = std::move(on_result);
                    deliver_immediately = true;
                }
            }

            if (!deliver_immediately && running_) {
                const int delay_ms = immediate ? 0 : std::clamp(config_.debounce_ms, 0, 2000);
                pending_job_ = PendingJob{
                    revision,
                    ticket,
                    cur_gen,
                    std::move(source),
                    std::move(on_result),
                    std::chrono::steady_clock::now() + std::chrono::milliseconds(delay_ms),
                };
                has_job_ = true;
            }
        }
    }

    cv_.notify_all();
    if (deliver_immediately && immediate_cb) {
        immediate_cb(std::move(immediate_result));
    }
}

bool SentenceTranslator::IsOpenAiReasoningRequest(std::string_view provider, std::string_view model) {
    if (ToLower(provider) != "openai") {
        return false;
    }
    const std::string lower = ToLower(model);
    const auto has_family = [&](std::string_view family) {
        return lower == family || (lower.size() > family.size() && lower.compare(0, family.size(), family) == 0 &&
                                   (lower[family.size()] == '-' || lower[family.size()] == '.'));
    };
    if (has_family("gpt-5") || has_family("gpt-6")) {
        return true;
    }
    return lower.size() >= 2 && lower[0] == 'o' && lower[1] >= '1' && lower[1] <= '9' &&
           (lower.size() == 2 || lower[2] == '-');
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
    body[is_openai ? "max_completion_tokens" : "max_tokens"] = 2048;

    if (IsOpenAiReasoningRequest(config.provider, config.model)) {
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
            if (!reason.empty() && reason != "stop") {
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
    if (!openai_url::IsHttpOrHttpsUrl(endpoint)) {
        return {std::nullopt};
    }

    CURL *curl = curl_easy_init();
    if (curl == nullptr) {
        return {std::nullopt};
    }

    struct curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, "Accept: application/json");
    std::string auth_header;
    if (!token.empty()) {
        auth_header = "Authorization: Bearer " + token;
        headers = curl_slist_append(headers, auth_header.c_str());
    }

    std::string response_body;
    CurlWriteContext write_ctx{&response_body, kMaxResponseBytes, false};

    const long connect_ms = std::clamp(config.connect_timeout_ms, 200, 30000);
    const long total_ms = std::clamp(config.request_timeout_ms, 1000, 120000);

    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body_json.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body_json.size()));
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, connect_ms);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, total_ms);
    curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(kMaxResponseBytes));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &write_ctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, CurlProgressCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::function<bool()> *>(&is_cancelled));
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "ArongStudyIME-Omarchy/1.0");

    if (config.proxy_mode == "none") {
        curl_easy_setopt(curl, CURLOPT_PROXY, "");
    } else if (config.proxy_mode == "custom" && !config.proxy_server.empty()) {
        curl_easy_setopt(curl, CURLOPT_PROXY, config.proxy_server.c_str());
    }

    CURLcode rc = CURLE_FAILED_INIT;
    // Bound the wait on an idle socket so cancellation frees the worker promptly.
    thread_local std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi(curl_multi_init(), curl_multi_cleanup);
    if (multi && curl_multi_add_handle(multi.get(), curl) == CURLM_OK) {
        int running = 0;
        while ((!is_cancelled || !is_cancelled()) && curl_multi_perform(multi.get(), &running) == CURLM_OK) {
            if (!running) {
                int pending = 0;
                while (auto *message = curl_multi_info_read(multi.get(), &pending)) {
                    if (message->msg == CURLMSG_DONE && message->easy_handle == curl) {
                        rc = message->data.result;
                    }
                }
                break;
            }
            if (curl_multi_poll(multi.get(), nullptr, 0, 25, nullptr) != CURLM_OK) {
                break;
            }
        }
        curl_multi_remove_handle(multi.get(), curl);
    }
    long http_code = 0;
    if (rc == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    }

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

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

std::size_t SentenceTranslator::CachedEntry::Bytes() const noexcept {
    std::size_t bytes =
        sizeof(*this) + source.capacity() + translation.capacity() + vocabulary.capacity() * sizeof(CetEntry);
    for (const auto &word : vocabulary) {
        bytes += word.word.capacity() + word.level.capacity() + word.phonetic.capacity() + word.pos.capacity() +
                 word.gloss.capacity();
    }
    return bytes;
}

void SentenceTranslator::PutCacheLocked(const std::string &source, const std::string &translation,
                                        const std::vector<CetEntry> &vocabulary) {
    CachedEntry entry{source, translation, vocabulary};
    const std::size_t bytes = entry.Bytes();
    if (bytes > kMaxCacheBytes) {
        return;
    }
    const auto existing =
        std::find_if(cache_.begin(), cache_.end(), [&](const CachedEntry &entry) { return entry.source == source; });
    if (existing != cache_.end()) {
        cache_bytes_ -= existing->Bytes();
        cache_.erase(existing);
    }
    while (!cache_.empty() && (cache_.size() >= kMaxCacheEntries || cache_bytes_ + bytes > kMaxCacheBytes)) {
        cache_bytes_ -= cache_.front().Bytes();
        cache_.pop_front();
    }
    cache_.push_back(std::move(entry));
    cache_bytes_ += bytes;
}

void SentenceTranslator::WorkerLoop() {
    for (;;) {
        PendingJob job;
        Config cfg_snapshot;
        const CetDictionary *cet_snapshot = nullptr;

        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [this] { return !running_ || has_job_; });
            if (!running_) {
                return;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now < pending_job_.ready_at) {
                cv_.wait_until(lock, pending_job_.ready_at);
                continue;
            }
            job = std::move(pending_job_);
            has_job_ = false;
            cfg_snapshot = config_;
            cet_snapshot = cet_dict_;
            if (active_ticket_.load(std::memory_order_acquire) != job.ticket ||
                config_generation_.load(std::memory_order_acquire) != job.generation) {
                continue;
            }
            in_flight_active_ = true;
            in_flight_revision_ = job.revision;
            in_flight_ticket_ = job.ticket;
            in_flight_generation_ = job.generation;
            in_flight_source_ = job.source;
            in_flight_callback_ = std::move(job.callback);
        }

        const auto started = std::chrono::steady_clock::now();
        TranslationResult result;
        result.revision = job.revision;
        result.source = job.source;

        try {
            const std::string endpoint = openai_url::ChatCompletionsEndpoint(cfg_snapshot.endpoint);
            const std::string token = ResolveApiKey(cfg_snapshot);
            const std::string payload = BuildRequestBody(cfg_snapshot, job.source).dump();
            const auto response =
                transport_(endpoint, token, payload, cfg_snapshot, [this, ticket = job.ticket, gen = job.generation] {
                    return active_ticket_.load(std::memory_order_acquire) != ticket ||
                           config_generation_.load(std::memory_order_acquire) != gen;
                });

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
            in_flight_active_ = false;
            in_flight_source_.clear();
            delivery_cb = std::move(in_flight_callback_);
            if (running_ && active_ticket_.load(std::memory_order_acquire) == job.ticket &&
                config_generation_.load(std::memory_order_acquire) == job.generation) {
                if (result.phase == TranslationPhase::Ready) {
                    PutCacheLocked(result.source, result.translation, result.vocabulary);
                }
                should_deliver = true;
            }
        }

        if (should_deliver && delivery_cb) {
            delivery_cb(std::move(result));
        }
    }
}

} // namespace arong_study
