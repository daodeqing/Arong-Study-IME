// config.toml 的文本级原语：保留格式的键值替换与插入、跨行值定位、赋值遍历，以及读文件、原子写文件与解析校验。
#include "config/ime_config_internal.h"
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <string>
#include <system_error>

using namespace ime_config_detail;

namespace
{
std::string Trim(std::string value)
{
    const auto first = value.find_first_not_of(" \t\r");
    if (first == std::string::npos)
    {
        return "";
    }
    const auto last = value.find_last_not_of(" \t\r");
    return value.substr(first, last - first + 1);
}

size_t FindTomlValueEnd(const std::string &line, size_t value_begin)
{
    if (value_begin >= line.size())
    {
        return value_begin;
    }

    const char quote = line[value_begin];
    if (quote == '"' || quote == '\'')
    {
        bool escaped = false;
        for (size_t i = value_begin + 1; i < line.size(); ++i)
        {
            if (quote == '"' && line[i] == '\\' && !escaped)
            {
                escaped = true;
                continue;
            }
            if (line[i] == quote && !escaped)
            {
                return i + 1;
            }
            escaped = false;
        }
        return line.size();
    }

    size_t end = value_begin;
    while (end < line.size() && line[end] != '#' && line[end] != '\r')
    {
        ++end;
    }
    while (end > value_begin && (line[end - 1] == ' ' || line[end - 1] == '\t'))
    {
        --end;
    }
    return end;
}

size_t FindTomlValueEndInText(const std::string &text, size_t value_begin);

void ClearReadOnlyAttribute(const std::filesystem::path &path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_READONLY) == 0)
    {
        return;
    }
    SetFileAttributesW(path.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
}

// 与 FindTomlValueEnd 相同，但值可以跨行（ai_assistant.prompt 用的是 """ 多行字符串）。
size_t FindTomlValueEndInText(const std::string &text, size_t value_begin)
{
    if (value_begin < text.size() && text[value_begin] == '[')
    {
        int depth = 1;
        for (size_t i = value_begin + 1; i < text.size(); ++i)
        {
            if (text[i] == '"' || text[i] == '\'')
                i = FindTomlValueEndInText(text, i) - 1;
            else if (text[i] == '#')
            {
                i = text.find('\n', i);
                if (i == std::string::npos)
                    return text.size();
            }
            else if (text[i] == '[')
                ++depth;
            else if (text[i] == ']' && --depth == 0)
                return i + 1;
        }
        return text.size();
    }
    for (const char *delimiter : {"\"\"\"", "'''"})
    {
        if (value_begin + 3 > text.size() || text.compare(value_begin, 3, delimiter) != 0)
        {
            continue;
        }
        const bool escapable = delimiter[0] == '"';
        size_t i = value_begin + 3;
        while (i + 3 <= text.size())
        {
            if (escapable && text[i] == '\\')
            {
                i = (i + 2 <= text.size()) ? i + 2 : text.size();
                continue;
            }
            if (text.compare(i, 3, delimiter) == 0)
            {
                // TOML 1.0 allows up to two delimiter quotes directly before the closing triple-quote.
                int extra = 0;
                while (extra < 2 && i + 3 < text.size() && text[i + 3] == delimiter[0])
                {
                    ++i;
                    ++extra;
                }
                return i + 3;
            }
            ++i;
        }
        return text.size();
    }

    const size_t newline = text.find('\n', value_begin);
    const size_t line_end = newline == std::string::npos ? text.size() : newline;
    return value_begin + FindTomlValueEnd(text.substr(value_begin, line_end - value_begin), 0);
}

bool TryParseSectionHeaderLine(const std::string &trimmed, std::string &section_out)
{
    if (trimmed.size() < 2 || trimmed.front() != '[' || trimmed[1] == '[')
    {
        return false;
    }
    const size_t close = trimmed.find(']');
    if (close == std::string::npos)
    {
        return false;
    }
    // Only trailing whitespace or a # comment may follow a real section header.
    const std::string trailing = Trim(trimmed.substr(close + 1));
    if (!trailing.empty() && trailing.front() != '#')
    {
        return false;
    }
    section_out = Trim(trimmed.substr(1, close - 1));
    return !section_out.empty();
}

