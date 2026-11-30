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
    EXPECT(!IsHttpOrHttpsUrl(""));

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_openai_url passed\n";
    return EXIT_SUCCESS;
}
