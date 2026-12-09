#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace arong_study::openai_url {

inline std::string Trim(std::string_view value) {
    const auto non_space = [](unsigned char ch) { return !std::isspace(ch); };
    const auto begin = std::find_if(value.begin(), value.end(), non_space);
    const auto end = std::find_if(value.rbegin(), value.rend(), non_space).base();
    return begin < end ? std::string(begin, end) : std::string{};
}

inline std::string ToLower(std::string_view value) {
    std::string out(value);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return out;
}

inline bool EndsWith(std::string_view value, std::string_view suffix) {
    return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

inline bool HasControlChars(std::string_view value) {
    for (const unsigned char ch : value) {
        if (ch <= 0x1FU || ch == 0x7FU) {
            return true;
        }
    }
    return false;
}

inline bool ParsePort(std::string_view port) {
    if (port.empty() || port.size() > 5) {
        return false;
    }
    int value = 0;
    for (const unsigned char ch : port) {
        if (!std::isdigit(ch)) {
            return false;
        }
        value = value * 10 + (ch - '0');
    }
    return value >= 1 && value <= 65535;
}

inline bool ParseHttpHost(std::string_view raw, std::string &host_out) {
    host_out.clear();
    if (HasControlChars(raw)) {
        return false;
    }
    const std::string url = Trim(raw);
    if (url.empty()) {
        return false;
    }
    for (const unsigned char ch : url) {
        if (ch <= 0x20U || ch == 0x7FU) {
            return false;
        }
    }

    const std::size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos || scheme_end == 0) {
        return false;
    }
    const std::string scheme = ToLower(std::string_view(url).substr(0, scheme_end));
    if (scheme != "http" && scheme != "https") {
        return false;
    }

    const std::size_t authority_begin = scheme_end + 3;
    const std::size_t authority_end = url.find_first_of("/?#", authority_begin);
    const std::string_view authority = std::string_view(url).substr(authority_begin, authority_end - authority_begin);
    if (authority.empty() || authority.find('@') != std::string_view::npos) {
        return false;
    }

    std::string host;
    if (authority.front() == '[') {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos || close <= 1) {
            return false;
        }
        const std::string_view inner = authority.substr(1, close - 1);
        for (const unsigned char ch : inner) {
            if (!std::isxdigit(ch) && ch != ':' && ch != '.') {
                return false;
            }
        }
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':' || !ParsePort(authority.substr(close + 2))) {
                return false;
            }
        }
        host = std::string(authority.substr(0, close + 1));
    } else {
        const std::size_t colon = authority.find(':');
        if (colon != std::string_view::npos) {
            if (authority.find(':', colon + 1) != std::string_view::npos) {
                return false;
            }
            if (!ParsePort(authority.substr(colon + 1))) {
                return false;
            }
        }
        const std::string_view host_part = authority.substr(0, colon);
        if (host_part.empty() || host_part.front() == '.' || host_part.back() == '.') {
            return false;
        }
        for (const unsigned char ch : host_part) {
            if (!std::isalnum(ch) && ch != '.' && ch != '-' && ch != '_') {
                return false;
            }
        }
        host = std::string(host_part);
    }

    host_out = ToLower(host);
    return true;
}

inline bool IsHttpOrHttpsUrl(std::string_view url) {
    std::string host;
    return ParseHttpHost(url, host);
}

inline bool IsHttpsUrl(std::string_view raw) {
    std::string host;
    if (!ParseHttpHost(raw, host)) {
        return false;
    }
    const std::string url = Trim(raw);
    const std::size_t scheme_end = url.find("://");
    return scheme_end != std::string::npos && ToLower(std::string_view(url).substr(0, scheme_end)) == "https";
}