struct TomlSectionSpan
{
    size_t header_begin = std::string::npos;
    size_t header_line_end = std::string::npos;
    size_t next_section_begin = std::string::npos;
};

// Comment- and multiline-string/array-aware scan for top-level [section] headers.
TomlSectionSpan FindTomlSectionSpan(const std::string &text, const std::string &target_section)
{
    TomlSectionSpan span;
    bool found = false;
    size_t line_begin = 0;
    while (line_begin < text.size())
    {
        const size_t newline = text.find('\n', line_begin);
        const size_t line_end = newline == std::string::npos ? text.size() : newline;
        const std::string line = text.substr(line_begin, line_end - line_begin);
        const std::string trimmed = Trim(line);
        size_t next_line_begin = newline == std::string::npos ? text.size() : newline + 1;

        std::string header_name;
        if (TryParseSectionHeaderLine(trimmed, header_name))
        {
            if (found)
            {
                span.next_section_begin = line_begin;
                return span;
            }
            if (header_name == target_section)
            {
                found = true;
                span.header_begin = line_begin;
                span.header_line_end = line_end;
            }
        }
        else if (!trimmed.empty() && trimmed.front() != '#')
        {
            const size_t equals = line.find('=');
            const size_t value_offset =
                equals == std::string::npos ? std::string::npos : line.find_first_not_of(" \t", equals + 1);
            if (value_offset != std::string::npos)
            {
                const size_t value_end = FindTomlValueEndInText(text, line_begin + value_offset);
                if (value_end > line_end)
                {
                    const size_t after = text.find('\n', value_end);
                    next_line_begin = after == std::string::npos ? text.size() : after + 1;
                }
            }
        }

        line_begin = next_line_begin;
    }
    return span;
}
} // namespace

namespace ime_config_detail
{
std::string EscapeTomlBasicString(const std::string &value)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string result;
    result.reserve(value.size() + 2);
    result.push_back('"');
    for (char ch : value)
    {
        const unsigned char u = static_cast<unsigned char>(ch);
        if (ch == '\b')
        {
            result += "\\b";
            continue;
        }
        if (ch == '\f')
        {
            result += "\\f";
            continue;
        }
        if (ch == '\n')
        {
            result += "\\n";
            continue;
        }
        if (ch == '\r')
        {
            result += "\\r";
            continue;
        }
        if (ch == '\t')
        {
            result += "\\t";
            continue;
        }
        if (ch == '\\' || ch == '"')
        {
            result.push_back('\\');
            result.push_back(ch);
            continue;
        }
        if (u < 0x20 || u == 0x7F)
        {
            result += "\\u00";
            result.push_back(kHex[(u >> 4) & 0x0F]);
            result.push_back(kHex[u & 0x0F]);
            continue;
        }
        result.push_back(ch);
    }
    result.push_back('"');
    return result;
}

bool ReplaceTomlValuePreservingFormatting(std::string &text, const std::string &section, const std::string &key,
                                          const std::string &replacement)
{
    size_t match_begin = std::string::npos;
    size_t match_end = std::string::npos;
    ForEachTomlAssignment(
        text, [&](const std::string &cur_section, const std::string &cur_key, size_t value_begin, size_t value_end) {
            if (match_begin == std::string::npos && cur_section == section && cur_key == key)
            {
                match_begin = value_begin;
                match_end = value_end;
            }
        });
    if (match_begin == std::string::npos)
    {
        return false;
    }
    text.replace(match_begin, match_end - match_begin, replacement);
    return true;
}

bool InsertTomlValuePreservingFormatting(std::string &text, const std::string &section, const std::string &key,
                                         const std::string &value)
{
    const std::string section_header = "[" + section + "]";
    const TomlSectionSpan span = FindTomlSectionSpan(text, section);
    if (span.header_begin == std::string::npos)
    {
        // 出厂模板不带全部设置段（如 [quanpin]），首次安装后第一次写这类键不能失败，
        // 否则设置页报「保存失败」。把缺失的段追加到文件尾部，语义由末尾的 toml::parse 校验兜底。
        if (!text.empty() && text.back() != '\n')
        {
            text.push_back('\n');
        }
        text.append(section_header + "\n" + key + " = " + value + "\n");
        return true;
    }

    if (span.header_line_end == text.size())
    {
        text.append("\n" + key + " = " + value + "\n");
        return true;
    }

    size_t insert_pos = span.next_section_begin;
    if (insert_pos == std::string::npos)
    {
        if (!text.empty() && text.back() != '\n')
        {
            text.push_back('\n');
        }
        insert_pos = text.size();
    }

    text.insert(insert_pos, key + " = " + value + "\n");
    return true;
}

