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

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_translator passed\n";
    return EXIT_SUCCESS;
}
