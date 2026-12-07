#include "ai/provider_utils.h"
#include "tests/includes/test_framework.h"

TEST_CASE(normalize_provider_id_lowercases_ascii)
{
    REQUIRE_EQ(AiProviderUtils::NormalizeProviderId(""), std::string(""));
    REQUIRE_EQ(AiProviderUtils::NormalizeProviderId("DeepSeek"), std::string("deepseek"));
    REQUIRE_EQ(AiProviderUtils::NormalizeProviderId("OpenAI-v1_Custom"), std::string("openai-v1_custom"));
}

TEST_CASE(is_valid_thinking_level_matches_whitelist)
{
    REQUIRE(AiProviderUtils::IsValidThinkingLevel("disabled"));
    REQUIRE(AiProviderUtils::IsValidThinkingLevel("low"));
    REQUIRE(AiProviderUtils::IsValidThinkingLevel("high"));
    REQUIRE(AiProviderUtils::IsValidThinkingLevel("max"));
    REQUIRE(!AiProviderUtils::IsValidThinkingLevel(""));
    REQUIRE(!AiProviderUtils::IsValidThinkingLevel("medium"));
    REQUIRE(!AiProviderUtils::IsValidThinkingLevel("LOW"));
}

TEST_CASE(vendor_from_chat_endpoint_identifies_owned_hosts_only)
{
    using AiProviderUtils::ChatVendor;
    REQUIRE(AiProviderUtils::VendorFromChatEndpoint("https://api.deepseek.com/v1/chat/completions") ==
            ChatVendor::DeepSeek);
    REQUIRE(AiProviderUtils::VendorFromChatEndpoint("https://user:pass@DEEPSEEK.COM:443/chat") == ChatVendor::DeepSeek);
    REQUIRE(AiProviderUtils::VendorFromChatEndpoint("https://api.siliconflow.cn/v1/chat/completions") ==
            ChatVendor::SiliconFlow);
    REQUIRE(AiProviderUtils::VendorFromChatEndpoint("https://api.groq.com/openai/v1/chat/completions") ==
            ChatVendor::Groq);
    REQUIRE(AiProviderUtils::VendorFromChatEndpoint("https://api.openai.com/v1/chat/completions") ==
            ChatVendor::OpenAI);
    REQUIRE(AiProviderUtils::VendorFromChatEndpoint("https://evildeepseek.com/v1/chat/completions") ==
            ChatVendor::Other);
    REQUIRE(AiProviderUtils::VendorFromChatEndpoint("http://127.0.0.1:8317/v1/chat/completions") == ChatVendor::Other);
    REQUIRE(AiProviderUtils::VendorFromChatEndpoint("deepseek.com/v1") == ChatVendor::Other);
}

TEST_CASE(vendor_for_request_uses_endpoint_then_provider_id)
{
    using AiProviderUtils::ChatVendor;
    REQUIRE(AiProviderUtils::VendorForRequest("openai", "https://api.deepseek.com/v1/chat/completions") ==
            ChatVendor::DeepSeek);
    REQUIRE(AiProviderUtils::VendorForRequest("deepseek", "https://proxy.example.com/v1/chat/completions") ==
            ChatVendor::Other);
    REQUIRE(AiProviderUtils::VendorForRequest("DeepSeek", "") == ChatVendor::DeepSeek);
    REQUIRE(AiProviderUtils::VendorForRequest("SiliconFlow", "not-a-url") == ChatVendor::SiliconFlow);
    REQUIRE(AiProviderUtils::VendorForRequest("Groq", "") == ChatVendor::Groq);
    REQUIRE(AiProviderUtils::VendorForRequest("OpenAI", "") == ChatVendor::OpenAI);
    REQUIRE(AiProviderUtils::VendorForRequest("local", "") == ChatVendor::Other);
}

TEST_CASE(uses_deepseek_thinking_requires_deepseek_and_enabled_level)
{
    REQUIRE(AiProviderUtils::UsesDeepSeekThinking("DeepSeek", "low"));
    REQUIRE(AiProviderUtils::UsesDeepSeekThinking("deepseek", "max"));
    REQUIRE(!AiProviderUtils::UsesDeepSeekThinking("deepseek", "disabled"));
    REQUIRE(!AiProviderUtils::UsesDeepSeekThinking("deepseek", "invalid"));
    REQUIRE(!AiProviderUtils::UsesDeepSeekThinking("openai", "low"));

    REQUIRE(AiProviderUtils::UsesDeepSeekThinking("local", "https://api.deepseek.com/v1/chat/completions", "high"));
    REQUIRE(!AiProviderUtils::UsesDeepSeekThinking("deepseek", "http://127.0.0.1:8317/v1/chat/completions", "high"));
    REQUIRE(!AiProviderUtils::UsesDeepSeekThinking("deepseek", "", "disabled"));
}

TEST_CASE(placeholder_tokens_are_filtered_from_usable_tokens)
{
    REQUIRE(AiProviderUtils::IsPlaceholderToken(""));
    REQUIRE(AiProviderUtils::IsPlaceholderToken("<api_key>"));
    REQUIRE(AiProviderUtils::IsPlaceholderToken("FAKESECRET_test_123"));
    REQUIRE(!AiProviderUtils::IsPlaceholderToken("sk-real-secret"));
    REQUIRE(!AiProviderUtils::IsPlaceholderToken("<unclosed"));

    REQUIRE_EQ(AiProviderUtils::UsableToken(""), std::string(""));
    REQUIRE_EQ(AiProviderUtils::UsableToken("<token>"), std::string(""));
    REQUIRE_EQ(AiProviderUtils::UsableToken("FAKESECRET_000"), std::string(""));
    REQUIRE_EQ(AiProviderUtils::UsableToken("sk-real-secret"), std::string("sk-real-secret"));
}
