#include "cloud/sentence_translation.h"
#include "ai/chat_completions.h"
#include "ai/chat_request_params.h"
#include "ai/reasoning_strip.h"
#include "ipc/event_listener.h"
#include "ipc/output_language_policy.h"
#include "utils/common_utils.h"

#include <atomic>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

namespace
{
using Clock = std::chrono::steady_clock;
struct Cached
{
    std::string key;
    std::string translation;
    std::size_t Bytes() const
    {
        return sizeof(*this) + key.capacity() + translation.capacity();
    }
};
struct State
{
    std::mutex mutex;
    std::condition_variable wake;
    std::thread worker;
    bool running = false;
    bool queued = false;
    bool vocab_queued = false;
    bool speculative_queued = false;
    bool current_vocabulary_computed = false;
    bool in_flight = false;
    bool in_flight_is_speculative = false;
    std::atomic<std::uint64_t> revision{0};
    std::atomic<std::uint64_t> active_ticket{0};
    std::atomic<std::uint64_t> config_generation{1};
    std::shared_ptr<const TranslationConfig> configured;
    NetworkProxyConfig last_proxy;
    AiTranslation::Config config;
    SentenceTranslation::Snapshot current;
    Clock::time_point ready_at;
    Clock::time_point speculative_ready_at;
    std::uint64_t queued_ticket = 0;
    std::uint64_t queued_generation = 0;
    std::string queued_norm_key;
    std::string speculative_source;
    std::string speculative_norm_key;
    std::uint64_t in_flight_revision = 0;
    std::uint64_t in_flight_generation = 0;
    std::string in_flight_norm_key;
    int consecutive_offline_failures = 0;
    Clock::time_point breaker_open_until;
    long offline_cooldown_ms = SentenceTranslation::detail::kDefaultOfflineCooldownMs;
    std::deque<Cached> cache;
    std::size_t cache_bytes = 0;
} state;

std::filesystem::path CetDictionaryPath()
{
    return SentenceVocabulary::ResolveDictionaryPath(std::filesystem::path(CommonUtils::get_ime_data_path_w()) /
                                                     L"assets" / L"vocabulary");
}

std::string Trim(std::string text)
{
    const auto nonspace = [](unsigned char c) { return !std::isspace(c); };
    const auto begin = std::find_if(text.begin(), text.end(), nonspace);
    const auto end = std::find_if(text.rbegin(), text.rend(), nonspace).base();
    return begin < end ? std::string(begin, end) : std::string{};
}

bool DecodeUtf8Codepoint(std::string_view text, std::size_t &index, std::uint32_t &codepoint) noexcept
{
    if (index >= text.size())
        return false;
    const unsigned char b0 = static_cast<unsigned char>(text[index]);
    if ((b0 & 0x80U) == 0U)
    {
        codepoint = b0;
        ++index;
        return true;
    }
    if ((b0 & 0xE0U) == 0xC0U && index + 1 < text.size())
    {
        const unsigned char b1 = static_cast<unsigned char>(text[index + 1]);
        if ((b1 & 0xC0U) == 0x80U)
        {
            codepoint = ((b0 & 0x1FU) << 6U) | (b1 & 0x3FU);
            index += 2;
            return true;
        }
    }
    if ((b0 & 0xF0U) == 0xE0U && index + 2 < text.size())
    {
        const unsigned char b1 = static_cast<unsigned char>(text[index + 1]);
        const unsigned char b2 = static_cast<unsigned char>(text[index + 2]);
        if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U)
        {
            codepoint = ((b0 & 0x0FU) << 12U) | ((b1 & 0x3FU) << 6U) | (b2 & 0x3FU);
            index += 3;
            return true;
        }
    }
    if ((b0 & 0xF8U) == 0xF0U && index + 3 < text.size())
    {
        const unsigned char b1 = static_cast<unsigned char>(text[index + 1]);
        const unsigned char b2 = static_cast<unsigned char>(text[index + 2]);
        const unsigned char b3 = static_cast<unsigned char>(text[index + 3]);
        if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U && (b3 & 0xC0U) == 0x80U)
        {
            codepoint = ((b0 & 0x07U) << 18U) | ((b1 & 0x3FU) << 12U) | ((b2 & 0x3FU) << 6U) | (b3 & 0x3FU);
            index += 4;
            return true;
        }
    }
    codepoint = 0xFFFD;
    ++index;
    return true;
}

