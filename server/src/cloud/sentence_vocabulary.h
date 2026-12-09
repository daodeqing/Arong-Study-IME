#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace SentenceVocabulary
{
struct Entry
{
    std::string word, level, phonetic, pos, gloss;
};

namespace detail
{
constexpr std::size_t kAcetHeaderSize = 32;
constexpr std::size_t kAcetEntrySize = 20;
constexpr std::size_t kAcetFormSize = 8;
constexpr std::size_t kAcetMaxFileBytes = 64 * 1024 * 1024;
constexpr std::uint32_t kAcetLevelCet4 = 1;
constexpr std::uint32_t kAcetLevelCet6 = 2;

inline std::uint32_t ReadU32LE(const std::uint8_t *ptr) noexcept
{
    return static_cast<std::uint32_t>(ptr[0]) | (static_cast<std::uint32_t>(ptr[1]) << 8) |
           (static_cast<std::uint32_t>(ptr[2]) << 16) | (static_cast<std::uint32_t>(ptr[3]) << 24);
}

inline std::uint32_t ComputeCrc32(const std::uint8_t *bytes, std::size_t length) noexcept
{
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i)
        {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1U) ? (0xEDB88320U ^ (c >> 1U)) : (c >> 1U);
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::size_t i = 0; i < length; ++i)
        crc = table[(crc ^ bytes[i]) & 0xFFU] ^ (crc >> 8U);
    return crc ^ 0xFFFFFFFFU;
}

class MappedCetBinary
{
  public:
    MappedCetBinary() = default;
    ~MappedCetBinary()
    {
        Close();
    }
    MappedCetBinary(const MappedCetBinary &) = delete;
    MappedCetBinary &operator=(const MappedCetBinary &) = delete;

    static std::shared_ptr<const MappedCetBinary> Open(const std::filesystem::path &path)
    {
        auto instance = std::make_shared<MappedCetBinary>();
        if (!instance->LoadAndValidate(path))
            return nullptr;
        return instance;
    }

    std::optional<Entry> Lookup(std::string_view normalized) const
    {
        if (!IsValid() || normalized.empty())
            return std::nullopt;
        if (const auto idx = FindEntryIndex(normalized))
            return MaterializeEntry(*idx);
        if (const auto form_entry = FindFormEntryIndex(normalized))
            return MaterializeEntry(*form_entry);
        return std::nullopt;
    }

    std::optional<std::uint32_t> FindEntryOrFormIndex(std::string_view normalized) const
    {
        if (!IsValid() || normalized.empty())
            return std::nullopt;
        if (const auto idx = FindEntryIndex(normalized))
            return idx;
        return FindFormEntryIndex(normalized);
    }

    Entry MaterializeEntry(std::uint32_t index) const
    {
        const std::uint8_t *rec = data_ + kAcetHeaderSize + static_cast<std::size_t>(index) * kAcetEntrySize;
        const std::uint32_t word_off = ReadU32LE(rec + 0);
        const std::uint32_t phon_off = ReadU32LE(rec + 4);
        const std::uint32_t pos_off = ReadU32LE(rec + 8);
        const std::uint32_t gloss_off = ReadU32LE(rec + 12);
        const std::uint32_t flags = ReadU32LE(rec + 16);
        return Entry{
            std::string(PoolString(word_off)),  flags == kAcetLevelCet6 ? "CET6" : "CET4",
            std::string(PoolString(phon_off)),  std::string(PoolString(pos_off)),
            std::string(PoolString(gloss_off)),
        };
    }

    std::string_view EntryWord(std::uint32_t index) const noexcept
    {
        const std::uint8_t *rec = data_ + kAcetHeaderSize + static_cast<std::size_t>(index) * kAcetEntrySize;
        return PoolString(ReadU32LE(rec + 0));
    }

    bool IsValid() const noexcept
    {
        return data_ != nullptr && entry_count_ > 0;
    }

  private:
    void Close() noexcept
    {
        if (data_ != nullptr)
        {
#ifdef _WIN32
            ::UnmapViewOfFile(data_);
#else
            ::munmap(const_cast<std::uint8_t *>(data_), file_size_);
#endif
        }
        data_ = nullptr;
        file_size_ = 0;
        entry_count_ = 0;
        form_count_ = 0;
        string_pool_off_ = 0;
        string_pool_len_ = 0;
    }

    std::string_view PoolString(std::uint32_t offset) const noexcept
    {
        const char *ptr = reinterpret_cast<const char *>(data_ + string_pool_off_ + offset);
        const std::size_t max_len = static_cast<std::size_t>(string_pool_len_ - offset);
        const std::size_t len = ::strnlen(ptr, max_len);
        return std::string_view(ptr, len);
    }

