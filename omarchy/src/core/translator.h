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
    static constexpr std::size_t kMaxCacheEntries = 32;
    static constexpr std::size_t kMaxCacheBytes = 64 * 1024;
    static constexpr std::size_t kMaxResponseBytes = 1024 * 1024;

    explicit SentenceTranslator(const CetDictionary *cet_dict = nullptr, HttpTransport transport = {});
    ~SentenceTranslator();

    SentenceTranslator(const SentenceTranslator &) = delete;
    SentenceTranslator &operator=(const SentenceTranslator &) = delete;

    void Start();
    void Stop();

    void UpdateConfig(Config config);
    void SetCetDictionary(const CetDictionary *cet_dict);

    void Request(std::uint64_t revision, std::string source, bool immediate, bool retry, ResultCallback on_result);
    void Cancel(std::uint64_t revision = 0);

    static nlohmann::json BuildRequestBody(const Config &config, std::string_view source);
    static std::string ExtractAssistantContent(std::string_view response_json);
    static std::string ParseTranslationText(std::string_view content);
    static bool IsOpenAiReasoningRequest(std::string_view provider, std::string_view model);
    static HttpResponse DefaultCurlTransport(const std::string &endpoint, const std::string &token,
                                             const std::string &body_json, const Config &config,
                                             const std::function<bool()> &is_cancelled);

private:
    struct CachedEntry {
        std::string source;
        std::string translation;
        std::vector<CetEntry> vocabulary;

        std::size_t Bytes() const noexcept;
    };

    struct PendingJob {
        std::uint64_t revision = 0;
        std::uint64_t ticket = 0;
        std::uint64_t generation = 0;
        std::string source;
        ResultCallback callback;
        std::chrono::steady_clock::time_point ready_at;
    };

    void WorkerLoop();
    void PutCacheLocked(const std::string &source, const std::string &translation,
                        const std::vector<CetEntry> &vocabulary);

    std::mutex mutex_;
    std::condition_variable cv_;
    std::thread worker_;
    bool running_ = false;
    bool has_job_ = false;
    PendingJob pending_job_;
    bool in_flight_active_ = false;
    std::uint64_t in_flight_revision_ = 0;
    std::uint64_t in_flight_ticket_ = 0;
    std::uint64_t in_flight_generation_ = 0;
    std::string in_flight_source_;
    ResultCallback in_flight_callback_;

    std::uint64_t active_revision_ = 0;
    std::atomic<std::uint64_t> active_ticket_{0};
    std::atomic<std::uint64_t> config_generation_{1};
    Config config_;
    const CetDictionary *cet_dict_ = nullptr;
    HttpTransport transport_;

    std::deque<CachedEntry> cache_;
    std::size_t cache_bytes_ = 0;
};

} // namespace arong_study
