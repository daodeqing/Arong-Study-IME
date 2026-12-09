#pragma once

#include "core/cet_dictionary.h"
#include "core/config.h"
#include "core/sentence_state.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace arong_study {

struct TranslationResult {
    std::uint64_t revision = 0;
    std::string source;
    TranslationPhase phase = TranslationPhase::Idle;
    std::string translation;
    std::vector<CetEntry> vocabulary;
    long elapsed_ms = 0;
    bool cache_hit = false;
};

struct HttpResponse {
    std::optional<std::string> body;
    TranslationPhase failure = TranslationPhase::Failed;

    HttpResponse(std::optional<std::string> content, TranslationPhase reason = TranslationPhase::Failed)
        : body(std::move(content)), failure(reason) {}
};

using HttpTransport =
    std::function<HttpResponse(const std::string &endpoint, const std::string &token, const std::string &body_json,
                               const Config &config, const std::function<bool()> &is_cancelled)>;

using ResultCallback = std::function<void(TranslationResult)>;

class SentenceTranslator {
public:
    static constexpr std::size_t kMaxCacheEntries = 128;
    static constexpr std::size_t kMaxCacheBytes = 256 * 1024;
    static constexpr std::size_t kMaxResponseBytes = 1024 * 1024;
    static constexpr int kOfflineBreakerThreshold = 2;
    static constexpr long kDefaultOfflineCooldownMs = 20000;

    explicit SentenceTranslator(const CetDictionary *cet_dict = nullptr, HttpTransport transport = {});
    ~SentenceTranslator();

    SentenceTranslator(const SentenceTranslator &) = delete;
    SentenceTranslator &operator=(const SentenceTranslator &) = delete;

    void Start();
    void Stop();

    void UpdateConfig(Config config);
    void SetCetDictionary(const CetDictionary *cet_dict);
    void SetCetDictionary(std::shared_ptr<const CetDictionary> cet_dict);

    void Request(std::uint64_t revision, std::string source, bool immediate, bool retry, ResultCallback on_result);
    void RequestSpeculative(std::string source, std::chrono::milliseconds delay = std::chrono::milliseconds(300));
    void CancelSpeculative();
    void Cancel(std::uint64_t revision = 0);

    void SetOfflineCooldownForTesting(std::chrono::milliseconds cooldown);
    bool IsCircuitBreakerOpen() const;

    static nlohmann::json BuildRequestBody(const Config &config, std::string_view source);
    static std::string ExtractAssistantContent(std::string_view response_json);
    static std::string ParseTranslationText(std::string_view content);
    static bool IsOpenAiReasoningRequest(std::string_view provider, std::string_view model);
    static HttpResponse DefaultCurlTransport(const std::string &endpoint, const std::string &token,
                                             const std::string &body_json, const Config &config,
                                             const std::function<bool()> &is_cancelled);

private:
    struct CachedEntry {
        std::string norm_key;
        std::string translation;
        std::vector<CetEntry> vocabulary;

        std::size_t Bytes() const noexcept;
    };

    struct PendingJob {
        std::uint64_t revision = 0;
        std::uint64_t ticket = 0;
        std::uint64_t generation = 0;
        std::string source;
        std::string norm_key;
        ResultCallback callback;
        std::chrono::steady_clock::time_point ready_at;
    };

    struct SpeculativeJob {
        std::uint64_t generation = 0;
        std::string source;
        std::string norm_key;
        std::chrono::steady_clock::time_point ready_at;
    };

    void WorkerLoop();
    void PutCacheLocked(const std::string &norm_key, const std::string &translation,
                        const std::vector<CetEntry> &vocabulary);
    void EvictCacheToBudgetLocked();
    void WakeActiveCurl() noexcept;

    mutable std::mutex mutex_;
    std::mutex wake_mutex_;
    void *active_curl_multi_ = nullptr;
    std::condition_variable cv_;
    std::thread worker_;
    bool running_ = false;
    bool has_job_ = false;
    PendingJob pending_job_;
    bool has_speculative_ = false;
    SpeculativeJob speculative_job_;
    bool in_flight_active_ = false;
    bool in_flight_is_speculative_ = false;
    std::uint64_t in_flight_revision_ = 0;
    std::uint64_t in_flight_ticket_ = 0;
    std::uint64_t in_flight_generation_ = 0;
    std::string in_flight_source_;
    std::string in_flight_norm_key_;
    ResultCallback in_flight_callback_;

    std::uint64_t active_revision_ = 0;
    std::atomic<std::uint64_t> active_ticket_{0};
    std::atomic<std::uint64_t> config_generation_{1};
    Config config_;
    std::shared_ptr<const CetDictionary> cet_dict_;
    bool uses_default_transport_ = false;
    HttpTransport transport_;

    int consecutive_offline_failures_ = 0;
    std::chrono::steady_clock::time_point breaker_open_until_;
    std::chrono::milliseconds offline_cooldown_{kDefaultOfflineCooldownMs};

    std::deque<CachedEntry> cache_;
    std::size_t cache_bytes_ = 0;
};

} // namespace arong_study
