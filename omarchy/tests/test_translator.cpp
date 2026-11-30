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

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_translator passed\n";
    return EXIT_SUCCESS;
}
