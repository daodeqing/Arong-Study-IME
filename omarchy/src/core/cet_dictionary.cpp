#include "core/cet_dictionary.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <fstream>
#endif

namespace arong_study {
namespace {

constexpr std::size_t kHeaderSize = 32;
constexpr std::size_t kEntrySize = 20;
constexpr std::size_t kFormSize = 8;
constexpr std::size_t kMaxDictFileBytes = 64 * 1024 * 1024;
constexpr std::uint32_t kLevelCet4 = 1;
constexpr std::uint32_t kLevelCet6 = 2;

std::uint32_t ReadU32LE(const std::uint8_t *ptr) noexcept {
    return static_cast<std::uint32_t>(ptr[0]) | (static_cast<std::uint32_t>(ptr[1]) << 8) |
           (static_cast<std::uint32_t>(ptr[2]) << 16) | (static_cast<std::uint32_t>(ptr[3]) << 24);
}

std::uint32_t ComputeCrc32(const std::uint8_t *bytes, std::size_t length) noexcept {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1U) ? (0xEDB88320U ^ (c >> 1U)) : (c >> 1U);
            }
            t[i] = c;
        }
        return t;
    }();

    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::size_t i = 0; i < length; ++i) {
        crc = table[(crc ^ bytes[i]) & 0xFFU] ^ (crc >> 8U);
    }
    return crc ^ 0xFFFFFFFFU;
}

std::string NormalizeAsciiLower(std::string_view word) {
    std::string out;
    out.reserve(word.size());
    for (const unsigned char ch : word) {
        if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch + ('a' - 'A')));
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

} // namespace

CetDictionary::~CetDictionary() {
    Close();
}

CetDictionary::CetDictionary(CetDictionary &&other) noexcept
    : data_(other.data_), file_size_(other.file_size_), entry_count_(other.entry_count_),
      form_count_(other.form_count_), string_pool_off_(other.string_pool_off_),
      string_pool_len_(other.string_pool_len_), payload_crc32_(other.payload_crc32_), is_mmap_(other.is_mmap_) {
    other.data_ = nullptr;
    other.file_size_ = 0;
    other.entry_count_ = 0;
    other.form_count_ = 0;
    other.string_pool_off_ = 0;
    other.string_pool_len_ = 0;
    other.payload_crc32_ = 0;
    other.is_mmap_ = false;
}

CetDictionary &CetDictionary::operator=(CetDictionary &&other) noexcept {
    if (this != &other) {
        Close();
        data_ = other.data_;
        file_size_ = other.file_size_;
        entry_count_ = other.entry_count_;
        form_count_ = other.form_count_;
        string_pool_off_ = other.string_pool_off_;
        string_pool_len_ = other.string_pool_len_;
        payload_crc32_ = other.payload_crc32_;
        is_mmap_ = other.is_mmap_;

        other.data_ = nullptr;
        other.file_size_ = 0;
        other.entry_count_ = 0;
        other.form_count_ = 0;
        other.string_pool_off_ = 0;
        other.string_pool_len_ = 0;
        other.payload_crc32_ = 0;
        other.is_mmap_ = false;
    }
    return *this;
}

void CetDictionary::Close() noexcept {
    if (data_ != nullptr) {
#ifndef _WIN32
        if (is_mmap_) {
            ::munmap(const_cast<std::uint8_t *>(data_), file_size_);
        } else {
            delete[] data_;
        }
#else
        delete[] data_;
#endif
    }
    data_ = nullptr;
    file_size_ = 0;
    entry_count_ = 0;
    form_count_ = 0;
    string_pool_off_ = 0;
    string_pool_len_ = 0;
    payload_crc32_ = 0;
    is_mmap_ = false;
}