    std::optional<std::uint32_t> FindEntryIndex(std::string_view target) const noexcept
    {
        std::uint32_t lo = 0;
        std::uint32_t hi = entry_count_;
        while (lo < hi)
        {
            const std::uint32_t mid = lo + (hi - lo) / 2U;
            const std::string_view word = EntryWord(mid);
            if (word == target)
                return mid;
            if (word < target)
                lo = mid + 1U;
            else
                hi = mid;
        }
        return std::nullopt;
    }

    std::optional<std::uint32_t> FindFormEntryIndex(std::string_view target) const noexcept
    {
        const std::size_t forms_base = kAcetHeaderSize + static_cast<std::size_t>(entry_count_) * kAcetEntrySize;
        std::uint32_t lo = 0;
        std::uint32_t hi = form_count_;
        while (lo < hi)
        {
            const std::uint32_t mid = lo + (hi - lo) / 2U;
            const std::uint8_t *rec = data_ + forms_base + static_cast<std::size_t>(mid) * kAcetFormSize;
            const std::string_view form = PoolString(ReadU32LE(rec + 0));
            if (form == target)
                return ReadU32LE(rec + 4);
            if (form < target)
                lo = mid + 1U;
            else
                hi = mid;
        }
        return std::nullopt;
    }

    bool LoadAndValidate(const std::filesystem::path &path) noexcept
    {
        Close();
#ifdef _WIN32
        HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        LARGE_INTEGER size_li{};
        if (!::GetFileSizeEx(file, &size_li) || size_li.QuadPart < static_cast<LONGLONG>(kAcetHeaderSize) ||
            size_li.QuadPart > static_cast<LONGLONG>(kAcetMaxFileBytes))
        {
            ::CloseHandle(file);
            return false;
        }
        const std::size_t size = static_cast<std::size_t>(size_li.QuadPart);
        HANDLE mapping = ::CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        ::CloseHandle(file);
        if (mapping == nullptr)
            return false;
        const void *mapped = ::MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        ::CloseHandle(mapping);
        if (mapped == nullptr)
            return false;
        data_ = static_cast<const std::uint8_t *>(mapped);
        file_size_ = size;
#else
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            return false;
        struct stat st
        {
        };
        if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < static_cast<off_t>(kAcetHeaderSize) ||
            static_cast<std::size_t>(st.st_size) > kAcetMaxFileBytes)
        {
            ::close(fd);
            return false;
        }
        const std::size_t size = static_cast<std::size_t>(st.st_size);
        void *mapped = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        ::close(fd);
        if (mapped == MAP_FAILED)
            return false;
        data_ = static_cast<const std::uint8_t *>(mapped);
        file_size_ = size;
#endif

        if (std::memcmp(data_, "ACET", 4) != 0)
        {
            Close();
            return false;
        }
        const std::uint32_t version = ReadU32LE(data_ + 4);
        if (version != 1U)
        {
            Close();
            return false;
        }

        const std::uint32_t entry_count = ReadU32LE(data_ + 8);
        const std::uint32_t form_count = ReadU32LE(data_ + 12);
        const std::uint32_t pool_off = ReadU32LE(data_ + 16);
        const std::uint32_t pool_len = ReadU32LE(data_ + 20);
        const std::uint32_t expected_crc = ReadU32LE(data_ + 24);

        const std::uint64_t expected_pool_off = static_cast<std::uint64_t>(kAcetHeaderSize) +
                                                static_cast<std::uint64_t>(entry_count) * kAcetEntrySize +
                                                static_cast<std::uint64_t>(form_count) * kAcetFormSize;
        if (expected_pool_off != pool_off || pool_len == 0U ||
            static_cast<std::uint64_t>(pool_off) + static_cast<std::uint64_t>(pool_len) != file_size_ ||
            data_[file_size_ - 1] != 0U)
        {
            Close();
            return false;
        }

        if (ComputeCrc32(data_ + kAcetHeaderSize, file_size_ - kAcetHeaderSize) != expected_crc)
        {
            Close();
            return false;
        }

        entry_count_ = entry_count;
        form_count_ = form_count;
        string_pool_off_ = pool_off;
        string_pool_len_ = pool_len;

