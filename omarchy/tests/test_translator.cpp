#include "core/translator.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace {

int g_failures = 0;

void Expect(bool cond, const char *expr, int line) {
    if (!cond) {
        std::cerr << "FAIL at line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define EXPECT(expr) Expect(static_cast<bool>(expr), #expr, __LINE__)

} // namespace

int main() {
    using namespace arong_study;

    // 1. Request body generation (OpenAI reasoning vs DeepSeek vs standard)
    {
        Config openai_cfg;
        openai_cfg.provider = "openai";
        openai_cfg.model = "gpt-5-mini";
        const auto body = SentenceTranslator::BuildRequestBody(openai_cfg, "你好世界");
        EXPECT(body.contains("max_completion_tokens"));
        EXPECT(body.at("max_completion_tokens").get<int>() <= 1536);
        EXPECT(!body.contains("max_tokens"));
        EXPECT(body.at("reasoning_effort") == "low");
        EXPECT(!body.contains("temperature"));
    }
    {
        Config ds_cfg;
        ds_cfg.provider = "deepseek";
        ds_cfg.model = "deepseek-chat";
        const auto body = SentenceTranslator::BuildRequestBody(ds_cfg, "你好世界");
        EXPECT(body.contains("max_tokens"));
        EXPECT(body.at("max_tokens").get<int>() <= 1024);
        EXPECT(body.at("temperature") == 0.0);
        EXPECT(body.at("thinking").at("type") == "disabled");
    }

    // 2. Response parsing & markdown/JSON stripping & finish_reason rejection
    {
        const std::string ok_resp =
            R"({"choices":[{"finish_reason":"stop","message":{"content":"```json\n{\"translation\":\"Good morning!\"}\n```"}}]})";
        const std::string content = SentenceTranslator::ExtractAssistantContent(ok_resp);
        EXPECT(SentenceTranslator::ParseTranslationText(content) == "Good morning!");

        const std::string truncated = R"({"choices":[{"finish_reason":"length","message":{"content":"Partial..."}}]})";
        EXPECT(SentenceTranslator::ExtractAssistantContent(truncated).empty());

        const std::string chinese_leak = "这是中文";
        EXPECT(SentenceTranslator::ParseTranslationText(chinese_leak).empty());
    }

    // 3. Offline async worker + debounce + LRU cache + immediate cancellation
    {
        std::atomic<int> transport_calls{0};
        std::atomic<bool> saw_cancel{false};

        HttpTransport mock_transport = [&](const std::string & /*endpoint*/, const std::string & /*token*/,
                                           const std::string &body_json, const Config & /*cfg*/,
                                           const std::function<bool()> &is_cancelled) -> std::optional<std::string> {
            const int call_no = transport_calls.fetch_add(1) + 1;
            if (body_json.find("取消测试") != std::string::npos) {
                for (int i = 0; i < 100; ++i) {
                    if (is_cancelled && is_cancelled()) {
                        saw_cancel.store(true);
                        return std::nullopt;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
            if (call_no < 0) {
                return std::nullopt;
            }
            return std::string(
                R"({"choices":[{"finish_reason":"stop","message":{"content":"The weather is nice today."}}]})");
        };

        SentenceTranslator translator(nullptr, mock_transport);
        Config cfg;
        cfg.endpoint = "http://127.0.0.1:8317/v1";
        cfg.model = "test-model";
        cfg.debounce_ms = 20;
        translator.UpdateConfig(cfg);
        translator.Start();

        std::mutex m;
        std::condition_variable cv;
        std::optional<TranslationResult> got;

        translator.Request(1, "今天天气不错", true, false, [&](TranslationResult r) {
            std::lock_guard lk(m);
            got = std::move(r);
            cv.notify_all();
        });

        {
            std::unique_lock lk(m);
            EXPECT(cv.wait_for(lk, std::chrono::seconds(2), [&] { return got.has_value(); }));
        }
        EXPECT(got->phase == TranslationPhase::Ready);
        EXPECT(got->translation == "The weather is nice today.");
        EXPECT(!got->cache_hit);
        EXPECT(transport_calls.load() == 1);

        // Second request for same sentence must hit LRU cache synchronously (0 extra transport calls)
        std::optional<TranslationResult> cached;
        translator.Request(2, "今天天气不错", false, false, [&](TranslationResult r) { cached = std::move(r); });
        EXPECT(cached.has_value());
        EXPECT(cached->cache_hit);
        EXPECT(cached->translation == "The weather is nice today.");
        EXPECT(transport_calls.load() == 1);

        // In-flight cancellation test
        translator.Request(3, "取消测试", true, false, [](TranslationResult) {});
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        translator.Cancel();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        EXPECT(saw_cancel.load());

        translator.Stop();
    }

    // 4. Config generation invalidation prevents old-config in-flight results from polluting cache or delivering
    {
        std::mutex gate_m;
        std::condition_variable gate_cv;
        bool in_first_call = false;
        bool release_first_call = false;
        std::atomic<int> calls{0};

        HttpTransport staged_transport =
            [&](const std::string & /*endpoint*/, const std::string & /*token*/, const std::string & /*body_json*/,
                const Config &cfg, const std::function<bool()> & /*is_cancelled*/) -> std::optional<std::string> {
            const int n = calls.fetch_add(1) + 1;
            if (n == 1) {
                {
                    std::lock_guard lk(gate_m);
                    in_first_call = true;
                }
                gate_cv.notify_all();
                std::unique_lock lk(gate_m);
                gate_cv.wait_for(lk, std::chrono::seconds(2), [&] { return release_first_call; });
                return std::string(
                    R"({"choices":[{"finish_reason":"stop","message":{"content":"Daily style output."}}]})");
            }
            if (cfg.prompt_id == "academic") {
                return std::string(
                    R"({"choices":[{"finish_reason":"stop","message":{"content":"Academic style output."}}]})");
            }
            return std::nullopt;
        };

        SentenceTranslator translator(nullptr, staged_transport);
        Config cfg;
        cfg.endpoint = "http://127.0.0.1:8317/v1";
        cfg.model = "test-model";
        cfg.prompt_id = "daily";
        cfg.debounce_ms = 0;
        translator.UpdateConfig(cfg);
        translator.Start();

        std::atomic<bool> old_delivered{false};
        translator.Request(1, "风格切换测试", true, false, [&](TranslationResult) { old_delivered.store(true); });

        {
            std::unique_lock lk(gate_m);
            EXPECT(gate_cv.wait_for(lk, std::chrono::seconds(2), [&] { return in_first_call; }));
        }

        // Change prompt while first request is in flight -> invalidates old generation
        cfg.prompt_id = "academic";
        translator.UpdateConfig(cfg);
        {
            std::lock_guard lk(gate_m);
            release_first_call = true;
        }
        gate_cv.notify_all();
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        EXPECT(!old_delivered.load());

        // Subsequent request must NOT get cached "Daily style output."; it must query transport with academic prompt
        std::mutex res_m;
        std::condition_variable res_cv;
        std::optional<TranslationResult> new_res;
        translator.Request(2, "风格切换测试", true, false, [&](TranslationResult r) {
            std::lock_guard lk(res_m);
            new_res = std::move(r);
            res_cv.notify_all();
        });
        {
            std::unique_lock lk(res_m);
            EXPECT(res_cv.wait_for(lk, std::chrono::seconds(2), [&] { return new_res.has_value(); }));
        }
        EXPECT(new_res->phase == TranslationPhase::Ready);
        EXPECT(!new_res->cache_hit);
        EXPECT(new_res->translation == "Academic style output.");
        EXPECT(calls.load() == 2);

        translator.Stop();
    }

    // 5. Coalesce immediate Enter request with identical in-flight work (no duplicate HTTP call)
    {
        std::mutex gate_m;
        std::condition_variable gate_cv;
        bool started = false;
        bool finish = false;
        std::atomic<int> calls{0};

        HttpTransport slow_transport =
            [&](const std::string & /*endpoint*/, const std::string & /*token*/, const std::string & /*body_json*/,
                const Config & /*cfg*/, const std::function<bool()> & /*is_cancelled*/) -> std::optional<std::string> {
            calls.fetch_add(1);
            {
                std::lock_guard lk(gate_m);
                started = true;
            }
            gate_cv.notify_all();
            std::unique_lock lk(gate_m);
            gate_cv.wait_for(lk, std::chrono::seconds(2), [&] { return finish; });
            return std::string(
                R"({"choices":[{"finish_reason":"stop","message":{"content":"Coalesced translation."}}]})");
        };

        SentenceTranslator translator(nullptr, slow_transport);
        Config cfg;
        cfg.endpoint = "http://127.0.0.1:8317/v1";
        cfg.model = "test-model";
        cfg.debounce_ms = 0;
        translator.UpdateConfig(cfg);
        translator.Start();

        std::atomic<bool> first_cb_called{false};
        translator.Request(10, "合并请求测试", true, false, [&](TranslationResult) { first_cb_called.store(true); });
        {
            std::unique_lock lk(gate_m);
            EXPECT(gate_cv.wait_for(lk, std::chrono::seconds(2), [&] { return started; }));
        }

        // Enter arrives for same revision & source while in flight
        std::mutex res_m;
        std::condition_variable res_cv;
        std::optional<TranslationResult> second_res;
        translator.Request(10, "合并请求测试", true, true, [&](TranslationResult r) {
            std::lock_guard lk(res_m);
            second_res = std::move(r);
            res_cv.notify_all();
        });

        {
            std::lock_guard lk(gate_m);
            finish = true;
        }
        gate_cv.notify_all();

        {
            std::unique_lock lk(res_m);
            EXPECT(res_cv.wait_for(lk, std::chrono::seconds(2), [&] { return second_res.has_value(); }));
        }
        EXPECT(calls.load() == 1);
        EXPECT(!first_cb_called.load());
        EXPECT(second_res->translation == "Coalesced translation.");

        translator.Stop();
    }

    // 6. Recompute CET vocabulary on cache hit after enabling sentence_vocabulary / attaching dictionary
    {
        CetDictionary dict;
        if (dict.Open(ARONG_TEST_CET_BIN)) {
            std::atomic<int> calls{0};
            HttpTransport vocab_transport =
                [&](const std::string & /*endpoint*/, const std::string & /*token*/, const std::string & /*body_json*/,
                    const Config & /*cfg*/,
                    const std::function<bool()> & /*is_cancelled*/) -> std::optional<std::string> {
                calls.fetch_add(1);
                return std::string(
                    R"({"choices":[{"finish_reason":"stop","message":{"content":"The abandoned abbreviations were analyzed thoroughly."}}]})");
            };

            SentenceTranslator translator(nullptr, vocab_transport);
            Config cfg;
            cfg.endpoint = "http://127.0.0.1:8317/v1";
            cfg.model = "test-model";
            cfg.sentence_vocabulary = false;
            cfg.debounce_ms = 0;
            translator.UpdateConfig(cfg);
            translator.Start();

            std::mutex res_m;
            std::condition_variable res_cv;
            std::optional<TranslationResult> r1;
            translator.Request(1, "词汇缓存测试", true, false, [&](TranslationResult r) {
                std::lock_guard lk(res_m);
                r1 = std::move(r);
                res_cv.notify_all();
            });
            {
                std::unique_lock lk(res_m);
                EXPECT(res_cv.wait_for(lk, std::chrono::seconds(2), [&] { return r1.has_value(); }));
            }
            EXPECT(r1->vocabulary.empty());
            EXPECT(calls.load() == 1);

            // Enable glosses & attach CET dict -> cache hit must populate vocabulary without new HTTP call
            cfg.sentence_vocabulary = true;
            translator.SetCetDictionary(&dict);
            translator.UpdateConfig(cfg);
            std::optional<TranslationResult> r2;
            translator.Request(2, "词汇缓存测试", false, false, [&](TranslationResult r) { r2 = std::move(r); });
            EXPECT(r2.has_value());
            EXPECT(r2->cache_hit);
            EXPECT(!r2->vocabulary.empty());
            EXPECT(calls.load() == 1);

            translator.Stop();
        }
    }

    // 7. High-frequency burst backpressure (50 rapid requests: in-flight <= 1, 100% stale drop)
    {
        std::atomic<int> active_calls{0};
        std::atomic<int> max_concurrent{0};
        std::atomic<int> transport_calls{0};
        HttpTransport slow_burst_transport =
            [&](const std::string & /*endpoint*/, const std::string & /*token*/, const std::string &body_json,
                const Config & /*cfg*/, const std::function<bool()> &is_cancelled) -> std::optional<std::string> {
            const int cur = active_calls.fetch_add(1) + 1;
            int prev_max = max_concurrent.load();
            while (cur > prev_max && !max_concurrent.compare_exchange_weak(prev_max, cur)) {
            }
            transport_calls.fetch_add(1);
            for (int i = 0; i < 40; ++i) {
                if (is_cancelled && is_cancelled()) {
                    active_calls.fetch_sub(1);
                    return std::nullopt;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            active_calls.fetch_sub(1);
            const auto pos = body_json.find("突发句");
            const std::string tag = pos != std::string::npos ? body_json.substr(pos, 16) : "final";
            if (tag.find("49") != std::string::npos) {
                return std::string(R"({"choices":[{"finish_reason":"stop","message":{"content":"Final burst."}}]})");
            }
            return std::string(R"({"choices":[{"finish_reason":"stop","message":{"content":"Stale burst."}}]})");
        };

        SentenceTranslator translator(nullptr, slow_burst_transport);
        Config cfg;
        cfg.endpoint = "http://127.0.0.1:8317/v1";
        cfg.model = "test-model";
        cfg.debounce_ms = 20;
        translator.UpdateConfig(cfg);
        translator.Start();

        std::mutex m;
        std::condition_variable cv;
        std::vector<TranslationResult> results;
        for (int i = 0; i < 50; ++i) {
            const std::uint64_t rev = static_cast<std::uint64_t>(i + 1);
            translator.Request(rev, "突发句" + std::to_string(i), false, false, [&](TranslationResult r) {
                std::lock_guard lk(m);
                results.push_back(std::move(r));
                cv.notify_all();
            });
        }
        {
            std::unique_lock lk(m);
            EXPECT(cv.wait_for(lk, std::chrono::seconds(3), [&] {
                return std::any_of(results.begin(), results.end(),
                                   [](const TranslationResult &r) { return r.revision == 50; });
            }));
        }
        EXPECT(max_concurrent.load() <= 1);
        EXPECT(transport_calls.load() <= 3);
        EXPECT(results.size() == 1);
        EXPECT(results.back().revision == 50);
        EXPECT(results.back().translation == "Final burst.");
        translator.Stop();
    }

    // 8. Normalized LRU cache (128 entries, trims whitespace & trailing period, preserves question/excl)
    {
        std::atomic<int> calls{0};
        HttpTransport cache_transport =
            [&](const std::string & /*endpoint*/, const std::string & /*token*/, const std::string &body_json,
                const Config & /*cfg*/, const std::function<bool()> & /*is_cancelled*/) -> std::optional<std::string> {
            const int n = calls.fetch_add(1) + 1;
            const std::string reply = (body_json.find("？") != std::string::npos)
                                          ? "Question form?"
                                          : ("Sentence " + std::to_string(n) + ".");
            return std::string(R"({"choices":[{"finish_reason":"stop","message":{"content":")" + reply + R"("}}]})");
        };

        SentenceTranslator translator(nullptr, cache_transport);
        Config cfg;
        cfg.endpoint = "http://127.0.0.1:8317/v1";
        cfg.model = "test-model";
        cfg.debounce_ms = 0;
        translator.UpdateConfig(cfg);
        translator.Start();

        std::mutex m;
        std::condition_variable cv;
        std::optional<TranslationResult> got;
        translator.Request(1, "今天天气真好", true, false, [&](TranslationResult r) {
            std::lock_guard lk(m);
            got = std::move(r);
            cv.notify_all();
        });
        {
            std::unique_lock lk(m);
            EXPECT(cv.wait_for(lk, std::chrono::seconds(2), [&] { return got.has_value(); }));
        }
        EXPECT(got->translation == "Sentence 1.");
        EXPECT(calls.load() == 1);

        // Whitespace and trailing period variants hit synchronously with caller's exact source echoed back
        std::optional<TranslationResult> hit1;
        translator.Request(2, " 今天天气真好。 ", false, false, [&](TranslationResult r) { hit1 = std::move(r); });
        EXPECT(hit1.has_value());
        EXPECT(hit1->cache_hit);
        EXPECT(hit1->source == " 今天天气真好。 ");
        EXPECT(hit1->translation == "Sentence 1.");
        EXPECT(calls.load() == 1);

        std::optional<TranslationResult> hit2;
        translator.Request(3, "今天天气真好.", false, false, [&](TranslationResult r) { hit2 = std::move(r); });
        EXPECT(hit2.has_value());
        EXPECT(hit2->cache_hit);
        EXPECT(calls.load() == 1);

        // Ending '?' must NOT hit the statement cache
        got.reset();
        translator.Request(4, "今天天气真好？", false, false, [&](TranslationResult r) {
            std::lock_guard lk(m);
            got = std::move(r);
            cv.notify_all();
        });
        {
            std::unique_lock lk(m);
            EXPECT(cv.wait_for(lk, std::chrono::seconds(2), [&] { return got.has_value(); }));
        }
        EXPECT(!got->cache_hit);
        EXPECT(got->translation == "Question form?");
        EXPECT(calls.load() == 2);

        // Verify LRU capacity > 32 (40 distinct short entries all stay cached)
        for (int i = 0; i < 40; ++i) {
            got.reset();
            const std::string src = "测试词条" + std::to_string(i);
            translator.Request(static_cast<std::uint64_t>(10 + i), src, true, false, [&](TranslationResult r) {
                std::lock_guard lk(m);
                got = std::move(r);
                cv.notify_all();
            });
            std::unique_lock lk(m);
            EXPECT(cv.wait_for(lk, std::chrono::seconds(2), [&] { return got.has_value(); }));
        }
        const int calls_before_recheck = calls.load();
        std::optional<TranslationResult> lru_check;
        translator.Request(100, "测试词条0", false, false, [&](TranslationResult r) { lru_check = std::move(r); });
        EXPECT(lru_check.has_value());
        EXPECT(lru_check->cache_hit);
        EXPECT(calls.load() == calls_before_recheck);
        translator.Stop();
    }

    // 9. Offline circuit breaker: 2 offline errors -> cooldown skips auto-preview, Enter & UpdateConfig bypass/reset
    {
        std::atomic<int> calls{0};
        std::atomic<bool> online{false};
        HttpTransport flaky_transport = [&](const std::string & /*endpoint*/, const std::string & /*token*/,
                                            const std::string & /*body_json*/, const Config & /*cfg*/,
                                            const std::function<bool()> & /*is_cancelled*/) -> HttpResponse {
            calls.fetch_add(1);
            if (!online.load()) {
                return {std::nullopt, TranslationPhase::Offline};
            }
            return {std::string(R"({"choices":[{"finish_reason":"stop","message":{"content":"Recovered online."}}]})")};
        };

        SentenceTranslator translator(nullptr, flaky_transport);
        Config cfg;
        cfg.endpoint = "http://127.0.0.1:8317/v1";
        cfg.model = "test-model";
        cfg.debounce_ms = 0;
        translator.UpdateConfig(cfg);
        translator.SetOfflineCooldownForTesting(std::chrono::milliseconds(150));
        translator.Start();

        std::mutex m;
        std::condition_variable cv;
        std::optional<TranslationResult> res;
        auto wait_result = [&](std::uint64_t rev, std::string src, bool immediate, bool retry) {
            res.reset();
            translator.Request(rev, std::move(src), immediate, retry, [&](TranslationResult r) {
                std::lock_guard lk(m);
                res = std::move(r);
                cv.notify_all();
            });
            std::unique_lock lk(m);
            EXPECT(cv.wait_for(lk, std::chrono::seconds(2), [&] { return res.has_value(); }));
        };

        wait_result(1, "断线一号", false, false);
        EXPECT(res->phase == TranslationPhase::Offline);
        EXPECT(!translator.IsCircuitBreakerOpen());
        EXPECT(calls.load() == 1);

        wait_result(2, "断线二号", false, false);
        EXPECT(res->phase == TranslationPhase::Offline);
        EXPECT(translator.IsCircuitBreakerOpen());
        EXPECT(calls.load() == 2);

        // Cooldown active: non-immediate auto-preview returns Offline synchronously with 0 transport calls
        std::optional<TranslationResult> blocked;
        translator.Request(3, "断线三号", false, false, [&](TranslationResult r) { blocked = std::move(r); });
        EXPECT(blocked.has_value());
        EXPECT(blocked->phase == TranslationPhase::Offline);
        EXPECT(calls.load() == 2);

        // Wait for 150ms cooldown expiry, then flip server online and verify recovery closes breaker
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
        online.store(true);
        wait_result(4, "恢复正常", false, false);
        EXPECT(res->phase == TranslationPhase::Ready);
        EXPECT(!translator.IsCircuitBreakerOpen());
        EXPECT(calls.load() == 3);

        // Open breaker again, then verify immediate/Enter & UpdateConfig both bypass/reset cooldown
        online.store(false);
        wait_result(5, "再断一号", false, false);
        wait_result(6, "再断二号", false, false);
        EXPECT(translator.IsCircuitBreakerOpen());
        online.store(true);
        wait_result(7, "回车探活", true, true);
        EXPECT(res->phase == TranslationPhase::Ready);
        EXPECT(!translator.IsCircuitBreakerOpen());

        online.store(false);
        wait_result(8, "三断一号", false, false);
        wait_result(9, "三断二号", false, false);
        EXPECT(translator.IsCircuitBreakerOpen());
        cfg.model = "updated-model";
        translator.UpdateConfig(cfg);
        EXPECT(!translator.IsCircuitBreakerOpen());

        translator.Stop();
    }

    // 10. Speculative pre-translation (D14): silent cache warm + 0ms Enter hit + in-flight promotion + cancel
    {
        std::atomic<int> calls{0};
        std::mutex gate_m;
        std::condition_variable gate_cv;
        bool started = false;
        bool finish = false;

        HttpTransport spec_transport = [&](const std::string & /*endpoint*/, const std::string & /*token*/,
                                           const std::string &body_json, const Config & /*cfg*/,
                                           const std::function<bool()> &is_cancelled) -> HttpResponse {
            calls.fetch_add(1);
            if (body_json.find("投机晋升") != std::string::npos) {
                {
                    std::lock_guard lk(gate_m);
                    started = true;
                }
                gate_cv.notify_all();
                std::unique_lock lk(gate_m);
                gate_cv.wait_for(lk, std::chrono::seconds(2), [&] { return finish; });
                return {std::string(
                    R"({"choices":[{"finish_reason":"stop","message":{"content":"Promoted in place."}}]})")};
            }
            if (body_json.find("投机取消") != std::string::npos) {
                for (int i = 0; i < 60; ++i) {
                    if (is_cancelled && is_cancelled()) {
                        return {std::nullopt};
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            }
            return {
                std::string(R"({"choices":[{"finish_reason":"stop","message":{"content":"Speculative ready."}}]})")};
        };

        SentenceTranslator translator(nullptr, spec_transport);
        Config cfg;
        cfg.endpoint = "http://127.0.0.1:8317/v1";
        cfg.model = "test-model";
        cfg.debounce_ms = 50;
        translator.UpdateConfig(cfg);
        translator.Start();

        // Warms cache silently -> subsequent Request hits synchronously with cache_hit=true and no extra HTTP
        translator.RequestSpeculative("投机预热词", std::chrono::milliseconds(10));
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        EXPECT(calls.load() == 1);

        std::optional<TranslationResult> hit;
        translator.Request(1, "投机预热词", true, false, [&](TranslationResult r) { hit = std::move(r); });
        EXPECT(hit.has_value());
        EXPECT(hit->cache_hit);
        EXPECT(hit->translation == "Speculative ready.");
        EXPECT(calls.load() == 1);

        // CancelSpeculative aborts stale speculative without side effects
        translator.RequestSpeculative("投机取消句", std::chrono::milliseconds(10));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        translator.CancelSpeculative();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));

        // In-flight speculative promoted in place when matching primary Request arrives -> 1 HTTP call total
        const int calls_before_promo = calls.load();
        translator.RequestSpeculative("投机晋升句", std::chrono::milliseconds(0));
        {
            std::unique_lock lk(gate_m);
            EXPECT(gate_cv.wait_for(lk, std::chrono::seconds(2), [&] { return started; }));
        }
        std::mutex res_m;
        std::condition_variable res_cv;
        std::optional<TranslationResult> promo_res;
        translator.Request(2, "投机晋升句", true, false, [&](TranslationResult r) {
            std::lock_guard lk(res_m);
            promo_res = std::move(r);
            res_cv.notify_all();
        });
        {
            std::lock_guard lk(gate_m);
            finish = true;
        }
        gate_cv.notify_all();
        {
            std::unique_lock lk(res_m);
            EXPECT(res_cv.wait_for(lk, std::chrono::seconds(2), [&] { return promo_res.has_value(); }));
        }
        EXPECT(promo_res->phase == TranslationPhase::Ready);
        EXPECT(promo_res->translation == "Promoted in place.");
        EXPECT(calls.load() == calls_before_promo + 1);

        translator.Stop();
    }

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_translator passed\n";
    return EXIT_SUCCESS;
}
