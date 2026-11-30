#include "core/cet_dictionary.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace {

int g_failures = 0;

void Expect(bool cond, const char *expr, int line) {
    if (!cond) {
        std::cerr << "FAIL at line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define EXPECT(expr) Expect(static_cast<bool>(expr), #expr, __LINE__)

} // namespace

int main() {
    using namespace arong_study;

    const std::filesystem::path cet_path(ARONG_TEST_CET_BIN);
    if (!std::filesystem::exists(cet_path)) {
        std::cerr << "Missing compiled cet.bin at " << cet_path << "\n";
        return EXIT_FAILURE;
    }

    CetDictionary dict;
    std::string err;
    EXPECT(dict.Open(cet_path, &err));
    if (!err.empty()) {
        std::cerr << "Open error: " << err << "\n";
    }
    EXPECT(dict.IsLoaded());
    EXPECT(dict.EntryCount() > 4000);
    EXPECT(dict.FormCount() > 1000);

    // Direct lookup (case-insensitive)
    const auto abandon = dict.Lookup("ABANDON");
    EXPECT(abandon.has_value());
    if (abandon) {
        EXPECT(abandon->word == "abandon");
        EXPECT(abandon->level == "CET4");
        EXPECT(!abandon->gloss.empty());
    }

    // Inflected form lookup -> headword
    const auto abandoned = dict.Lookup("abandoned");
    EXPECT(abandoned.has_value());
    if (abandoned) {
        EXPECT(abandoned->word == "abandon");
    }

    // CET6 prioritization & deduplication & stop-word filtering
    const auto selected =
        dict.Select("The abandoned abbreviations were thoroughly analyzed and abandoned again in academic research.");
    EXPECT(!selected.empty());
    EXPECT(selected.size() <= 5);
    bool seen_cet6_first = false;
    for (std::size_t i = 0; i < selected.size(); ++i) {
        if (i == 0 && selected[i].level == "CET6") {
            seen_cet6_first = true;
        }
        for (std::size_t j = i + 1; j < selected.size(); ++j) {
            EXPECT(selected[i].word != selected[j].word);
        }
    }
    EXPECT(seen_cet6_first);

    const std::string formatted = CetDictionary::Format(selected);
    EXPECT(formatted.find("四六级重点词") != std::string::npos);
    EXPECT(formatted.find("[CET6]") != std::string::npos);

    // Move semantics
    CetDictionary moved(std::move(dict));
    EXPECT(!dict.IsLoaded());
    EXPECT(moved.IsLoaded());
    EXPECT(moved.Lookup("abandon").has_value());

    // Corrupt CRC rejection test
    const std::filesystem::path bad_path =
        std::filesystem::temp_directory_path() / ("arong-bad-cet-" + std::to_string(::getpid()) + ".bin");
    {
        std::ifstream in(cet_path, std::ios::binary);
        std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT(bytes.size() > 64);
        bytes[40] ^= 0x5A;
        std::ofstream out(bad_path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    CetDictionary bad_dict;
    std::string bad_err;
    EXPECT(!bad_dict.Open(bad_path, &bad_err));
    EXPECT(!bad_dict.IsLoaded());
    EXPECT(bad_err.find("CRC32") != std::string::npos);
    std::error_code ec;
    std::filesystem::remove(bad_path, ec);

    // Graceful missing file behavior
    CetDictionary missing;
    EXPECT(!missing.Open("/nonexistent/path/to/cet.bin"));
    EXPECT(!missing.IsLoaded());
    EXPECT(!missing.Lookup("abandon").has_value());
    EXPECT(missing.Select("abandoned abbreviations").empty());

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_cet_dictionary passed (" << moved.EntryCount() << " entries, " << moved.FormCount()
              << " forms)\n";
    return EXIT_SUCCESS;
}
