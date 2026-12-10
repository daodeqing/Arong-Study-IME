#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FanyIme
{
inline constexpr bool IsUtf8ContinuationByte(unsigned char byte) noexcept
{
    return (byte & 0xC0u) == 0x80u;
}

inline std::size_t AlignUtf8Boundary(std::string_view text, std::size_t byte_offset) noexcept
{
    if (byte_offset >= text.size())
    {
        return text.size();
    }
    while (byte_offset > 0 && IsUtf8ContinuationByte(static_cast<unsigned char>(text[byte_offset])))
    {
        --byte_offset;
    }
    return byte_offset;
}

inline std::size_t PrevUtf8CodepointStart(std::string_view text, std::size_t byte_offset) noexcept
{
    std::size_t pos = AlignUtf8Boundary(text, byte_offset);
    if (pos == 0)
    {
        return 0;
    }
    --pos;
    while (pos > 0 && IsUtf8ContinuationByte(static_cast<unsigned char>(text[pos])))
    {
        --pos;
    }
    return pos;
}

inline std::size_t NextUtf8CodepointEnd(std::string_view text, std::size_t byte_offset) noexcept
{
    std::size_t pos = AlignUtf8Boundary(text, byte_offset);
    if (pos >= text.size())
    {
        return text.size();
    }
    ++pos;
    while (pos < text.size() && IsUtf8ContinuationByte(static_cast<unsigned char>(text[pos])))
    {
        ++pos;
    }
    return pos;
}

// Exact UTF-16 code unit offset corresponding to `byte_offset` in a UTF-8 string.
// Supplementary-plane codepoints (4-byte UTF-8, U+10000..U+10FFFF) count as 2
// UTF-16 code units (a surrogate pair), matching Windows TSF LONG range offsets.
inline std::size_t Utf8BytesToUtf16Units(std::string_view text, std::size_t byte_offset) noexcept
{
    const std::size_t end = AlignUtf8Boundary(text, byte_offset);
    std::size_t units = 0;
    std::size_t i = 0;
    while (i < end)
    {
        const unsigned char b0 = static_cast<unsigned char>(text[i]);
        if (b0 < 0x80u)
        {
            ++units;
            ++i;
            continue;
        }
        if ((b0 & 0xE0u) == 0xC0u && i + 1 < end && IsUtf8ContinuationByte(static_cast<unsigned char>(text[i + 1])))
        {
            ++units;
            i += 2;
            continue;
        }
        if ((b0 & 0xF0u) == 0xE0u && i + 2 < end && IsUtf8ContinuationByte(static_cast<unsigned char>(text[i + 1])) &&
            IsUtf8ContinuationByte(static_cast<unsigned char>(text[i + 2])))
        {
            ++units;
            i += 3;
            continue;
        }
        if ((b0 & 0xF8u) == 0xF0u && i + 3 < end && IsUtf8ContinuationByte(static_cast<unsigned char>(text[i + 1])) &&
            IsUtf8ContinuationByte(static_cast<unsigned char>(text[i + 2])) &&
            IsUtf8ContinuationByte(static_cast<unsigned char>(text[i + 3])))
        {
            const std::uint32_t codepoint =
                ((static_cast<std::uint32_t>(b0 & 0x07u)) << 18) |
                ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 1]) & 0x3Fu)) << 12) |
                ((static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 2]) & 0x3Fu)) << 6) |
                static_cast<std::uint32_t>(static_cast<unsigned char>(text[i + 3]) & 0x3Fu);
            units += (codepoint >= 0x10000u && codepoint <= 0x10FFFFu) ? 2u : 1u;
            i += 4;
            continue;
        }
        // Fallback for malformed byte: advance one byte without looping.
        ++units;
        ++i;
    }
    return units;
}

inline std::size_t Utf8TotalUtf16Units(std::string_view text) noexcept
{
    return Utf8BytesToUtf16Units(text, text.size());
}

inline std::size_t Utf8CodepointCount(std::string_view text) noexcept
{
    std::size_t count = 0;
    for (std::size_t pos = 0; pos < text.size(); pos = NextUtf8CodepointEnd(text, pos))
    {
        ++count;
    }
    return count;
}

struct SentenceCaretChunk
{
    std::string text;
    std::string original_pinyin;
};

// Pure-C++ UTF-8 mid-sentence editing buffer with codepoint-aligned caret and
// tail chunk history for Ctrl+Backspace undo.
class SentenceCaretBuffer
{
  public:
    const std::string &Word() const noexcept
    {
        return word_;
    }

    bool Empty() const noexcept
    {
        return word_.empty();
    }

    std::size_t CursorBytes() const noexcept
    {
        return cursor_bytes_;
    }

    bool IsCursorAtEnd() const noexcept
    {
        return cursor_bytes_ >= word_.size();
    }