bool IsHanCodepoint(std::uint32_t cp) noexcept
{
    return (cp >= 0x4E00U && cp <= 0x9FFFU) || (cp >= 0x3400U && cp <= 0x4DBFU) || (cp >= 0x20000U && cp <= 0x2A6DFU) ||
           (cp >= 0x2A700U && cp <= 0x2B73FU) || (cp >= 0x2B740U && cp <= 0x2B81FU) ||
           (cp >= 0x2B820U && cp <= 0x2CEAFU) || (cp >= 0xF900U && cp <= 0xFAFFU);
}

void TrimUtf8SpacesInPlace(std::string_view &view) noexcept
{
    constexpr std::string_view kFullwidthSpace("\xE3\x80\x80", 3);
    while (!view.empty())
    {
        if (std::isspace(static_cast<unsigned char>(view.front())))
            view.remove_prefix(1);
        else if (view.size() >= kFullwidthSpace.size() && view.substr(0, kFullwidthSpace.size()) == kFullwidthSpace)
            view.remove_prefix(kFullwidthSpace.size());
        else
            break;
    }
    while (!view.empty())
    {
        if (std::isspace(static_cast<unsigned char>(view.back())))
            view.remove_suffix(1);
        else if (view.size() >= kFullwidthSpace.size() &&
                 view.substr(view.size() - kFullwidthSpace.size()) == kFullwidthSpace)
            view.remove_suffix(kFullwidthSpace.size());
        else
            break;
    }
}

void Cache(const std::string &key, const std::string &translation)
{
    constexpr std::size_t maxEntries = SentenceTranslation::detail::kMaxCacheEntries;
    constexpr std::size_t maxBytes = SentenceTranslation::detail::kMaxCacheBytes;
    if (key.empty())
        return;
    auto existing =
        std::find_if(state.cache.begin(), state.cache.end(), [&](const Cached &entry) { return entry.key == key; });
    if (existing != state.cache.end())
    {
        state.cache_bytes -= existing->Bytes();
        state.cache.erase(existing);
    }
    Cached entry{key, translation};
    const auto bytes = entry.Bytes();
    if (bytes > maxBytes)
        return;
    while (!state.cache.empty() && (state.cache.size() >= maxEntries || state.cache_bytes + bytes > maxBytes))
    {
        state.cache_bytes -= state.cache.front().Bytes();
        state.cache.pop_front();
    }
    state.cache.push_back(std::move(entry));
    state.cache_bytes += bytes;
}

void SyncConfigLocked(const std::shared_ptr<const TranslationConfig> &configured, const NetworkProxyConfig &proxy)
{
    if (configured == state.configured && proxy.mode == state.last_proxy.mode &&
        proxy.server == state.last_proxy.server)
        return;
    state.config = configured ? AiTranslation::FromConfiguredTranslation(*configured) : AiTranslation::Config{};
    state.configured = configured;
    state.last_proxy = proxy;
    state.config_generation.fetch_add(1, std::memory_order_acq_rel);
    state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
    state.cache.clear();
    state.cache_bytes = 0;
    state.queued = false;
    state.vocab_queued = false;
    state.speculative_queued = false;
    state.speculative_source.clear();
    state.speculative_norm_key.clear();
    state.current = {};
    state.current_vocabulary_computed = false;
    state.consecutive_offline_failures = 0;
    state.breaker_open_until = {};
}

void PopulateVocabularyAsync(std::uint64_t revision, const std::string &translation)
{
    const auto dictionary = SentenceVocabulary::LoadSharedDictionary(CetDictionaryPath());
    auto words = dictionary->Select(translation);
    {
        std::lock_guard lock(state.mutex);
        if (state.current.revision != revision || !state.running)
            return;
        state.current.vocabulary = std::move(words);
        state.current_vocabulary_computed = true;
    }
    FanyNamedPipe::EnqueueSentenceVocabReadyTask();
}

