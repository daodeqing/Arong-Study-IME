#include "tests/includes/test_framework.h"
#include "ai/chat_completions.h"
#include "cloud/sentence_translation.h"

TEST_CASE(sentence_translation_requests_complete_sentence_instead_of_dictionary_gloss)
{
    const AiTranslation::Config config{"local", "http://127.0.0.1:8317/v1/chat/completions", "", "test"};
    const auto request = SentenceTranslation::detail::BuildRequest(config, "我今天很高兴。");
    REQUIRE_EQ(request["messages"][1]["content"].get<std::string>(), std::string("我今天很高兴。"));
    REQUIRE(request["messages"][0]["content"].get<std::string>().find("complete Chinese source") != std::string::npos);
    REQUIRE_EQ(request["stream"].get<bool>(), false);
    REQUIRE(request["max_tokens"].get<int>() == 2048);
}
TEST_CASE(sentence_translation_routed_deepseek_disables_reasoning_and_openai_uses_compatible_parameters)
{
    AiTranslation::Config routed{"local", "http://127.0.0.1:8317/v1/chat/completions", "", "cn/deepseek-v4.1-flash"};
    const auto request = SentenceTranslation::detail::BuildRequest(routed, "明天不去。");
    REQUIRE_EQ(request["thinking"]["type"].get<std::string>(), std::string("disabled"));
    AiTranslation::Config reasoning{"openai", "https://example.invalid/v1/chat/completions", "", "gpt-5"};
    const auto openai = SentenceTranslation::detail::BuildRequest(reasoning, "两杯咖啡。");
    REQUIRE(openai.contains("max_completion_tokens"));
    REQUIRE(!openai.contains("max_tokens"));
    REQUIRE(!openai.contains("temperature"));
    REQUIRE(openai.contains("reasoning_effort"));
}

TEST_CASE(sentence_translation_rejects_empty_chinese_numeric_and_oversized_answers)
{
    REQUIRE_EQ(SentenceTranslation::detail::ParseResult("  I am very happy today.  "),
               std::string("I am very happy today."));
    REQUIRE(SentenceTranslation::detail::ParseResult("我今天很高兴。").empty());
    REQUIRE(SentenceTranslation::detail::ParseResult("1234").empty());
    REQUIRE(SentenceTranslation::detail::ParseResult("").empty());
    REQUIRE(SentenceTranslation::detail::ParseResult(std::string(4097, 'x')).empty());
    REQUIRE_EQ(SentenceTranslation::detail::ParseResult(R"({"translation":"Hello."})"), std::string("Hello."));
}

TEST_CASE(sentence_translation_accepts_complete_answers_around_packet_and_total_limits)
{
    for (std::size_t units : {199u, 200u, 278u, 4096u})
    {
        const std::string translation(units, 'x');
        REQUIRE_EQ(SentenceTranslation::detail::ParseResult(translation), translation);
    }
    REQUIRE(SentenceTranslation::detail::ParseResult(std::string(4097, 'x')).empty());
}

TEST_CASE(sentence_translation_presets_cover_daily_academic_creative_and_custom_slots)
{
    const auto &presets = SentenceTranslation::BuiltinPromptPresets();
    REQUIRE_EQ(presets.size(), std::size_t{4});
    REQUIRE_EQ(std::string(presets[0].id), std::string("daily"));
    REQUIRE_EQ(std::string(presets[0].name), std::string("日常交流"));
    REQUIRE_EQ(std::string(presets[1].id), std::string("casual"));
    REQUIRE_EQ(std::string(presets[1].name), std::string("口语模式"));
    REQUIRE_EQ(std::string(presets[2].id), std::string("academic"));
    REQUIRE_EQ(std::string(presets[2].name), std::string("学术科研"));
    REQUIRE_EQ(std::string(presets[3].id), std::string("creative"));
    REQUIRE_EQ(std::string(presets[3].name), std::string("写作创作"));

    for (const char *valid : {"daily", "casual", "academic", "creative", "custom_1", "custom_2", "custom_3"})
        REQUIRE(SentenceTranslation::IsValidPromptId(valid));
    REQUIRE(!SentenceTranslation::IsValidPromptId("unknown"));

    AiAssistantConfig ai;
    ai.prompt_id = "daily";
    REQUIRE(SentenceTranslation::ResolveConfiguredPrompt(ai).find("natural conversational English") !=
            std::string::npos);
    ai.prompt_id = "casual";
    const auto casual = SentenceTranslation::ResolveConfiguredPrompt(ai);
    REQUIRE(casual.find("casual but grammatically correct") != std::string::npos);
    REQUIRE(casual.find("case of URLs, email addresses, code") != std::string::npos);
    const AiTranslation::Config casual_config{
        "local", "http://127.0.0.1:8317/v1/chat/completions", "", "test", "casual", casual};
    const auto casual_request = SentenceTranslation::detail::BuildRequest(casual_config, "Visit Example.com/Case");
    REQUIRE_EQ(casual_request["messages"][0]["content"].get<std::string>(), casual);
    REQUIRE_EQ(casual_request["messages"][1]["content"].get<std::string>(), std::string("Visit Example.com/Case"));
    REQUIRE_EQ(SentenceTranslation::detail::ParseResult("hey, see Example.com/Case"),
               std::string("hey, see Example.com/Case"));
    ai.prompt_id = "academic";
    REQUIRE(SentenceTranslation::ResolveConfiguredPrompt(ai).find("precise academic English") != std::string::npos);
    ai.prompt_id = "creative";
    REQUIRE(SentenceTranslation::ResolveConfiguredPrompt(ai).find("imagery and voice") != std::string::npos);

    // Stock candidate JSON prompt in custom_1 falls back to daily translation prompt.
    ai.prompt_id = "custom_1";
    ai.prompt_custom_1 = AiAssistantConfig{}.prompt;
    REQUIRE(SentenceTranslation::ResolveConfiguredPrompt(ai).find("natural conversational English") !=
            std::string::npos);

    // User-written custom translation prompt is preserved.
    ai.prompt_id = "custom_2";
    ai.prompt_custom_2 = "Translate into concise British English.";
    REQUIRE_EQ(SentenceTranslation::ResolveConfiguredPrompt(ai),
               std::string("Translate into concise British English."));

    TranslationConfig snapshot;
    snapshot.ai = {"local",
                   "http://127.0.0.1:8317/v1/chat/completions",
                   "",
                   "workbuddy-intl/deepseek-v4.1-flash",
                   "academic",
                   SentenceTranslation::ResolveConfiguredPrompt([] {
                       AiAssistantConfig c;
                       c.prompt_id = "academic";
                       return c;
                   }())};
    const auto translated_cfg = AiTranslation::FromConfiguredTranslation(snapshot);
    const auto request = SentenceTranslation::detail::BuildRequest(translated_cfg, "该结果提示两者可能相关。");
    REQUIRE(request["messages"][0]["content"].get<std::string>().find("precise academic English") != std::string::npos);
}