    std::string_view Prefix() const noexcept
    {
        return std::string_view(word_).substr(0, cursor_bytes_);
    }

    std::string_view Suffix() const noexcept
    {
        return std::string_view(word_).substr(cursor_bytes_);
    }

    std::size_t CursorUtf16Offset() const noexcept
    {
        return Utf8BytesToUtf16Units(word_, cursor_bytes_);
    }

    std::size_t TotalUtf16Units() const noexcept
    {
        return Utf8TotalUtf16Units(word_);
    }

    const std::vector<SentenceCaretChunk> &Chunks() const noexcept
    {
        return chunks_;
    }

    void Clear() noexcept
    {
        word_.clear();
        cursor_bytes_ = 0;
        chunks_.clear();
    }

    bool MoveLeft() noexcept
    {
        const std::size_t prev = PrevUtf8CodepointStart(word_, cursor_bytes_);
        if (prev == cursor_bytes_)
        {
            return false;
        }
        cursor_bytes_ = prev;
        return true;
    }

    bool MoveRight() noexcept
    {
        const std::size_t next = NextUtf8CodepointEnd(word_, cursor_bytes_);
        if (next == cursor_bytes_)
        {
            return false;
        }
        cursor_bytes_ = next;
        return true;
    }

    bool MoveHome() noexcept
    {
        if (cursor_bytes_ == 0)
        {
            return false;
        }
        cursor_bytes_ = 0;
        return true;
    }

    bool MoveEnd() noexcept
    {
        if (cursor_bytes_ == word_.size())
        {
            return false;
        }
        cursor_bytes_ = word_.size();
        return true;
    }

    void InsertAtCursor(std::string_view text, std::string original_pinyin = {})
    {
        if (text.empty())
        {
            return;
        }
        cursor_bytes_ = AlignUtf8Boundary(word_, cursor_bytes_);
        const bool was_at_end = cursor_bytes_ == word_.size();
        word_.insert(cursor_bytes_, text);
        cursor_bytes_ += text.size();
        if (was_at_end)
        {
            chunks_.push_back({std::string(text), std::move(original_pinyin)});
        }
        else
        {
            chunks_.clear();
        }
    }

    // Uniform 1-codepoint deletion before cursor at both middle and tail.
    bool BackspaceAtCursor()
    {
        cursor_bytes_ = AlignUtf8Boundary(word_, cursor_bytes_);
        if (cursor_bytes_ == 0)
        {
            return false;
        }
        const bool was_at_end = cursor_bytes_ == word_.size();
        const std::size_t prev = PrevUtf8CodepointStart(word_, cursor_bytes_);
        const std::size_t erased = cursor_bytes_ - prev;
        word_.erase(prev, erased);
        cursor_bytes_ = prev;
        if (!was_at_end)
        {
            chunks_.clear();
            return true;
        }
        std::size_t remaining = erased;
        while (remaining > 0 && !chunks_.empty())
        {
            auto &tail = chunks_.back();
            if (tail.text.size() <= remaining)
            {
                remaining -= tail.text.size();
                chunks_.pop_back();
            }
            else
            {
                tail.text.erase(tail.text.size() - remaining);
                // Partial chunk no longer maps cleanly to its original full pinyin.
                tail.original_pinyin.clear();
                remaining = 0;
            }
        }
        return true;
    }

    bool DeleteAtCursor()
    {
        cursor_bytes_ = AlignUtf8Boundary(word_, cursor_bytes_);
        if (cursor_bytes_ >= word_.size())
        {
            return false;
        }
        const std::size_t next = NextUtf8CodepointEnd(word_, cursor_bytes_);
        word_.erase(cursor_bytes_, next - cursor_bytes_);
        chunks_.clear();
        return true;
    }

    // Tail chunk undo for Ctrl+Backspace: pops the newest tail chunk and restores
    // its original pinyin when available; falls back to BackspaceAtCursor() when
    // mid-sentence or when the tail chunk has no restorable pinyin.
    bool CtrlBackspace(std::string &restored_pinyin)
    {
        restored_pinyin.clear();
        cursor_bytes_ = AlignUtf8Boundary(word_, cursor_bytes_);
        if (IsCursorAtEnd() && !chunks_.empty() && !chunks_.back().original_pinyin.empty() &&
            chunks_.back().text.size() <= word_.size())
        {
            const std::size_t chunk_bytes = chunks_.back().text.size();
            restored_pinyin = std::move(chunks_.back().original_pinyin);
            chunks_.pop_back();
            word_.erase(word_.size() - chunk_bytes);
            cursor_bytes_ = word_.size();
            return true;
        }
        return BackspaceAtCursor();
    }

  private:
    std::string word_;
    std::size_t cursor_bytes_ = 0;
    std::vector<SentenceCaretChunk> chunks_;
};
} // namespace FanyIme
