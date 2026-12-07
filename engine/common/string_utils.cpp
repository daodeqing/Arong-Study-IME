#include "string_utils.h"

#include <cstddef>
#include <cstdint>

namespace CommonUtils
{
namespace
{
std::uint32_t next_utf8_code_point(const std::string &str, std::size_t &index)
{
    const std::size_t n = str.size();
    const unsigned char lead = static_cast<unsigned char>(str[index]);
    if (lead < 0x80)
    {
        ++index;
        return lead;
    }
    std::size_t width = 0;
    std::uint32_t cp = 0;
    std::uint32_t min_cp = 0;
    if ((lead & 0xE0) == 0xC0)
    {
        width = 2;
        cp = lead & 0x1Fu;
        min_cp = 0x80u;
    }
    else if ((lead & 0xF0) == 0xE0)
    {
        width = 3;
        cp = lead & 0x0Fu;
        min_cp = 0x800u;
    }
    else if ((lead & 0xF8) == 0xF0)
    {
        width = 4;
        cp = lead & 0x07u;
        min_cp = 0x10000u;
    }
    else
    {
        ++index;
        return 0xFFFDu;
    }
    if (index + width > n)
    {
        ++index;
        return 0xFFFDu;
    }
    for (std::size_t j = 1; j < width; ++j)
    {
        const unsigned char cont = static_cast<unsigned char>(str[index + j]);
        if ((cont & 0xC0) != 0x80)
        {
            ++index;
            return 0xFFFDu;
        }
        cp = (cp << 6) | (cont & 0x3Fu);
    }
    if (cp < min_cp || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
    {
        ++index;
        return 0xFFFDu;
    }
    index += width;
    return cp;
}

void append_utf8_code_point(std::string &out, std::uint32_t cp)
{
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
    {
        cp = 0xFFFDu;
    }
    if (cp <= 0x7Fu)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp <= 0x7FFu)
    {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else if (cp <= 0xFFFFu)
    {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else
    {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}
} // namespace

std::wstring string_to_wstring(const std::string &str)
{
    std::wstring result;
    result.reserve(str.size());
    std::size_t index = 0;
    while (index < str.size())
    {
        const std::uint32_t cp = next_utf8_code_point(str, index);
        if constexpr (sizeof(wchar_t) == 2)
        {
            if (cp <= 0xFFFFu)
            {
                result.push_back(static_cast<wchar_t>(cp));
            }
            else
            {
                const std::uint32_t offset = cp - 0x10000u;
                result.push_back(static_cast<wchar_t>(0xD800u + (offset >> 10)));
                result.push_back(static_cast<wchar_t>(0xDC00u + (offset & 0x3FFu)));
            }
        }
        else
        {
            result.push_back(static_cast<wchar_t>(cp));
        }
    }
    return result;
}

std::string wstring_to_string(const std::wstring &wstr)
{
    std::string result;
    result.reserve(wstr.size());
    if constexpr (sizeof(wchar_t) == 2)
    {
        for (std::size_t i = 0; i < wstr.size(); ++i)
        {
            const std::uint32_t unit = static_cast<std::uint16_t>(wstr[i]);
            if (unit >= 0xD800u && unit <= 0xDBFFu)
            {
                if (i + 1 < wstr.size())
                {
                    const std::uint32_t low = static_cast<std::uint16_t>(wstr[i + 1]);
                    if (low >= 0xDC00u && low <= 0xDFFFu)
                    {
                        const std::uint32_t cp = 0x10000u + ((unit - 0xD800u) << 10) + (low - 0xDC00u);
                        append_utf8_code_point(result, cp);
                        ++i;
                        continue;
                    }
                }
                append_utf8_code_point(result, 0xFFFDu);
            }
            else if (unit >= 0xDC00u && unit <= 0xDFFFu)
            {
                append_utf8_code_point(result, 0xFFFDu);
            }
            else
            {
                append_utf8_code_point(result, unit);
            }
        }
    }
    else
    {
        for (wchar_t ch : wstr)
        {
            append_utf8_code_point(result, static_cast<std::uint32_t>(ch));
        }
    }
    return result;
}

namespace
{
bool is_han_code_point(std::uint32_t code_point)
{
    return code_point == 0x3007 || (code_point >= 0x3400 && code_point <= 0x4DBF) ||
           (code_point >= 0x4E00 && code_point <= 0x9FFF) || (code_point >= 0xF900 && code_point <= 0xFAFF) ||
           (code_point >= 0x20000 && code_point <= 0x2FA1F) || (code_point >= 0x30000 && code_point <= 0x323AF);
}
} // namespace

std::string get_first_han_char(const std::string &words)
{
    std::size_t index = 0;
    while (index < words.size())
    {
        const std::size_t start = index;
        const std::uint32_t code_point = next_utf8_code_point(words, index);
        if (is_han_code_point(code_point))
        {
            return words.substr(start, index - start);
        }
    }
    return "";
}

std::string get_last_han_char(const std::string &words)
{
    std::size_t index = 0;
    std::size_t last_start = 0;
    std::size_t last_len = 0;
    while (index < words.size())
    {
        const std::size_t start = index;
        const std::uint32_t code_point = next_utf8_code_point(words, index);
        if (is_han_code_point(code_point))
        {
            last_start = start;
            last_len = index - start;
        }
    }
    return last_len > 0 ? words.substr(last_start, last_len) : "";
}

std::string::size_type count_han_chars(const std::string &words)
{
    std::size_t index = 0;
    std::size_t cnt = 0;
    while (index < words.size())
    {
        if (is_han_code_point(next_utf8_code_point(words, index)))
        {
            ++cnt;
        }
    }
    return cnt;
}

std::string::size_type count_utf8_chars(const std::string &text)
{
    std::size_t index = 0;
    std::size_t cnt = 0;
    while (index < text.size())
    {
        (void)next_utf8_code_point(text, index);
        ++cnt;
    }
    return cnt;
}
} // namespace CommonUtils