bool CetDictionary::Open(const std::filesystem::path &path, std::string *error_out) {
    Close();

    auto fail = [&](std::string message) -> bool {
        Close();
        if (error_out != nullptr) {
            *error_out = std::move(message);
        }
        return false;
    };

#ifndef _WIN32
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return fail("Cannot open CET dictionary " + path.string() + ": " + std::strerror(errno));
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        const int err = errno;
        ::close(fd);
        return fail("fstat failed for CET dictionary: " + std::string(std::strerror(err)));
    }
    if (!S_ISREG(st.st_mode) || st.st_size < static_cast<off_t>(kHeaderSize) ||
        static_cast<std::size_t>(st.st_size) > kMaxDictFileBytes) {
        ::close(fd);
        return fail("CET dictionary file is invalid or out of size bounds");
    }
    const std::size_t size = static_cast<std::size_t>(st.st_size);
    void *mapped = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (mapped == MAP_FAILED) {
        return fail("mmap failed for CET dictionary: " + std::string(std::strerror(errno)));
    }
    data_ = static_cast<const std::uint8_t *>(mapped);
    file_size_ = size;
    is_mmap_ = true;
#else
    std::ifstream input(path, std::ios::in | std::ios::binary | std::ios::ate);
    if (!input) {
        return fail("Cannot open CET dictionary " + path.string());
    }
    const std::streamoff size_off = input.tellg();
    if (size_off < static_cast<std::streamoff>(kHeaderSize) || static_cast<std::size_t>(size_off) > kMaxDictFileBytes) {
        return fail("CET dictionary file is invalid or out of size bounds");
    }
    const std::size_t size = static_cast<std::size_t>(size_off);
    input.seekg(0, std::ios::beg);
    auto *buf = new std::uint8_t[size];
    if (!input.read(reinterpret_cast<char *>(buf), static_cast<std::streamsize>(size))) {
        delete[] buf;
        return fail("Failed reading CET dictionary");
    }
    data_ = buf;
    file_size_ = size;
    is_mmap_ = false;
#endif

    if (std::memcmp(data_, "ACET", 4) != 0) {
        return fail("Invalid ACET magic header");
    }
    const std::uint32_t version = ReadU32LE(data_ + 4);
    if (version != 1U) {
        return fail("Unsupported ACET binary version");
    }

    const std::uint32_t entry_count = ReadU32LE(data_ + 8);
    const std::uint32_t form_count = ReadU32LE(data_ + 12);
    const std::uint32_t pool_off = ReadU32LE(data_ + 16);
    const std::uint32_t pool_len = ReadU32LE(data_ + 20);
    const std::uint32_t expected_crc = ReadU32LE(data_ + 24);

    const std::uint64_t expected_pool_off = static_cast<std::uint64_t>(kHeaderSize) +
                                            static_cast<std::uint64_t>(entry_count) * kEntrySize +
                                            static_cast<std::uint64_t>(form_count) * kFormSize;
    if (expected_pool_off != pool_off || pool_len == 0U ||
        static_cast<std::uint64_t>(pool_off) + static_cast<std::uint64_t>(pool_len) != file_size_) {
        return fail("ACET section bounds mismatch");
    }
    if (data_[file_size_ - 1] != 0U) {
        return fail("ACET string pool is not NUL-terminated");
    }

    const std::uint32_t actual_crc = ComputeCrc32(data_ + kHeaderSize, file_size_ - kHeaderSize);
    if (actual_crc != expected_crc) {
        return fail("ACET payload CRC32 mismatch");
    }

    entry_count_ = entry_count;
    form_count_ = form_count;
    string_pool_off_ = pool_off;
    string_pool_len_ = pool_len;
    payload_crc32_ = actual_crc;

    // Validate every record offset & strict sort order once so lookups are 100% OOB-free.
    std::string_view prev_word;
    for (std::uint32_t i = 0; i < entry_count_; ++i) {
        const std::uint8_t *rec = data_ + kHeaderSize + static_cast<std::size_t>(i) * kEntrySize;
        const std::uint32_t word_off = ReadU32LE(rec + 0);
        const std::uint32_t phon_off = ReadU32LE(rec + 4);
        const std::uint32_t pos_off = ReadU32LE(rec + 8);
        const std::uint32_t gloss_off = ReadU32LE(rec + 12);
        const std::uint32_t flags = ReadU32LE(rec + 16);
        if (word_off >= string_pool_len_ || phon_off >= string_pool_len_ || pos_off >= string_pool_len_ ||
            gloss_off >= string_pool_len_ || (flags != kLevelCet4 && flags != kLevelCet6)) {
            return fail("ACET entry record contains out-of-range offset or invalid level");
        }
        const std::string_view word = PoolString(word_off);
        if (i > 0 && !(prev_word < word)) {
            return fail("ACET entry table is not strictly sorted");
        }
        prev_word = word;
    }

    const std::size_t forms_base = kHeaderSize + static_cast<std::size_t>(entry_count_) * kEntrySize;
    std::string_view prev_form;
    for (std::uint32_t i = 0; i < form_count_; ++i) {
        const std::uint8_t *rec = data_ + forms_base + static_cast<std::size_t>(i) * kFormSize;
        const std::uint32_t form_off = ReadU32LE(rec + 0);
        const std::uint32_t entry_idx = ReadU32LE(rec + 4);
        if (form_off >= string_pool_len_ || entry_idx >= entry_count_) {
            return fail("ACET form record contains out-of-range offset or entry index");
        }
        const std::string_view form = PoolString(form_off);
        if (i > 0 && !(prev_form < form)) {
            return fail("ACET form table is not strictly sorted");
        }
        prev_form = form;
    }