        std::string_view prev_word;
        for (std::uint32_t i = 0; i < entry_count_; ++i)
        {
            const std::uint8_t *rec = data_ + kAcetHeaderSize + static_cast<std::size_t>(i) * kAcetEntrySize;
            const std::uint32_t word_off = ReadU32LE(rec + 0);
            const std::uint32_t phon_off = ReadU32LE(rec + 4);
            const std::uint32_t pos_off = ReadU32LE(rec + 8);
            const std::uint32_t gloss_off = ReadU32LE(rec + 12);
            const std::uint32_t flags = ReadU32LE(rec + 16);
            if (word_off >= string_pool_len_ || phon_off >= string_pool_len_ || pos_off >= string_pool_len_ ||
                gloss_off >= string_pool_len_ || (flags != kAcetLevelCet4 && flags != kAcetLevelCet6))
            {
                Close();
                return false;
            }
            const std::string_view word = PoolString(word_off);
            if (i > 0 && !(prev_word < word))
            {
                Close();
                return false;
            }
            prev_word = word;
        }

        const std::size_t forms_base = kAcetHeaderSize + static_cast<std::size_t>(entry_count_) * kAcetEntrySize;
        std::string_view prev_form;
        for (std::uint32_t i = 0; i < form_count_; ++i)
        {
            const std::uint8_t *rec = data_ + forms_base + static_cast<std::size_t>(i) * kAcetFormSize;
            const std::uint32_t form_off = ReadU32LE(rec + 0);
            const std::uint32_t entry_idx = ReadU32LE(rec + 4);
            if (form_off >= string_pool_len_ || entry_idx >= entry_count_)
            {
                Close();
                return false;
            }
            const std::string_view form = PoolString(form_off);
            if (i > 0 && !(prev_form < form))
            {
                Close();
                return false;
            }
            prev_form = form;
        }

        return true;
    }

    const std::uint8_t *data_ = nullptr;
    std::size_t file_size_ = 0;
    std::uint32_t entry_count_ = 0;
    std::uint32_t form_count_ = 0;
    std::uint32_t string_pool_off_ = 0;
    std::uint32_t string_pool_len_ = 0;
};
} // namespace detail

inline std::filesystem::path ResolveDictionaryPath(const std::filesystem::path &vocabulary_dir)
{
    const auto binary = vocabulary_dir / "cet.bin";
    std::error_code ec;
    if (std::filesystem::is_regular_file(binary, ec))
        return binary;
    return vocabulary_dir / "cet.json";
}

class Dictionary
{
  public:
    explicit Dictionary(const std::filesystem::path &path)
    {
        try
        {
            bool use_binary = path.extension() == ".bin";
            if (!use_binary)
            {
                std::ifstream peek(path, std::ios::binary);
                if (!peek)
                    return;
                char magic[4]{};
                if (peek.read(magic, 4) && std::memcmp(magic, "ACET", 4) == 0)
                    use_binary = true;
            }
            if (use_binary)
            {
                binary_ = detail::MappedCetBinary::Open(path);
                return;
            }

            constexpr std::uintmax_t kMaxCetJsonBytes = 16ULL * 1024ULL * 1024ULL;
            std::error_code size_ec;
            if (!std::filesystem::is_regular_file(path, size_ec) || size_ec)
                return;
            const auto json_bytes = std::filesystem::file_size(path, size_ec);
            if (size_ec || json_bytes > kMaxCetJsonBytes)
                return;
            std::ifstream input(path, std::ios::binary);
            if (!input)
                return;
            std::string json_text;
            json_text.resize(static_cast<std::size_t>(json_bytes));
            if (json_bytes > 0 && !input.read(json_text.data(), static_cast<std::streamsize>(json_bytes)))
                json_text.resize(static_cast<std::size_t>(input.gcount()));
            const auto data = nlohmann::json::parse(json_text);
            if (data.value("schema", 0) != 1)
                return;
            for (const auto &row : data.at("entries"))
            {
                Entry entry{row.at("word"), row.at("level"), row.value("phonetic", ""), row.value("pos", ""),
                            row.at("gloss")};
                if (entry.level != "CET4" && entry.level != "CET6")
                    continue;
                entries_[entry.word] = entry;
                for (const auto &form : row.value("forms", std::vector<std::string>{}))
                    forms_.emplace(form, entry.word);
            }
        }
        catch (...)
        {
            binary_.reset();
            entries_.clear();
            forms_.clear();
        }
    }

    std::optional<Entry> Lookup(std::string_view word) const
    {
        std::string normalized;
        normalized.reserve(word.size());
        for (const unsigned char ch : word)
        {
            if (ch >= 'A' && ch <= 'Z')
                normalized.push_back(static_cast<char>(ch + ('a' - 'A')));
            else
                normalized.push_back(static_cast<char>(ch));
        }
        if (binary_)
            return binary_->Lookup(normalized);
        auto found = entries_.find(normalized);
        if (found != entries_.end())
            return found->second;
        const auto form = forms_.find(normalized);
        if (form == forms_.end())
            return std::nullopt;
        found = entries_.find(form->second);
        return found == entries_.end() ? std::nullopt : std::optional<Entry>(found->second);
    }

