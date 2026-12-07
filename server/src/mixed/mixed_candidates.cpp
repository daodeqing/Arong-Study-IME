#include "mixed/mixed_candidates.h"
#include "mixed/english_abbreviations.h"

#include "engine/english/english_dictionary.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace
{
constexpr std::size_t kEnglishCandidateLimit = 5;

std::mutex g_mutex;
std::condition_variable g_cv;
std::thread g_worker;
std::atomic<bool> g_running{false};
std::atomic<uint64_t> g_generation{0};
MixedCandidates::Request g_latest_request;
std::string g_english_db_path;
MixedCandidates::ApplyCallback g_apply_callback;

// 英文词库只收小写字母；带大写的输入转小写去查，夹着别的字符就不查。
std::string EnglishPrefix(const std::string &input)
{
    std::string prefix;
    prefix.reserve(input.size());
    for (const unsigned char ch : input)
    {
        if (ch >= 'a' && ch <= 'z')
            prefix.push_back(static_cast<char>(ch));
        else if (ch >= 'A' && ch <= 'Z')
            prefix.push_back(static_cast<char>(ch + ('a' - 'A')));
        else
            return {};
    }
    return prefix;
}

bool IsStale(uint64_t generation)
{
    return !g_running || g_generation.load() != generation;
}

void WorkerLoop()
{
    // 英文库的建表由 EnglishIme 负责，这里只读。
    EnglishDictionary english_dictionary(g_english_db_path, false);
    uint64_t observed_generation = g_generation.load();

    while (g_running)
    {
        std::unique_lock lock(g_mutex);
        g_cv.wait(lock, [&] { return !g_running || g_generation.load() != observed_generation; });
        if (!g_running)
            break;

        observed_generation = g_generation.load();
        const MixedCandidates::Request request = g_latest_request;
        lock.unlock();

        if (request.input.empty() || !request.english)
            continue;

        MixedCandidates::Result result;
        const std::string prefix = EnglishPrefix(request.input);
        if (prefix.size() >= (std::max)(std::size_t{1}, request.english_min_prefix) ||
            !EnglishAbbreviations::Canonical(prefix).empty())
        {
            result.english = request.english_first_page_count > 1
                                 ? english_dictionary.query_mixed_prefix(prefix)
                                 : english_dictionary.query_prefix(prefix, kEnglishCandidateLimit);
        }
        const std::string abbreviation = EnglishAbbreviations::Canonical(prefix);
        if (!abbreviation.empty())
        {
            result.english.erase(std::remove_if(result.english.begin(), result.english.end(),
                                                [&](const WordItem &item) { return item.word == abbreviation; }),
                                 result.english.end());
            result.english.insert(result.english.begin(),
                                  WordItem(prefix, abbreviation, 0, CandidateSource::EnglishDictionary));
            if (prefix.size() < request.english_min_prefix)
                result.english.resize(1);
        }

        if (result.empty() || IsStale(observed_generation) || !g_apply_callback)
            continue;
        g_apply_callback(std::move(result), request.input, observed_generation);
    }
}
} // namespace

namespace MixedCandidates
{
void Start(const std::string &english_db_path, ApplyCallback apply_callback)
{
    if (g_running)
        return;
    g_english_db_path = english_db_path;
    g_apply_callback = std::move(apply_callback);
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
    g_apply_callback = {};
}

void OnInputChanged(Request request)
{
    {
        std::lock_guard lock(g_mutex);
        g_latest_request = std::move(request);
        g_generation.fetch_add(1);
    }
    g_cv.notify_one();
}

void Clear()
{
    OnInputChanged({});
}

bool IsCurrent(const std::string &input, uint64_t generation)
{
    std::lock_guard lock(g_mutex);
    return g_running && g_generation.load() == generation && g_latest_request.input == input;
}
} // namespace MixedCandidates