inline std::string NormalizeBaseUrl(std::string_view raw) {
    std::string value = Trim(raw);
    const std::size_t scheme_end = value.find("://");
    if (scheme_end != std::string::npos) {
        std::transform(value.begin(), value.begin() + static_cast<std::ptrdiff_t>(scheme_end), value.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    }
    const std::size_t suffix_at = value.find_first_of("?#");
    std::string path = value.substr(0, suffix_at);
    const std::string query = suffix_at == std::string::npos ? std::string{} : value.substr(suffix_at);
    while (!path.empty() && path.back() == '/') {
        path.pop_back();
    }
    const std::size_t path_begin = (scheme_end == std::string::npos) ? 0 : path.find('/', scheme_end + 3);
    if (path_begin != std::string::npos) {
        for (const std::string_view suffix : {"/chat/completions", "/models"}) {
            if (EndsWith(path, suffix) && path.size() - suffix.size() >= path_begin) {
                path.resize(path.size() - suffix.size());
                break;
            }
        }
        while (path.size() > path_begin && path.back() == '/') {
            path.pop_back();
        }
    }
    return path + query;
}

inline std::string Endpoint(std::string_view base_url, std::string_view path_suffix) {
    const std::string base = NormalizeBaseUrl(base_url);
    if (base.empty()) {
        return {};
    }
    const std::size_t suffix_at = base.find_first_of("?#");
    const std::string path = base.substr(0, suffix_at);
    const std::string query = suffix_at == std::string::npos ? std::string{} : base.substr(suffix_at);
    return path + std::string(path_suffix) + query;
}

inline std::string ChatCompletionsEndpoint(std::string_view base_url) {
    return Endpoint(base_url, "/chat/completions");
}

inline std::string ModelsEndpoint(std::string_view base_url) {
    return Endpoint(base_url, "/models");
}

inline std::string StripQueryForDisplay(std::string_view url) {
    const std::size_t q = url.find_first_of("?#");
    return q == std::string_view::npos ? std::string(url) : std::string(url.substr(0, q));
}

inline bool HasBareOriginPath(std::string_view raw) {
    const std::string base = NormalizeBaseUrl(raw);
    const std::size_t scheme_end = base.find("://");
    if (scheme_end == std::string::npos) {
        return false;
    }
    const std::size_t suffix_at = base.find_first_of("?#");
    const std::string_view path = std::string_view(base).substr(0, suffix_at);
    return path.find('/', scheme_end + 3) == std::string_view::npos;
}

inline bool IsLoopbackUrl(std::string_view raw) {
    std::string host;
    if (!ParseHttpHost(raw, host)) {
        return false;
    }
    return host == "localhost" || host == "127.0.0.1" || host == "[::1]";
}

inline bool ParseIpv4(std::string_view host, int (&octets)[4]) {
    int part = 0;
    std::size_t pos = 0;
    while (pos < host.size() && part < 4) {
        const std::size_t dot = host.find('.', pos);
        const std::string_view token = dot == std::string_view::npos ? host.substr(pos) : host.substr(pos, dot - pos);
        if (token.empty() || token.size() > 3) {
            return false;
        }
        int value = 0;
        for (const unsigned char ch : token) {
            if (!std::isdigit(ch)) {
                return false;
            }
            value = value * 10 + (ch - '0');
        }
        if (value < 0 || value > 255) {
            return false;
        }
        octets[part++] = value;
        if (dot == std::string_view::npos) {
            return part == 4;
        }
        if (part == 4) {
            return false;
        }
        pos = dot + 1;
        if (pos == host.size()) {
            return false;
        }
    }
    return false;
}

inline bool IsDirectLocalUrl(std::string_view raw) {
    std::string host;
    if (!ParseHttpHost(raw, host)) {
        return false;
    }
    if (host == "localhost" || host == "127.0.0.1" || host == "[::1]") {
        return true;
    }
    if (host.front() == '[') {
        const std::string_view inner = std::string_view(host).substr(1, host.size() - 2);
        if (inner == "::1") {
            return true;
        }
        if (inner.rfind("fe8", 0) == 0 || inner.rfind("fe9", 0) == 0 || inner.rfind("fea", 0) == 0 ||
            inner.rfind("feb", 0) == 0) {
            return true;
        }
        if (inner.rfind("fc", 0) == 0 || inner.rfind("fd", 0) == 0) {
            return true;
        }
        return false;
    }
    // Single-label hostnames (e.g. ollama-box, lan-host) bypass system proxy like <local>.
    if (host.find('.') == std::string::npos) {
        return true;
    }
    if (EndsWith(host, ".local") || EndsWith(host, ".lan") || EndsWith(host, ".internal") ||
        EndsWith(host, ".ts.net")) {
        return true;
    }
    int octets[4] = {};
    if (ParseIpv4(host, octets)) {
        const int a = octets[0];
        const int b = octets[1];
        if (a == 127 || a == 10) {
            return true;
        }
        if (a == 172 && b >= 16 && b <= 31) {
            return true;
        }
        if (a == 192 && b == 168) {
            return true;
        }
        if (a == 169 && b == 254) {
            return true;
        }
        // RFC 6598 CGNAT / Tailscale IPv4 range (100.64.0.0/10)
        if (a == 100 && b >= 64 && b <= 127) {
            return true;
        }
    }
    return false;
}

// Allows https:// everywhere, and plaintext http:// only for direct local/LAN/Tailscale hosts.
inline bool IsAllowedEndpointUrl(std::string_view raw) {
    if (!IsHttpOrHttpsUrl(raw)) {
        return false;
    }
    return IsHttpsUrl(raw) || IsDirectLocalUrl(raw);
}

inline std::string RedactSecretText(std::string_view text, std::string_view api_key = {}) {
    std::string out(text);
    const std::string key = Trim(api_key);
    if (!key.empty()) {
        std::size_t pos = 0;
        while ((pos = out.find(key, pos)) != std::string::npos) {
            out.replace(pos, key.size(), "[REDACTED]");
            pos += 10;
        }
    }
    // Redact any "Bearer <token>" patterns echoed back by proxies or upstream errors.
    for (std::size_t pos = 0; pos < out.size();) {
        if (pos + 7 <= out.size() && ToLower(std::string_view(out).substr(pos, 7)) == "bearer ") {
            std::size_t tok_start = pos + 7;
            while (tok_start < out.size() && out[tok_start] == ' ') {
                ++tok_start;
            }
            std::size_t tok_end = tok_start;
            while (tok_end < out.size() && !std::isspace(static_cast<unsigned char>(out[tok_end])) &&
                   out[tok_end] != '"' && out[tok_end] != '\'' && out[tok_end] != ',' && out[tok_end] != ';') {
                ++tok_end;
            }
            if (tok_end > tok_start) {
                out.replace(tok_start, tok_end - tok_start, "[REDACTED]");
                pos = tok_start + 10;
                continue;
            }
        }
        ++pos;
    }
    return out;
}

inline bool ShouldBypassProxy(std::string_view endpoint, std::string_view proxy_mode) {
    if (IsLoopbackUrl(endpoint)) {
        return true;
    }
    const std::string mode = ToLower(Trim(proxy_mode));
    if (mode == "none") {
        return true;
    }
    if (mode != "custom" && IsDirectLocalUrl(endpoint)) {
        return true;
    }
    return false;
}

inline std::string InferProviderFromBaseUrl(std::string_view raw) {
    std::string host;
    if (!ParseHttpHost(raw, host)) {
        return "custom";
    }
    if (IsLoopbackUrl(raw)) {
        return "local";
    }
    if (host == "api.openai.com" || EndsWith(host, ".openai.com")) {
        return "openai";
    }
    if (host == "api.deepseek.com" || EndsWith(host, ".deepseek.com")) {
        return "deepseek";
    }
    if (host == "api.siliconflow.cn" || EndsWith(host, ".siliconflow.cn")) {
        return "siliconflow";
    }
    if (host == "api.groq.com" || EndsWith(host, ".groq.com")) {
        return "groq";
    }
    return "custom";
}

inline bool IsOpenAiReasoningRequest(std::string_view provider, std::string_view model) {
    if (ToLower(provider) != "openai") {
        return false;
    }
    const std::string lower = ToLower(model);
    const auto has_family = [&](std::string_view family) {
        return lower == family || (lower.size() > family.size() && lower.compare(0, family.size(), family) == 0 &&
                                   (lower[family.size()] == '-' || lower[family.size()] == '.'));
    };
    if (has_family("gpt-5") || has_family("gpt-6")) {
        return true;
    }
    return lower.size() >= 2 && lower[0] == 'o' && lower[1] >= '1' && lower[1] <= '9' &&
           (lower.size() == 2 || lower[2] == '-');
}

} // namespace arong_study::openai_url