    std::vector<Entry> Select(const std::string &sentence) const
    {
        static const std::unordered_set<std::string> stop = {
            "a",   "an",    "the",  "i",     "you",   "he",    "she",   "it",    "we",     "they", "me",
            "my",  "your",  "our",  "their", "this",  "that",  "these", "those", "be",     "am",   "is",
            "are", "was",   "were", "been",  "being", "have",  "has",   "had",   "do",     "does", "did",
            "can", "could", "will", "would", "may",   "might", "must",  "shall", "should", "to",   "of",
            "in",  "on",    "at",   "by",    "for",   "with",  "as",    "and",   "or",     "but",  "if",
            "so",  "than",  "then", "not",   "no",    "yes",   "very",  "also",  "some",   "any"};
        std::vector<Entry> selected;
        std::unordered_set<std::string> seen;
        std::unordered_set<std::uint32_t> seen_indices;
        std::string word;
        auto accept = [&] {
            if (stop.count(word) || word.size() < 3)
                return;
            if (binary_)
            {
                const auto idx = binary_->FindEntryOrFormIndex(word);
                if (!idx.has_value())
                    return;
                const std::string_view canonical = binary_->EntryWord(*idx);
                if (stop.count(std::string(canonical)))
                    return;
                if (seen_indices.insert(*idx).second)
                    selected.push_back(binary_->MaterializeEntry(*idx));
                return;
            }
            auto found = entries_.find(word);
            if (found == entries_.end())
            {
                const auto form = forms_.find(word);
                if (form != forms_.end())
                    found = entries_.find(form->second);
            }
            if (found != entries_.end() && seen.insert(found->first).second && !stop.count(found->first))
                selected.push_back(found->second);
        };
        for (unsigned char ch : sentence + " ")
        {
            if (ch >= 'A' && ch <= 'Z')
                word += static_cast<char>(ch + ('a' - 'A'));
            else if (ch >= 'a' && ch <= 'z')
                word += static_cast<char>(ch);
            else
            {
                accept();
                word.clear();
            }
        }
        std::stable_sort(selected.begin(), selected.end(),
                         [](const Entry &a, const Entry &b) { return a.level == "CET6" && b.level != "CET6"; });
        if (selected.size() > 5)
            selected.resize(5);
        return selected;
    }

  private:
    std::shared_ptr<const detail::MappedCetBinary> binary_;
    std::unordered_map<std::string, Entry> entries_;
    std::unordered_map<std::string, std::string> forms_;
};

namespace detail
{
struct SharedDictionaryState
{
    std::mutex read_mutex;
    std::mutex load_mutex;
    std::shared_ptr<const Dictionary> instance;
};

inline SharedDictionaryState &SharedDictionaryStorage()
{
    static SharedDictionaryState state;
    return state;
}

inline std::string FormatEntryLine(const Entry &entry)
{
    std::string text = entry.word + "  [" + entry.level + "]";
    if (!entry.phonetic.empty())
        text += "  /" + entry.phonetic + "/";
    if (!entry.pos.empty())
        text += "  " + entry.pos;
    if (!entry.gloss.empty())
        text += "  " + entry.gloss;
    return text;
}
} // namespace detail

// Blocking: parses `path` once per process (first caller wins), returns the shared immutable instance (never null after
// return).
inline std::shared_ptr<const Dictionary> LoadSharedDictionary(const std::filesystem::path &path)
{
    auto &state = detail::SharedDictionaryStorage();
    {
        std::lock_guard lock(state.read_mutex);
        if (state.instance)
            return state.instance;
    }
    std::lock_guard load_lock(state.load_mutex);
    {
        std::lock_guard lock(state.read_mutex);
        if (state.instance)
            return state.instance;
    }
    auto loaded = std::make_shared<const Dictionary>(path);
    std::lock_guard lock(state.read_mutex);
    state.instance = std::move(loaded);
    return state.instance;
}

// Non-blocking: returns the instance if already loaded, else nullptr.
inline std::shared_ptr<const Dictionary> TrySharedDictionary()
{
    auto &state = detail::SharedDictionaryStorage();
    std::lock_guard lock(state.read_mutex);
    return state.instance;
}

inline std::string Format(const Entry &entry)
{
    return "四六级重点词 · 常见义\n" + detail::FormatEntryLine(entry);
}

inline std::string Format(const std::vector<Entry> &entries)
{
    std::string text;
    for (const auto &entry : entries)
    {
        if (!text.empty())
            text += "\n";
        text += detail::FormatEntryLine(entry);
    }
    return text.empty() ? text : "四六级重点词 · 常见义\n" + text;
}
} // namespace SentenceVocabulary
