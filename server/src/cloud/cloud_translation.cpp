#include "cloud_translation.h"

#include "ai_translation.h"
#include "config/ime_config.h"
#include "engine/english/english_dictionary.h"
#include "translation_gloss.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

namespace
{
// Wait until the candidate window has been idle for 500ms before a translation request.
constexpr auto kIdleDelay = std::chrono::milliseconds(500);
constexpr size_t kMaxSourceChars = 40;
constexpr size_t kMaxCacheEntries = 4096;

std::mutex g_mutex;
std::condition_variable g_cv;
std::thread g_worker;
std::atomic<bool> g_running{false};
std::atomic<uint64_t> g_job{0};
std::vector<EnglishIme::TranslationQuery> g_latest_queries;
uint64_t g_latest_generation = 0;
std::chrono::steady_clock::time_point g_last_request;
std::string g_db_path;
CloudTranslation::ApplyCallback g_callback;

std::unordered_map<std::string, std::string> g_cache;

struct FailureBackoff
{
    unsigned failures = 0;
    std::chrono::steady_clock::time_point retry_at;
};
std::unordered_map<std::string, FailureBackoff> g_failures;

std::string TargetLanguage(const TranslationConfig &config)
{
    return config.target_language.empty() ? "en" : config.target_language;
}

std::string ProviderScope(const TranslationConfig &config)
{
    return "ai:" + config.ai.provider + ":" + config.ai.endpoint + ":" + config.ai.model;
}

std::string Identity(const EnglishIme::TranslationQuery &query, const std::string &target_language,
                     const std::string &provider_scope)
{
    return provider_scope + ":" + target_language + ":" +
           (query.direction == EnglishIme::TranslationDirection::EnglishToChinese ? "e:" : "z:") + query.key;
}

bool TooLong(const std::string &key)
{
    return CloudTranslation::Utf8Length(key) > kMaxSourceChars;
}

void RememberPositive(const std::string &identity, std::string gloss)
{
    std::lock_guard lock(g_mutex);
    if (g_cache.size() >= kMaxCacheEntries)
        g_cache.clear();
    g_cache[identity] = std::move(gloss);
    g_failures.erase(identity);
}

bool IsBackingOff(const std::string &identity)
{
    const auto found = g_failures.find(identity);
    return found != g_failures.end() && std::chrono::steady_clock::now() < found->second.retry_at;
}

void RememberFailure(const std::string &identity)
{
    std::lock_guard lock(g_mutex);
    if (g_failures.size() >= kMaxCacheEntries && g_failures.find(identity) == g_failures.end())
        g_failures.clear();
    auto &entry = g_failures[identity];
    entry.retry_at = std::chrono::steady_clock::now() + CloudTranslation::FailureRetryDelay(++entry.failures);
}

std::optional<AiTranslation::Config> ResolveActiveProvider(const TranslationConfig &config)
{
    AiTranslation::Config resolved = AiTranslation::FromConfiguredTranslation(config);
    if (!AiTranslation::IsUsableConfig(resolved))
        return std::nullopt;
    return resolved;
}

void PersistGloss(const EnglishIme::TranslationQuery &query, const std::string &gloss,
                  const std::string &target_language)
{
    // english.db is language-specific. Other target languages remain in the
    // in-memory cloud cache only.
    const auto config = GetConfiguredTranslation();
    if (config->ai.provider == "local")
        return;
    if (target_language != "en" || g_db_path.empty() || !CloudTranslation::ShouldPersistGloss(query.key, gloss))
        return;
    const bool chinese_to_english = query.direction == EnglishIme::TranslationDirection::ChineseToEnglish;
    EnglishDictionary::upsert_gloss(g_db_path, chinese_to_english, query.key, gloss);
}

void ApplyTranslatedGroup(const std::vector<EnglishIme::TranslationQuery> &group,
                          const std::vector<std::string> &translated, const std::string &target_language,
                          const std::string &provider_scope, std::vector<EnglishIme::TranslationResult> &out)
{
    for (size_t i = 0; i < group.size(); ++i)
    {
        if (i >= translated.size())
            break;
        const std::string identity = Identity(group[i], target_language, provider_scope);
        const std::string gloss = CloudTranslation::FormatGloss(translated[i]);
        if (gloss.empty())
        {
            RememberFailure(identity);
            continue;
        }
        RememberPositive(identity, gloss);
        PersistGloss(group[i], gloss, target_language);
        out.push_back({group[i].key, group[i].direction, gloss});
    }
}

void TranslateGroup(const AiTranslation::Config &resolved, const std::vector<EnglishIme::TranslationQuery> &group,
                    const std::string &source, const std::string &target, const std::string &target_language,
                    const std::string &provider_scope, std::vector<EnglishIme::TranslationResult> &out)
{
    std::vector<std::string> texts;
    texts.reserve(group.size());
    for (const auto &query : group)
        texts.push_back(query.key);
    const auto cancelled = [] { return !g_running.load(std::memory_order_acquire); };
    const auto translated = AiTranslation::TextTranslateBatch(resolved, texts, source, target, cancelled);
    ApplyTranslatedGroup(group, translated, target_language, provider_scope, out);
}

void WorkerLoop()
{
    uint64_t observed_job = g_job.load();
    while (g_running)
    {
        std::unique_lock lock(g_mutex);
        g_cv.wait(lock, [&] { return !g_running || g_job.load() != observed_job; });
        if (!g_running)
            break;
        observed_job = g_job.load();
        auto queries = g_latest_queries;
        auto generation = g_latest_generation;
        auto target = g_last_request + kIdleDelay;
        while (g_running)
        {
            if (g_cv.wait_until(lock, target, [&] { return !g_running || g_job.load() != observed_job; }))
            {
                if (!g_running)
                    return;
                observed_job = g_job.load();
                queries = g_latest_queries;
                generation = g_latest_generation;
                target = g_last_request + kIdleDelay;
                continue;
            }
            break;
        }
        lock.unlock();
        if (!g_running || queries.empty() || !EnglishIme::IsTranslationCurrent(generation))
            continue;

        const auto config = GetConfiguredTranslation();
        const auto resolved = ResolveActiveProvider(*config);
        if (!resolved)
            continue;

        const std::string target_language = TargetLanguage(*config);
        const std::string provider_scope = ProviderScope(*config);
        std::vector<EnglishIme::TranslationQuery> en_zh;
        std::vector<EnglishIme::TranslationQuery> zh_target;
        std::vector<EnglishIme::TranslationResult> results;
        {
            std::lock_guard cache_lock(g_mutex);
            for (const auto &query : queries)
            {
                if (TooLong(query.key))
                    continue;
                const std::string identity = Identity(query, target_language, provider_scope);
                const auto cached = g_cache.find(identity);
                if (cached != g_cache.end())
                {
                    results.push_back({query.key, query.direction, cached->second});
                    continue;
                }
                if (IsBackingOff(identity))
                    continue;
                if (query.direction == EnglishIme::TranslationDirection::EnglishToChinese &&
                    CloudTranslation::IsCloudTranslatableEnglish(query.key))
                    en_zh.push_back(query);
                else if (query.direction == EnglishIme::TranslationDirection::ChineseToEnglish &&
                         CloudTranslation::IsCloudTranslatableChinese(query.key))
                    zh_target.push_back(query);
            }
        }

        if (!en_zh.empty() && g_running)
            TranslateGroup(*resolved, en_zh, "en", "zh", target_language, provider_scope, results);
        if (!zh_target.empty() && g_running)
            TranslateGroup(*resolved, zh_target, "zh", target_language, target_language, provider_scope, results);
        if (results.empty() || !g_running || g_job.load() != observed_job ||
            !EnglishIme::IsTranslationCurrent(generation) || !g_callback)
            continue;
        g_callback(std::move(results), generation);
    }
}
} // namespace

