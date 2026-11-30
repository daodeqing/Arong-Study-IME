#include "tests/includes/test_framework.h"

#include "ai/reasoning_strip.h"

#include <string>

TEST_CASE(AiReasoningStripRemovesCompleteAndUnclosedThinkBlocks)
{
    REQUIRE_EQ(AiReasoning::Strip("<think>internal thought</think>\nHello world."), std::string("Hello world."));
    REQUIRE_EQ(AiReasoning::Strip("<think>a</think><think>b</think>Answer"), std::string("Answer"));
    REQUIRE_EQ(AiReasoning::Strip("<think>truncated reasoning"), std::string(""));
    REQUIRE_EQ(AiReasoning::Strip("Prefix<think>truncated"), std::string("Prefix"));
    REQUIRE_EQ(AiReasoning::Strip("<think>only thought</think>\n  \t\r\n"), std::string(""));
    REQUIRE_EQ(AiReasoning::Strip("Plain answer"), std::string("Plain answer"));
    REQUIRE_EQ(AiReasoning::Strip(""), std::string(""));
    REQUIRE_EQ(AiReasoning::Strip("<think>x</think>\n<tag>keep</tag>"), std::string("<tag>keep</tag>"));
}