void Loop()
{
    for (;;)
    {
        std::string source;
        std::string cached_translation;
        AiTranslation::Config config;
        std::uint64_t revision = 0;
        std::uint64_t job_ticket = 0;
        std::uint64_t job_generation = 0;
        std::string job_norm_key;
        bool vocab_only = false;
        {
            std::unique_lock lock(state.mutex);
            state.wake.wait(
                lock, [] { return !state.running || state.queued || state.vocab_queued || state.speculative_queued; });
            if (!state.running)
                return;
            const auto now = Clock::now();
            if (state.queued)
            {
                const auto due = state.ready_at;
                if (now < due)
                {
                    state.wake.wait_until(lock, due);
                    continue;
                }
                source = state.current.source;
                config = state.config;
                revision = state.current.revision;
                job_ticket = state.queued_ticket;
                job_generation = state.queued_generation;
                job_norm_key = state.queued_norm_key;
                state.queued = false;
                state.vocab_queued = false;
                state.speculative_queued = false;
                state.speculative_source.clear();
                state.speculative_norm_key.clear();
                state.in_flight = true;
                state.in_flight_is_speculative = false;
                state.in_flight_revision = revision;
                state.in_flight_generation = job_generation;
                state.in_flight_norm_key = job_norm_key;
            }
            else if (state.vocab_queued)
            {
                cached_translation = state.current.translation;
                revision = state.current.revision;
                state.vocab_queued = false;
                vocab_only = true;
            }
            else if (state.speculative_queued)
            {
                const auto due = state.speculative_ready_at;
                if (now < due)
                {
                    state.wake.wait_until(lock, due);
                    continue;
                }
                source = std::move(state.speculative_source);
                job_norm_key = std::move(state.speculative_norm_key);
                state.speculative_queued = false;
                config = state.config;
                job_generation = state.config_generation.load(std::memory_order_acquire);
                if (!AiTranslation::IsUsableConfig(config) || state.breaker_open_until > now || job_norm_key.empty() ||
                    std::any_of(state.cache.begin(), state.cache.end(),
                                [&](const auto &entry) { return entry.key == job_norm_key; }))
                {
                    continue;
                }
                job_ticket = state.active_ticket.fetch_add(1, std::memory_order_acq_rel) + 1;
                revision = 0;
                state.in_flight = true;
                state.in_flight_is_speculative = true;
                state.in_flight_revision = 0;
                state.in_flight_generation = job_generation;
                state.in_flight_norm_key = job_norm_key;
            }
        }
        if (vocab_only)
        {
            if (GetConfiguredSentenceVocabularyEnabled() && !cached_translation.empty())
                PopulateVocabularyAsync(revision, cached_translation);
            continue;
        }
        const auto started = Clock::now();
        std::string translated;
        auto failure = ChatCompletions::Failure::Other;
        try
        {
            const long request_timeout_ms = (std::clamp)(static_cast<long>(config.request_timeout_ms), 1000L, 120000L);
            const long connect_timeout_ms = (std::clamp)(static_cast<long>(config.connect_timeout_ms), 200L, 30000L);
            const auto content = ChatCompletions::FetchContent(
                config.endpoint, config.token, SentenceTranslation::detail::BuildRequest(config, source).dump(),
                request_timeout_ms,
                [job_ticket, job_generation] {
                    return state.active_ticket.load(std::memory_order_acquire) != job_ticket ||
                           state.config_generation.load(std::memory_order_acquire) != job_generation;
                },
                &failure, connect_timeout_ms);
            if (content)
                translated = SentenceTranslation::detail::ParseResult(*content);
        }
        catch (...)
        {
            // 请求正文与凭证只驻留内存，失败时也不打印服务返回或用户输入。
        }
        bool notify = false;
        {
            std::lock_guard lock(state.mutex);
            const bool promoted_to_primary = !state.in_flight_is_speculative;
            const std::uint64_t final_revision = state.in_flight_revision;
            state.in_flight = false;
            state.in_flight_is_speculative = false;
            state.in_flight_revision = 0;
            state.in_flight_generation = 0;
            state.in_flight_norm_key.clear();
            if (state.running && state.active_ticket.load(std::memory_order_acquire) == job_ticket &&
                state.config_generation.load(std::memory_order_acquire) == job_generation)
            {
                using SentenceTranslation::Status;
                const Status outcome = !translated.empty()                             ? Status::Ready
                                       : failure == ChatCompletions::Failure::TimedOut ? Status::TimedOut
                                       : failure == ChatCompletions::Failure::Offline  ? Status::Offline
                                                                                       : Status::Failed;
                if (outcome == Status::Ready)
                {
                    state.consecutive_offline_failures = 0;
                    state.breaker_open_until = {};
                    if (!job_norm_key.empty())
                        Cache(job_norm_key, translated);
                }
                else if (outcome == Status::Offline)
                {
                    ++state.consecutive_offline_failures;
                    if (state.consecutive_offline_failures >= SentenceTranslation::detail::kOfflineBreakerThreshold)
                        state.breaker_open_until = Clock::now() + std::chrono::milliseconds(state.offline_cooldown_ms);
                }
                else
                {
                    state.consecutive_offline_failures = 0;
                    state.breaker_open_until = {};
                }
                if (promoted_to_primary && state.current.revision == final_revision)
                {
                    revision = final_revision;
                    state.current.translation = std::move(translated);
                    state.current.status = outcome;
                    state.current.elapsed_ms = static_cast<long>(
                        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count());
                    notify = true;
                }
            }
        }
        if (notify)
        {
            FanyNamedPipe::EnqueueSentenceTranslationResultTask();
            // Publish the usable translation first. Local teaching never delays an exact commit.
            if (GetConfiguredSentenceVocabularyEnabled())
            {
                const auto snapshot = SentenceTranslation::Current();
                if (snapshot.revision == revision && snapshot.status == SentenceTranslation::Status::Ready)
                    PopulateVocabularyAsync(revision, snapshot.translation);
            }
        }
    }
}
} // namespace
namespace SentenceTranslation
{
namespace detail
{
std::string NormalizeCacheKey(std::string_view source)
{
    TrimUtf8SpacesInPlace(source);
    constexpr std::string_view kFullStopZh("\xE3\x80\x82", 3);
    while (!source.empty())
    {
        if (source.size() >= kFullStopZh.size() && source.substr(source.size() - kFullStopZh.size()) == kFullStopZh)
            source.remove_suffix(kFullStopZh.size());
        else if (source.back() == '.')
            source.remove_suffix(1);
        else
            break;
        TrimUtf8SpacesInPlace(source);
    }
    return std::string(source);
}

std::size_t CountHanChars(std::string_view text)
{
    std::size_t count = 0;
    std::size_t idx = 0;
    std::uint32_t cp = 0;
    while (DecodeUtf8Codepoint(text, idx, cp))
    {
        if (IsHanCodepoint(cp))
            ++count;
    }
    return count;
}

void SetOfflineCooldownMsForTesting(long ms)
{
    std::lock_guard lock(state.mutex);
    state.offline_cooldown_ms = (std::clamp)(ms, 100L, 600000L);
}

std::string ResolvePrompt(const AiTranslation::Config &config)
{
    const std::string custom = Trim(config.prompt);
    if (!custom.empty())
        return custom;
    for (const PromptPreset &preset : BuiltinPromptPresets())
    {
        if (preset.id == config.prompt_id)
            return std::string(preset.prompt);
    }
    if (config.prompt_id == "custom_1" || config.prompt_id == "custom_2" || config.prompt_id == "custom_3")
        return std::string(kDailyPrompt);
    return std::string(kDailyPrompt);
}

nlohmann::json BuildRequest(const AiTranslation::Config &config, const std::string &source)
{
    nlohmann::json body = {
        {"model", config.model},
        {"stream", false},
        {"messages",
         {{{"role", "system"}, {"content", ResolvePrompt(config)}}, {{"role", "user"}, {"content", source}}}}};
    ChatCompletions::SetTokenLimit(body, config.provider, 2048);
    if (ChatCompletions::IsOpenAiReasoningRequest(config.provider, config.model))
        body["reasoning_effort"] = ChatCompletions::kOpenAiReasoningEffort;
    else
        body["temperature"] = 0.0;
    // Routed IDs such as cn/deepseek-v4.1-flash use the same DeepSeek option.
    std::string model = config.model;
    std::transform(model.begin(), model.end(), model.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (config.provider == "deepseek" || model.find("deepseek-") != std::string::npos)
        body["thinking"] = {{"type", "disabled"}};
    return body;
}
std::string ParseResult(const std::string &content)
{
    std::string result = Trim(AiReasoning::Strip(content));
    if (!result.empty() &&
        (result.front() == '{' || result.front() == '[' || result.rfind(std::string(3, static_cast<char>(96)), 0) == 0))
    {
        const auto parsed = AiTranslation::ParseTranslations(result, 1);
        result = parsed.empty() ? std::string{} : parsed.front();
    }
    const bool latin = std::any_of(result.begin(), result.end(),
                                   [](unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); });
    return result.size() <= 4096 && latin && OutputLanguagePolicy::IsEnglishTranslation(result) ? result
                                                                                                : std::string{};
}
} // namespace detail
void Start()
{
    std::lock_guard lock(state.mutex);
    if (state.running)
        return;
    state.running = true;
    state.worker = std::thread(Loop);
}
void Cancel()
{
    std::lock_guard lock(state.mutex);
    const auto revision = state.revision.fetch_add(1, std::memory_order_acq_rel) + 1;
    state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
    state.queued = false;
    state.vocab_queued = false;
    state.speculative_queued = false;
    state.speculative_source.clear();
    state.speculative_norm_key.clear();
    state.current = {};
    state.current.revision = revision;
    state.wake.notify_all();
}
void Stop()
{
    {
        std::lock_guard lock(state.mutex);
        state.running = false;
        state.queued = false;
        state.vocab_queued = false;
        state.speculative_queued = false;
        state.speculative_source.clear();
        state.speculative_norm_key.clear();
        state.revision.fetch_add(1, std::memory_order_acq_rel);
        state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
        state.wake.notify_all();
    }
    if (state.worker.joinable())
        state.worker.join();
    Cancel();
    std::lock_guard lock(state.mutex);
    state.cache.clear();
    state.cache_bytes = 0;
    state.consecutive_offline_failures = 0;
    state.breaker_open_until = {};
    state.offline_cooldown_ms = detail::kDefaultOfflineCooldownMs;
    state.config = {};
    state.last_proxy = {};
    state.configured.reset();
}
bool IsConfigured()
{
    const auto configured = GetConfiguredTranslation();
    const auto proxy = GetConfiguredNetworkProxy();
    std::lock_guard lock(state.mutex);
    SyncConfigLocked(configured, proxy);
    return AiTranslation::IsUsableConfig(state.config);
}
void Request(std::string source, bool immediate, bool retry)
{
    const auto configured = GetConfiguredTranslation();
    const auto proxy = GetConfiguredNetworkProxy();
    const bool vocabulary_enabled = GetConfiguredSentenceVocabularyEnabled();
    std::lock_guard lock(state.mutex);
    // Config publication is immutable: avoid copying/decrypting configuration on each key.
    SyncConfigLocked(configured, proxy);
    const bool retry_failed = retry && state.current.source == source && IsRetryable(state.current.status);
    if (source == state.current.source && state.current.status != Status::Idle && !retry_failed)
    {
        if (vocabulary_enabled && state.running && state.current.status == Status::Ready &&
            !state.current_vocabulary_computed)
        {
            state.vocab_queued = true;
            state.wake.notify_all();
        }
        if (immediate && state.queued)
        {
            state.ready_at = Clock::now();
            state.speculative_queued = false;
            state.wake.notify_all();
        }
        return;
    }
    const auto revision = state.revision.fetch_add(1, std::memory_order_acq_rel) + 1;
    state.current = {};
    state.current_vocabulary_computed = false;
    state.current.source = std::move(source);
    state.current.revision = revision;
    state.queued = false;
    state.vocab_queued = false;
    state.speculative_queued = false;
    state.speculative_source.clear();
    state.speculative_norm_key.clear();

    const std::string norm_key = detail::NormalizeCacheKey(state.current.source);
    const auto now = Clock::now();
    const auto cur_gen = state.config_generation.load(std::memory_order_acquire);

    if (state.current.source.empty() || state.current.source.size() > 4096)
    {
        state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
        state.current.status = Status::Idle;
    }
    else if (!AiTranslation::IsUsableConfig(state.config))
    {
        state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
        state.current.status = Status::Unconfigured;
    }
    else
    {
        const auto hit = (retry_failed || norm_key.empty())
                             ? state.cache.end()
                             : std::find_if(state.cache.begin(), state.cache.end(),
                                            [&](const auto &entry) { return entry.key == norm_key; });
        if (hit != state.cache.end())
        {
            state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
            state.vocab_queued = vocabulary_enabled && state.running;
            state.current.translation = hit->translation;
            state.current.status = Status::Ready;
            state.current.cache_hit = true;
            auto entry = std::move(*hit);
            state.cache.erase(hit);
            state.cache.push_back(std::move(entry));
        }
        else if (!immediate && detail::CountHanChars(state.current.source) < detail::kMinAutoPreviewHanChars)
        {
            state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
            state.current.status = Status::Idle;
        }
        else if (!immediate && !retry && state.breaker_open_until > now)
        {
            state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
            state.current.status = Status::Offline;
        }
        else if (state.running)
        {
            if (!retry_failed && !norm_key.empty() && state.in_flight && state.in_flight_is_speculative &&
                state.in_flight_norm_key == norm_key && state.in_flight_generation == cur_gen)
            {
                state.in_flight_is_speculative = false;
                state.in_flight_revision = revision;
                state.current.status = Status::Pending;
            }
            else
            {
                state.queued_ticket = state.active_ticket.fetch_add(1, std::memory_order_acq_rel) + 1;
                state.queued_generation = cur_gen;
                state.queued_norm_key = norm_key;
                state.current.status = Status::Pending;
                state.ready_at = now + std::chrono::milliseconds(immediate ? 0 : detail::kDefaultDebounceMs);
                state.queued = true;
            }
        }
    }
    state.wake.notify_all();
}
void RequestSpeculative(std::string source, long delay_ms)
{
    if (source.empty() || source.size() > 4096 || detail::CountHanChars(source) < detail::kMinAutoPreviewHanChars)
        return;
    const auto configured = GetConfiguredTranslation();
    const auto proxy = GetConfiguredNetworkProxy();
    std::lock_guard lock(state.mutex);
    SyncConfigLocked(configured, proxy);
    const auto now = Clock::now();
    if (!state.running || !AiTranslation::IsUsableConfig(state.config) || state.breaker_open_until > now)
        return;
    if (state.queued || (state.in_flight && !state.in_flight_is_speculative))
        return;
    std::string norm_key = detail::NormalizeCacheKey(source);
    if (norm_key.empty())
        return;
    if (std::any_of(state.cache.begin(), state.cache.end(), [&](const auto &entry) { return entry.key == norm_key; }))
        return;
    if (state.in_flight && state.in_flight_is_speculative && state.in_flight_norm_key == norm_key)
        return;
    if (state.in_flight && state.in_flight_is_speculative)
        state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
    state.speculative_source = std::move(source);
    state.speculative_norm_key = std::move(norm_key);
    state.speculative_ready_at = now + std::chrono::milliseconds((std::clamp)(delay_ms, 0L, 2000L));
    state.speculative_queued = true;
    state.wake.notify_all();
}
void CancelSpeculative()
{
    std::lock_guard lock(state.mutex);
    state.speculative_queued = false;
    state.speculative_source.clear();
    state.speculative_norm_key.clear();
    if (state.in_flight && state.in_flight_is_speculative)
        state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
}
bool IsRetryable(Status status)
{
    return status == Status::Failed || status == Status::TimedOut || status == Status::Offline;
}
void Expire(std::uint64_t revision)
{
    std::lock_guard lock(state.mutex);
    if (state.current.revision != revision)
        return;
    if (state.in_flight && !state.in_flight_is_speculative && state.in_flight_revision == revision)
        state.active_ticket.fetch_add(1, std::memory_order_acq_rel);
    state.current.revision = state.revision.fetch_add(1, std::memory_order_acq_rel) + 1;
    state.current.status = Status::TimedOut;
    state.current.translation.clear();
    state.current.vocabulary.clear();
    state.queued = false;
    state.vocab_queued = false;
    state.wake.notify_all();
}
Snapshot Current()
{
    const auto configured = GetConfiguredTranslation();
    const auto proxy = GetConfiguredNetworkProxy();
    std::lock_guard lock(state.mutex);
    return (configured == state.configured && proxy.mode == state.last_proxy.mode &&
            proxy.server == state.last_proxy.server)
               ? state.current
               : Snapshot{};
}
} // namespace SentenceTranslation
