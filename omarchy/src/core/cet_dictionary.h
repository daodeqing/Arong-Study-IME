#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arong_study {

struct CetEntry {
    std::string word;
    std::string level;
    std::string phonetic;
    std::string pos;
    std::string gloss;

    bool operator==(const CetEntry &) const = default;
};

class CetDictionary {
public:
    CetDictionary() = default;
    ~CetDictionary();

    CetDictionary(const CetDictionary &) = delete;
    CetDictionary &operator=(const CetDictionary &) = delete;

    CetDictionary(CetDictionary &&other) noexcept;
    CetDictionary &operator=(CetDictionary &&other) noexcept;

    bool Open(const std::filesystem::path &path, std::string *error_out = nullptr);
    void Close() noexcept;

    bool IsLoaded() const noexcept {
        return data_ != nullptr;
    }
    std::size_t EntryCount() const noexcept {
        return entry_count_;
    }
    std::size_t FormCount() const noexcept {
        return form_count_;
    }
    std::uint32_t PayloadCrc32() const noexcept {
        return payload_crc32_;
    }

    std::optional<CetEntry> Lookup(std::string_view word) const;
    std::vector<CetEntry> Select(std::string_view sentence, std::size_t max_entries = 5) const;

    static std::string Format(const std::vector<CetEntry> &entries);

private:
    std::string_view PoolString(std::uint32_t offset) const noexcept;
    CetEntry ReadEntry(std::uint32_t index) const;
    std::optional<std::uint32_t> FindEntryIndex(std::string_view normalized_word) const noexcept;

    const std::uint8_t *data_ = nullptr;
    std::size_t file_size_ = 0;
    std::uint32_t entry_count_ = 0;
    std::uint32_t form_count_ = 0;
    std::uint32_t string_pool_off_ = 0;
    std::uint32_t string_pool_len_ = 0;
    std::uint32_t payload_crc32_ = 0;
    bool is_mmap_ = false;
};

} // namespace arong_study
