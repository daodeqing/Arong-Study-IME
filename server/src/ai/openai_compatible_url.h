#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <utility>

namespace OpenAiCompatibleUrl
{
inline std::string Trim(std::string value)
{
    const auto non_space = [](unsigned char ch) { return !std::isspace(ch); };
    const auto begin = std::find_if(value.begin(), value.end(), non_space);
    const auto end = std::find_if(value.rbegin(), value.rend(), non_space).base();
    return begin < end ? std::string(begin, end) : std::string();
}

inline bool EndsWith(const std::string &value, const std::string &suffix)
{
    return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

inline std::string NormalizeBaseUrl(std::string value)
{
    value = Trim(std::move(value));
    const std::size_t scheme_end = value.find("://");
    if (scheme_end != std::string::npos)
    {
        std::transform(value.begin(), value.begin() + static_cast<std::ptrdiff_t>(scheme_end), value.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    }
    const std::size_t suffix_at = value.find_first_of("?#");
    std::string path = value.substr(0, suffix_at);
    const std::string query = suffix_at == std::string::npos ? std::string() : value.substr(suffix_at);
    while (!path.empty() && path.back() == '/')
        path.pop_back();
    for (const std::string suffix : {"/chat/completions", "/models"})
    {
        if (EndsWith(path, suffix))
        {
            path.resize(path.size() - suffix.size());
            break;
        }
    }
    while (!path.empty() && path.back() == '/')
        path.pop_back();
    return path + query;
}

inline std::string Endpoint(const std::string &base_url, const std::string &path_suffix)
{
    const std::string base = NormalizeBaseUrl(base_url);
    if (base.empty())
        return {};
    const std::size_t suffix_at = base.find_first_of("?#");
    const std::string path = base.substr(0, suffix_at);
    const std::string query = suffix_at == std::string::npos ? std::string() : base.substr(suffix_at);
    return path + path_suffix + query;
}

inline std::string ChatCompletionsEndpoint(const std::string &base_url)
{
    return Endpoint(base_url, "/chat/completions");
}

inline std::string ModelsEndpoint(const std::string &base_url)
{
    return Endpoint(base_url, "/models");
}

inline bool ParsePort(const std::string &port)
{
    if (port.empty() || port.size() > 5)
        return false;
    int value = 0;
    for (unsigned char ch : port)
    {
        if (!std::isdigit(ch))
            return false;
        value = value * 10 + (ch - '0');
    }
    return value >= 1 && value <= 65535;
}

inline bool ParseHttpHost(const std::string &url, std::string &host_out)
{
    host_out.clear();
    if (url.empty())
        return false;
    for (unsigned char ch : url)
    {
        if (ch <= 0x20 || ch == 0x7F)
            return false;
    }

    const std::size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos)
        return false;
    std::string scheme = url.substr(0, scheme_end);
    std::transform(scheme.begin(), scheme.end(), scheme.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (scheme != "http" && scheme != "https")
        return false;

    const std::size_t authority_begin = scheme_end + 3;
    const std::size_t authority_end = url.find_first_of("/?#", authority_begin);
    const std::string authority = url.substr(authority_begin, authority_end - authority_begin);
    if (authority.empty() || authority.find('@') != std::string::npos)
        return false;

    std::string host;
    if (authority.front() == '[')
    {
        const std::size_t close = authority.find(']');
        if (close == std::string::npos || close <= 1)
            return false;
        const std::string inner = authority.substr(1, close - 1);
        for (unsigned char ch : inner)
        {
            if (!std::isxdigit(ch) && ch != ':' && ch != '.')
                return false;
        }
        if (close + 1 < authority.size())
        {
            if (authority[close + 1] != ':' || !ParsePort(authority.substr(close + 2)))
                return false;
        }
        host = authority.substr(0, close + 1);
    }
    else
    {
        const std::size_t colon = authority.find(':');
        if (colon != std::string::npos)
        {
            if (authority.find(':', colon + 1) != std::string::npos)
                return false;
            if (!ParsePort(authority.substr(colon + 1)))
                return false;
        }
        host = authority.substr(0, colon);
        if (host.empty() || host.front() == '.' || host.back() == '.')
            return false;
        for (unsigned char ch : host)
        {
            if (!std::isalnum(ch) && ch != '.' && ch != '-' && ch != '_')
                return false;
        }
    }

    std::transform(host.begin(), host.end(), host.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    host_out = std::move(host);
    return true;
}

inline bool IsHttpUrl(const std::string &url)
{
    std::string host;
    return ParseHttpHost(url, host);
}

inline bool IsHttpsUrl(const std::string &url)
{
    std::string host;
    if (!ParseHttpHost(url, host))
        return false;
    const std::size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos)
        return false;
    std::string scheme = url.substr(0, scheme_end);
    std::transform(scheme.begin(), scheme.end(), scheme.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return scheme == "https";
}

inline bool IsLoopbackUrl(const std::string &url)
{
    std::string host;
    if (!ParseHttpHost(url, host))
        return false;
    return host == "localhost" || host == "127.0.0.1" || host == "[::1]";
}

inline bool ParseIpv4(const std::string &host, int (&octets)[4])
{
    int part = 0;
    std::size_t pos = 0;
    while (pos < host.size() && part < 4)
    {
        const std::size_t dot = host.find('.', pos);
        const std::string token = host.substr(pos, dot == std::string::npos ? std::string::npos : dot - pos);
        if (token.empty() || token.size() > 3)
            return false;
        int value = 0;
        for (unsigned char ch : token)
        {
            if (!std::isdigit(ch))
                return false;
            value = value * 10 + (ch - '0');
        }
        if (value < 0 || value > 255)
            return false;
        octets[part++] = value;
        if (dot == std::string::npos)
            return part == 4;
        if (part == 4)
            return false;
        pos = dot + 1;
        if (pos == host.size())
            return false;
    }
    return false;
}

inline bool IsDirectLocalUrl(const std::string &url)
{
    std::string host;
    if (!ParseHttpHost(url, host))
        return false;
    if (host == "localhost" || host == "127.0.0.1" || host == "[::1]")
        return true;
    if (host.front() == '[')
    {
        const std::string inner = host.substr(1, host.size() - 2);
        if (inner == "::1")
            return true;
        if (inner.rfind("fe8", 0) == 0 || inner.rfind("fe9", 0) == 0 || inner.rfind("fea", 0) == 0 ||
            inner.rfind("feb", 0) == 0)
            return true;
        if (inner.rfind("fc", 0) == 0 || inner.rfind("fd", 0) == 0)
            return true;
        return false;
    }
    // Single-label hostnames (e.g. ollama-box, lan-host) match Windows <local> bypass rules.
    if (host.find('.') == std::string::npos)
        return true;
    if (EndsWith(host, ".local") || EndsWith(host, ".lan") || EndsWith(host, ".internal") || EndsWith(host, ".ts.net"))
        return true;
    int octets[4] = {};
    if (ParseIpv4(host, octets))
    {
        const int a = octets[0];
        const int b = octets[1];
        if (a == 127 || a == 10)
            return true;
        if (a == 172 && b >= 16 && b <= 31)
            return true;
        if (a == 192 && b == 168)
            return true;
        if (a == 169 && b == 254)
            return true;
        // RFC 6598 CGNAT / Tailscale IPv4 range (100.64.0.0/10)
        if (a == 100 && b >= 64 && b <= 127)
            return true;
    }
    return false;
}

// Allows https:// everywhere, and plaintext http:// only for direct local/LAN/Tailscale hosts.
inline bool IsAllowedEndpointUrl(const std::string &url)
{
    if (!IsHttpUrl(url))
        return false;
    return IsHttpsUrl(url) || IsDirectLocalUrl(url);
}

inline std::string RedactSecretText(const std::string &text, const std::string &token = {})
{
    std::string out = text;
    const std::string key = Trim(token);
    if (!key.empty())
    {
        std::size_t pos = 0;
        while ((pos = out.find(key, pos)) != std::string::npos)
        {
            out.replace(pos, key.size(), "[REDACTED]");
            pos += 10;
        }
    }
    for (std::size_t pos = 0; pos < out.size();)
    {
        if (pos + 7 <= out.size())
        {
            std::string prefix = out.substr(pos, 7);
            std::transform(prefix.begin(), prefix.end(), prefix.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (prefix == "bearer ")
            {
                std::size_t tok_start = pos + 7;
                while (tok_start < out.size() && out[tok_start] == ' ')
                    ++tok_start;
                std::size_t tok_end = tok_start;
                while (tok_end < out.size() && !std::isspace(static_cast<unsigned char>(out[tok_end])) &&
                       out[tok_end] != '"' && out[tok_end] != '\'' && out[tok_end] != ',' && out[tok_end] != ';')
                    ++tok_end;
                if (tok_end > tok_start)
                {
                    out.replace(tok_start, tok_end - tok_start, "[REDACTED]");
                    pos = tok_start + 10;
                    continue;
                }
            }
        }
        ++pos;
    }
    return out;
}
} // namespace OpenAiCompatibleUrl
