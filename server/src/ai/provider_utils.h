#pragma once

#include <string>
#include <string_view>

namespace AiProviderUtils
{
enum class ChatVendor
{
    Other,
    DeepSeek,
    SiliconFlow,
    Groq,
    OpenAI
};

inline std::string NormalizeProviderId(std::string_view provider)
{
    std::string result(provider);
    for (char &ch : result)
    {
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    }
    return result;
}

inline bool IsValidThinkingLevel(std::string_view level)
{
    return level == "disabled" || level == "low" || level == "high" || level == "max";
}

inline ChatVendor VendorFromChatEndpoint(std::string_view endpoint)
{
    // scheme://[user[:pass]@]host[:port]/path - only the host identifies the vendor.
    const size_t scheme = endpoint.find("://");
    if (scheme == std::string_view::npos)
        return ChatVendor::Other;
    std::string_view rest = endpoint.substr(scheme + 3);
    const size_t path = rest.find('/');
    if (path != std::string_view::npos)
        rest = rest.substr(0, path);
    const size_t at = rest.rfind('@');
    if (at != std::string_view::npos)
        rest = rest.substr(at + 1);
    const size_t colon = rest.find(':');
    if (colon != std::string_view::npos)
        rest = rest.substr(0, colon);
    const std::string host = NormalizeProviderId(rest);
    const auto owned_by = [&host](std::string_view domain) {
        return host == domain ||
               (host.size() > domain.size() && host.compare(host.size() - domain.size(), domain.size(), domain) == 0 &&
                host[host.size() - domain.size() - 1] == '.');
    };
    if (owned_by("deepseek.com"))
        return ChatVendor::DeepSeek;
    if (owned_by("siliconflow.cn"))
        return ChatVendor::SiliconFlow;
    if (owned_by("groq.com"))
        return ChatVendor::Groq;
    if (owned_by("openai.com"))
        return ChatVendor::OpenAI;
    return ChatVendor::Other;
}

inline ChatVendor VendorForRequest(std::string_view provider, std::string_view endpoint)
{
    const ChatVendor actual = VendorFromChatEndpoint(endpoint);
    if (actual != ChatVendor::Other)
        return actual;
    const bool has_endpoint = endpoint.find("://") != std::string_view::npos;
    if (has_endpoint)
        return ChatVendor::Other;
    const std::string id = NormalizeProviderId(provider);
    if (id == "deepseek")
        return ChatVendor::DeepSeek;
    if (id == "siliconflow")
        return ChatVendor::SiliconFlow;
    if (id == "groq")
        return ChatVendor::Groq;
    if (id == "openai")
        return ChatVendor::OpenAI;
    return ChatVendor::Other;
}

inline bool UsesDeepSeekThinking(std::string_view provider, std::string_view level)
{
    return NormalizeProviderId(provider) == "deepseek" && IsValidThinkingLevel(level) && level != "disabled";
}

inline bool UsesDeepSeekThinking(std::string_view provider, std::string_view endpoint, std::string_view level)
{
    return VendorForRequest(provider, endpoint) == ChatVendor::DeepSeek && IsValidThinkingLevel(level) &&
           level != "disabled";
}

inline bool IsPlaceholderToken(std::string_view token)
{
    if (token.empty())
        return true;
    if (token.front() == '<' && token.back() == '>')
        return true;
    return token.find("FAKESECRET_") == 0;
}

inline std::string UsableToken(std::string_view token)
{
    return IsPlaceholderToken(token) ? std::string() : std::string(token);
}
} // namespace AiProviderUtils