#ifndef _WIN32
    if (is_mmap_ && data_ != nullptr && file_size_ > 0) {
        // Release startup validation pages from RSS and hint random binary-search access.
        ::madvise(const_cast<std::uint8_t *>(data_), file_size_, MADV_DONTNEED);
        ::madvise(const_cast<std::uint8_t *>(data_), file_size_, MADV_RANDOM);
    }
#endif

    return true;
}

std::string_view CetDictionary::PoolString(std::uint32_t offset) const noexcept {
    if (data_ == nullptr || offset >= string_pool_len_) {
        return {};
    }
    const char *start = reinterpret_cast<const char *>(data_ + string_pool_off_ + offset);
    const std::size_t max_len = string_pool_len_ - offset;
    const void *nul = std::memchr(start, '\0', max_len);
    const std::size_t len = nul != nullptr ? static_cast<std::size_t>(static_cast<const char *>(nul) - start) : max_len;
    return std::string_view(start, len);
}

CetEntry CetDictionary::ReadEntry(std::uint32_t index) const {
    const std::uint8_t *rec = data_ + kHeaderSize + static_cast<std::size_t>(index) * kEntrySize;
    const std::uint32_t word_off = ReadU32LE(rec + 0);
    const std::uint32_t phon_off = ReadU32LE(rec + 4);
    const std::uint32_t pos_off = ReadU32LE(rec + 8);
    const std::uint32_t gloss_off = ReadU32LE(rec + 12);
    const std::uint32_t flags = ReadU32LE(rec + 16);
    return CetEntry{
        std::string(PoolString(word_off)), flags == kLevelCet6 ? "CET6" : "CET4", std::string(PoolString(phon_off)),
        std::string(PoolString(pos_off)),  std::string(PoolString(gloss_off)),
    };
}

std::optional<std::uint32_t> CetDictionary::FindEntryIndex(std::string_view normalized_word) const noexcept {
    if (data_ == nullptr || normalized_word.empty()) {
        return std::nullopt;
    }

    // 1. Direct headword binary search
    std::uint32_t lo = 0;
    std::uint32_t hi = entry_count_;
    while (lo < hi) {
        const std::uint32_t mid = lo + (hi - lo) / 2U;
        const std::uint8_t *rec = data_ + kHeaderSize + static_cast<std::size_t>(mid) * kEntrySize;
        const std::string_view candidate = PoolString(ReadU32LE(rec));
        if (candidate < normalized_word) {
            lo = mid + 1U;
        } else if (normalized_word < candidate) {
            hi = mid;
        } else {
            return mid;
        }
    }

    // 2. Inflected form binary search
    const std::size_t forms_base = kHeaderSize + static_cast<std::size_t>(entry_count_) * kEntrySize;
    lo = 0;
    hi = form_count_;
    while (lo < hi) {
        const std::uint32_t mid = lo + (hi - lo) / 2U;
        const std::uint8_t *rec = data_ + forms_base + static_cast<std::size_t>(mid) * kFormSize;
        const std::string_view candidate = PoolString(ReadU32LE(rec));
        if (candidate < normalized_word) {
            lo = mid + 1U;
        } else if (normalized_word < candidate) {
            hi = mid;
        } else {
            return ReadU32LE(rec + 4);
        }
    }

    return std::nullopt;
}

