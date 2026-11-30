#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace BearerAuthHeader
{
inline bool ContainsHeaderControlChars(std::string_view value)
{
    for (const char ch : value)
    {
        if (ch == '\r' || ch == '\n' || ch == '\0')
            return true;
    }
    return false;
}

inline std::optional<std::string> ForToken(const std::string &token)
{
    if (token.empty() || ContainsHeaderControlChars(token))
        return std::nullopt;
    return "Authorization: Bearer " + token;
}
} // namespace BearerAuthHeader