std::string ReadFileText(const std::filesystem::path &path)
{
    constexpr std::uintmax_t kMaxConfigFileBytes = 1024ULL * 1024ULL;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec)
    {
        return {};
    }
    const auto file_bytes = std::filesystem::file_size(path, ec);
    if (ec || file_bytes > kMaxConfigFileBytes)
    {
        return {};
    }
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        return {};
    }
    std::string text;
    text.resize(static_cast<std::size_t>(file_bytes));
    if (file_bytes > 0 && !input.read(text.data(), static_cast<std::streamsize>(file_bytes)))
    {
        text.resize(static_cast<std::size_t>(input.gcount()));
    }
    return text;
}

bool WriteFileBytes(const std::filesystem::path &path, const std::string &text)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        return false;
    }
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    return static_cast<bool>(output);
}

bool WriteFileTextAtomically(const std::filesystem::path &path, const std::string &text)
{
    std::filesystem::path temp_path = path;
    temp_path += L".tmp";
    ClearReadOnlyAttribute(path);
    ClearReadOnlyAttribute(temp_path);
    if (!WriteFileBytes(temp_path, text))
    {
        return false;
    }
    if (MoveFileExW(temp_path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        return true;
    }
    const bool replaced = WriteFileBytes(path, text);
    std::error_code error;
    std::filesystem::remove(temp_path, error);
    return replaced;
}

bool TomlTextIsParseable(const std::string &text)
{
    if (text.empty())
    {
        return false;
    }
    try
    {
        (void)toml::parse(text);
        return true;
    }
    catch (const toml::parse_error &)
    {
        return false;
    }
}

void ForEachTomlAssignment(const std::string &text, const TomlAssignmentVisitor &visit)
{
    std::string section;
    size_t line_begin = 0;
    while (line_begin < text.size())
    {
        const size_t newline = text.find('\n', line_begin);
        const size_t line_end = newline == std::string::npos ? text.size() : newline;
        const std::string line = text.substr(line_begin, line_end - line_begin);
        const std::string trimmed = Trim(line);
        size_t next_line_begin = newline == std::string::npos ? text.size() : newline + 1;

        std::string header_name;
        if (TryParseSectionHeaderLine(trimmed, header_name))
        {
            section = std::move(header_name);
        }
        else if (!trimmed.empty() && trimmed.front() != '#')
        {
            const size_t equals = line.find('=');
            const std::string key = equals == std::string::npos ? std::string() : Trim(line.substr(0, equals));
            const size_t value_offset =
                equals == std::string::npos ? std::string::npos : line.find_first_not_of(" \t", equals + 1);
            if (!key.empty() && value_offset != std::string::npos)
            {
                const size_t value_begin = line_begin + value_offset;
                const size_t value_end = FindTomlValueEndInText(text, value_begin);
                visit(section, key, value_begin, value_end);
                if (value_end > line_end)
                {
                    // 多行值：跳过它占用的所有行，避免把字符串内容当成新的键。
                    const size_t after = text.find('\n', value_end);
                    next_line_begin = after == std::string::npos ? text.size() : after + 1;
                }
            }
        }

        line_begin = next_line_begin;
    }
}

std::string MakeTomlAssignmentId(const std::string &section, const std::string &key)
{
    return section + '\x01' + key;
}

std::map<std::string, std::string> ParseTomlAssignments(const std::string &text)
{
    std::map<std::string, std::string> values;
    ForEachTomlAssignment(
        text, [&](const std::string &section, const std::string &key, size_t value_begin, size_t value_end) {
            values[MakeTomlAssignmentId(section, key)] = text.substr(value_begin, value_end - value_begin);
        });
    return values;
}
} // namespace ime_config_detail
