#include "core/openai_url.h"

#include <cstdlib>
#include <iostream>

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
    using namespace arong_study::openai_url;

    EXPECT(NormalizeBaseUrl("  HTTP://127.0.0.1:8317/v1/  ") == "http://127.0.0.1:8317/v1");
    EXPECT(NormalizeBaseUrl("https://api.openai.com/v1/chat/completions") == "https://api.openai.com/v1");
    EXPECT(NormalizeBaseUrl("https://api.deepseek.com/models/") == "https://api.deepseek.com");
    EXPECT(NormalizeBaseUrl("https://example.com/v1/chat/completions?api-version=2024") ==
           "https://example.com/v1?api-version=2024");
    // Hostnames named "models" or "chat" must not be stripped as path suffixes
    EXPECT(NormalizeBaseUrl("http://models") == "http://models");
    EXPECT(NormalizeBaseUrl("http://models/") == "http://models");
    EXPECT(ChatCompletionsEndpoint("http://models") == "http://models/chat/completions");
    EXPECT(NormalizeBaseUrl("http://chat/completions") == "http://chat/completions");

    EXPECT(ChatCompletionsEndpoint("http://127.0.0.1:8317/v1") == "http://127.0.0.1:8317/v1/chat/completions");
    EXPECT(ChatCompletionsEndpoint("https://api.openai.com/v1/chat/completions") ==
           "https://api.openai.com/v1/chat/completions");
    EXPECT(ModelsEndpoint("https://api.openai.com/v1/") == "https://api.openai.com/v1/models");

    EXPECT(IsLoopbackUrl("http://127.0.0.1:8317/v1/chat/completions"));
    EXPECT(IsLoopbackUrl("http://localhost:11434/v1"));
    EXPECT(IsLoopbackUrl("http://[::1]:8080/v1"));
    EXPECT(!IsLoopbackUrl("https://api.openai.com/v1"));
    EXPECT(!IsLoopbackUrl("http://user@127.0.0.1:8317/v1"));
    EXPECT(!IsLoopbackUrl("ftp://127.0.0.1/v1"));

    EXPECT(IsHttpOrHttpsUrl("https://api.deepseek.com/chat/completions"));
    EXPECT(IsHttpOrHttpsUrl("http://127.0.0.1:8317/v1/chat/completions"));
    EXPECT(!IsHttpOrHttpsUrl("file:///etc/passwd"));
    EXPECT(!IsHttpOrHttpsUrl("http://user:pass@example.com/v1"));
    EXPECT(!IsHttpOrHttpsUrl("http://127.0.0.1:8317/v1\nX-Inject: 1"));
    EXPECT(!IsHttpOrHttpsUrl("http://127.0.0.1:99999/v1"));
    EXPECT(!IsHttpOrHttpsUrl(""));

    EXPECT(HasControlChars("abc\ndef"));
    EXPECT(HasControlChars("abc\rdef"));
    EXPECT(!HasControlChars("  https://api.openai.com/v1  "));

    EXPECT(HasBareOriginPath("http://127.0.0.1:11434"));
    EXPECT(HasBareOriginPath("http://127.0.0.1:11434/"));
    EXPECT(!HasBareOriginPath("http://127.0.0.1:11434/v1"));
    EXPECT(StripQueryForDisplay("https://example.com/v1/models?api-version=1#frag") == "https://example.com/v1/models");

    EXPECT(IsDirectLocalUrl("http://127.0.0.1:8317/v1"));
    EXPECT(IsDirectLocalUrl("http://192.168.1.15:11434/v1"));
    EXPECT(IsDirectLocalUrl("http://10.0.0.8:8080/v1"));
    EXPECT(IsDirectLocalUrl("http://172.16.4.2:8080/v1"));
    EXPECT(IsDirectLocalUrl("http://100.100.100.100:8317/v1"));
    EXPECT(IsDirectLocalUrl("http://ollama-box:11434/v1"));
    EXPECT(IsDirectLocalUrl("https://my-node.tail1234.ts.net/v1"));
    EXPECT(IsDirectLocalUrl("http://gateway.local:8080/v1"));
    EXPECT(IsDirectLocalUrl("http://[fd12:3456:789a::1]:8080/v1"));
    EXPECT(!IsDirectLocalUrl("https://api.openai.com/v1"));
    EXPECT(!IsDirectLocalUrl("https://172.32.0.1/v1"));
    EXPECT(!IsDirectLocalUrl("https://100.128.0.1/v1"));

    EXPECT(ShouldBypassProxy("http://127.0.0.1:8317/v1", "system"));
    EXPECT(ShouldBypassProxy("http://192.168.1.50:8317/v1", "system"));
    EXPECT(ShouldBypassProxy("https://my-node.ts.net/v1", "system"));
    EXPECT(!ShouldBypassProxy("https://api.openai.com/v1", "system"));
    EXPECT(ShouldBypassProxy("https://api.openai.com/v1", "none"));
    EXPECT(ShouldBypassProxy("http://127.0.0.1:8317/v1", "custom"));
    EXPECT(!ShouldBypassProxy("http://192.168.1.50:8317/v1", "custom"));

    EXPECT(InferProviderFromBaseUrl("http://127.0.0.1:8317/v1") == "local");
    EXPECT(InferProviderFromBaseUrl("https://api.openai.com/v1") == "openai");
    EXPECT(InferProviderFromBaseUrl("https://api.deepseek.com/v1") == "deepseek");
    EXPECT(InferProviderFromBaseUrl("https://api.siliconflow.cn/v1") == "siliconflow");
    EXPECT(InferProviderFromBaseUrl("https://api.groq.com/openai/v1") == "groq");
    EXPECT(InferProviderFromBaseUrl("http://192.168.1.50:8317/v1") == "custom");
    EXPECT(InferProviderFromBaseUrl("https://llm.example.org/v1") == "custom");

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_openai_url passed\n";
    return EXIT_SUCCESS;
}