TEST_CASE(sentence_translation_strips_reasoning_tags_before_parsing)
{
    REQUIRE_EQ(SentenceTranslation::detail::ParseResult("<think>先分析句子意思</think>\nI am very happy today."),
               std::string("I am very happy today."));
    REQUIRE_EQ(SentenceTranslation::detail::ParseResult("<think>Let me translate this.</think>\nI am happy."),
               std::string("I am happy."));
    REQUIRE(SentenceTranslation::detail::ParseResult("<think>unclosed reasoning").empty());
    REQUIRE(SentenceTranslation::detail::ParseResult("<think>only thinking</think>\n   ").empty());
    REQUIRE_EQ(SentenceTranslation::detail::ParseResult(R"(<think>思考</think>{"translation":"Hello world."})"),
               std::string("Hello world."));
    REQUIRE_EQ(SentenceTranslation::detail::ParseResult(
                   "<think>reasoning</think>\n```json\n{\"translation\":\"Good morning.\"}\n```"),
               std::string("Good morning."));
}

TEST_CASE(chat_completions_accepts_null_and_case_insensitive_stop_or_end_turn)
{
    const auto accepted_null =
        ChatCompletions::detail::ParseContent(R"({"choices":[{"finish_reason":null,"message":{"content":"Hello."}}]})");
    REQUIRE(accepted_null.has_value());
    REQUIRE_EQ(*accepted_null, std::string("Hello."));

    for (const char *reason : {"stop", "STOP", "Stop", "end_turn", "END_TURN", "End_Turn"})
    {
        const std::string body =
            std::string(R"({"choices":[{"finish_reason":")") + reason + R"(","message":{"content":"Accepted."}}]})";
        const auto parsed = ChatCompletions::detail::ParseContent(body);
        REQUIRE(parsed.has_value());
        REQUIRE_EQ(*parsed, std::string("Accepted."));
    }

    const auto omitted = ChatCompletions::detail::ParseContent(R"({"choices":[{"message":{"content":"Legacy."}}]})");
    REQUIRE(omitted.has_value());
    REQUIRE_EQ(*omitted, std::string("Legacy."));

    for (const char *rejected_json :
         {R"({"choices":[{"finish_reason":"length","message":{"content":"Partial"}}]})",
          R"({"choices":[{"finish_reason":"content_filter","message":{"content":"Filtered"}}]})",
          R"({"choices":[{"finish_reason":"tool_calls","message":{"content":"Tool"}}]})",
          R"({"choices":[{"finish_reason":"","message":{"content":"Empty"}}]})",
          R"({"choices":[{"finish_reason":0,"message":{"content":"Numeric"}}]})"})
    {
        REQUIRE(!ChatCompletions::detail::ParseContent(rejected_json).has_value());
    }
}

TEST_CASE(sentence_translation_normalizes_cache_keys_and_counts_han_chars)
{
    using SentenceTranslation::detail::CountHanChars;
    using SentenceTranslation::detail::NormalizeCacheKey;

    REQUIRE_EQ(NormalizeCacheKey("  今天天气真好。 "), std::string("今天天气真好"));
    REQUIRE_EQ(NormalizeCacheKey("\xE3\x80\x80今天天气真好 .\xE3\x80\x82\xE3\x80\x80"), std::string("今天天气真好"));
    REQUIRE_EQ(NormalizeCacheKey("今天天气真好？"), std::string("今天天气真好？"));
    REQUIRE_EQ(NormalizeCacheKey("今天天气真好！"), std::string("今天天气真好！"));
    REQUIRE_EQ(NormalizeCacheKey("   "), std::string());

    REQUIRE_EQ(CountHanChars(""), std::size_t{0});
    REQUIRE_EQ(CountHanChars("hello CPU"), std::size_t{0});
    REQUIRE_EQ(CountHanChars("你"), std::size_t{1});
    REQUIRE_EQ(CountHanChars("你API"), std::size_t{1});
    REQUIRE_EQ(CountHanChars("你好"), std::size_t{2});
    REQUIRE_EQ(CountHanChars("你好CPU。"), std::size_t{2});

    const AiTranslation::Config defaults{};
    REQUIRE_EQ(defaults.connect_timeout_ms, 2500);
    REQUIRE_EQ(defaults.request_timeout_ms, 15000);
}