namespace CloudTranslation
{
void Start(const std::string &db_path, ApplyCallback apply_callback)
{
    if (g_running)
        return;
    g_db_path = db_path;
    g_callback = std::move(apply_callback);
    g_running = true;
    g_worker = std::thread(WorkerLoop);
}

void Stop()
{
    {
        std::lock_guard lock(g_mutex);
        if (!g_running)
            return;
        g_running = false;
    }
    g_cv.notify_all();
    if (g_worker.joinable())
        g_worker.join();
    g_callback = {};
}

void RequestMisses(std::vector<EnglishIme::TranslationQuery> queries, uint64_t generation)
{
    {
        std::lock_guard lock(g_mutex);
        g_latest_queries = std::move(queries);
        g_latest_generation = generation;
        g_last_request = std::chrono::steady_clock::now();
        g_job.fetch_add(1);
    }
    g_cv.notify_one();
}

void Clear()
{
    RequestMisses({}, 0);
}

std::string ActiveProviderScope()
{
    return ProviderScope(*GetConfiguredTranslation());
}

std::string LookupCache(const std::string &key, EnglishIme::TranslationDirection direction)
{
    const auto config = GetConfiguredTranslation();
    const std::string identity = Identity({key, direction}, TargetLanguage(*config), ProviderScope(*config));
    std::lock_guard lock(g_mutex);
    const auto found = g_cache.find(identity);
    return found == g_cache.end() ? std::string{} : found->second;
}
} // namespace CloudTranslation