std::optional<CetEntry> CetDictionary::Lookup(std::string_view word) const {
    if (!IsLoaded() || word.empty()) {
        return std::nullopt;
    }
    const std::string normalized = NormalizeAsciiLower(word);
    const auto idx = FindEntryIndex(normalized);
    if (!idx.has_value()) {
        return std::nullopt;
    }
    return ReadEntry(*idx);
}

std::vector<CetEntry> CetDictionary::Select(std::string_view sentence, std::size_t max_entries) const {
    if (!IsLoaded() || sentence.empty() || max_entries == 0) {
        return {};
    }
    // Strictly sorted stopword table for zero-allocation binary search.
    static constexpr std::array<std::string_view, 65> kStopWords = {
        "a",    "also",  "am",    "an",     "and", "any",   "are",  "as",   "at",   "be",    "been", "being", "but",
        "by",   "can",   "could", "did",    "do",  "does",  "for",  "had",  "has",  "have",  "he",   "i",     "if",
        "in",   "is",    "it",    "may",    "me",  "might", "must", "my",   "no",   "not",   "of",   "on",    "or",
        "our",  "shall", "she",   "should", "so",  "some",  "than", "that", "the",  "their", "then", "these", "they",
        "this", "those", "to",    "very",   "was", "we",    "were", "will", "with", "would", "yes",  "you",   "your",
    };
    auto is_stop_word = [](std::string_view w) noexcept {
        return std::binary_search(kStopWords.begin(), kStopWords.end(), w);
    };

    struct Candidate {
        std::uint32_t idx;
        bool is_cet6;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(16);
    std::string token;
    token.reserve(24);

    auto accept = [&] {
        if (token.size() < 3 || is_stop_word(token)) {
            return;
        }
        const auto idx = FindEntryIndex(token);
        if (!idx.has_value()) {
            return;
        }
        for (const auto &existing : candidates) {
            if (existing.idx == *idx) {
                return;
            }
        }
        const std::uint8_t *rec = data_ + kHeaderSize + static_cast<std::size_t>(*idx) * kEntrySize;
        const std::string_view headword = PoolString(ReadU32LE(rec + 0));
        if (is_stop_word(headword)) {
            return;
        }
        const bool is_cet6 = (ReadU32LE(rec + 16) == kLevelCet6);
        candidates.push_back(Candidate{*idx, is_cet6});
    };

    for (const unsigned char ch : sentence) {
        if (ch >= 'A' && ch <= 'Z') {
            token.push_back(static_cast<char>(ch + ('a' - 'A')));
        } else if (ch >= 'a' && ch <= 'z') {
            token.push_back(static_cast<char>(ch));
        } else {
            accept();
            token.clear();
        }
    }
    accept();

    if (candidates.empty()) {
        return {};
    }

    // Materialize strings only for the final top max_entries winners (CET6 first, preserving order).
    std::vector<CetEntry> selected;
    selected.reserve(std::min(candidates.size(), max_entries));
    for (const auto &cand : candidates) {
        if (cand.is_cet6) {
            selected.push_back(ReadEntry(cand.idx));
            if (selected.size() >= max_entries) {
                return selected;
            }
        }
    }
    for (const auto &cand : candidates) {
        if (!cand.is_cet6) {
            selected.push_back(ReadEntry(cand.idx));
            if (selected.size() >= max_entries) {
                return selected;
            }
        }
    }
    return selected;
}

std::string CetDictionary::Format(const std::vector<CetEntry> &entries) {
    if (entries.empty()) {
        return {};
    }
    std::string text = "四六级重点词 · 常见义";
    for (const auto &entry : entries) {
        text += "\n";
        text += entry.word + "  [" + entry.level + "]";
        if (!entry.phonetic.empty()) {
            text += "  /" + entry.phonetic + "/";
        }
        if (!entry.pos.empty()) {
            text += "  " + entry.pos;
        }
        text += "  " + entry.gloss;
    }
    return text;
}

} // namespace arong_study
