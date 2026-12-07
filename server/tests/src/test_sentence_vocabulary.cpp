#include "tests/includes/test_framework.h"
#include "cloud/sentence_vocabulary.h"
#include "mixed/english_abbreviations.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>

TEST_CASE(sentence_learning_words_are_local_deduplicated_and_bounded)
{
    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "assets" /
                      "vocabulary" / "cet.json";
    const SentenceVocabulary::Dictionary dictionary(path);
    const auto words = dictionary.Select(
        "The environment requires sustainable development. Developed countries improve communication.");
    REQUIRE(!words.empty());
    REQUIRE(words.size() <= 5);
    const auto lookup = dictionary.Lookup("Environments");
    REQUIRE(lookup.has_value());
    REQUIRE_EQ(lookup->word, std::string("environment"));
    REQUIRE_EQ(lookup->level, std::string("CET4"));
    REQUIRE(SentenceVocabulary::Format(*lookup).find("环境") != std::string::npos);
    std::unordered_set<std::string> seen;
    for (const auto &word : words)
    {
        REQUIRE(seen.insert(word.word).second);
        REQUIRE(word.level == "CET4" || word.level == "CET6");
        REQUIRE(!word.gloss.empty());
        REQUIRE(word.word != "the");
    }
    REQUIRE(SentenceVocabulary::Dictionary(path / "missing").Select("environment").empty());
    REQUIRE_EQ(EnglishAbbreviations::Canonical("ai"), std::string("AI"));
    REQUIRE_EQ(EnglishAbbreviations::Canonical("api"), std::string("API"));
    REQUIRE_EQ(EnglishAbbreviations::Canonical("cpu"), std::string("CPU"));
    REQUIRE_EQ(EnglishAbbreviations::Canonical("github"), std::string("GitHub"));
    REQUIRE(EnglishAbbreviations::Canonical("a").empty());
}

TEST_CASE(sentence_vocabulary_format_handles_empty_pos_and_shared_dictionary)
{
    const SentenceVocabulary::Entry empty_pos{"environment", "CET4", "ɪnˈvaɪrənmənt", "", "环境"};
    const std::string single = SentenceVocabulary::Format(empty_pos);
    REQUIRE(single.find("    ") == std::string::npos);
    REQUIRE_EQ(single, std::string("四六级重点词 · 常见义\nenvironment  [CET4]  /ɪnˈvaɪrənmənt/  环境"));

    const SentenceVocabulary::Entry bare{"algorithm", "CET6", "", "", "算法"};
    const std::string batch = SentenceVocabulary::Format(std::vector<SentenceVocabulary::Entry>{empty_pos, bare});
    REQUIRE(batch.find("    ") == std::string::npos);
    REQUIRE_EQ(
        batch,
        std::string("四六级重点词 · 常见义\nenvironment  [CET4]  /ɪnˈvaɪrənmənt/  环境\nalgorithm  [CET6]  算法"));

    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "assets" /
                      "vocabulary" / "cet.json";
    const auto loaded = SentenceVocabulary::LoadSharedDictionary(path);
    REQUIRE(loaded != nullptr);
    const auto tried = SentenceVocabulary::TrySharedDictionary();
    REQUIRE(tried.get() == loaded.get());
    const auto second = SentenceVocabulary::LoadSharedDictionary(path / "missing");
    REQUIRE(second.get() == loaded.get());
    REQUIRE(loaded->Lookup("environment").has_value());
}

TEST_CASE(sentence_vocabulary_mmap_acet_bin_matches_json_and_rejects_corruption)
{
    const auto json_path = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "assets" /
                           "vocabulary" / "cet.json";
    const auto bin_path = std::filesystem::path(MSIME_CET_BIN_PATH);
    REQUIRE(std::filesystem::is_regular_file(bin_path));

    const SentenceVocabulary::Dictionary json_dict(json_path);
    const SentenceVocabulary::Dictionary bin_dict(bin_path);

    const auto json_lookup = json_dict.Lookup("Environments");
    const auto bin_lookup = bin_dict.Lookup("Environments");
    REQUIRE(json_lookup.has_value());
    REQUIRE(bin_lookup.has_value());
    REQUIRE_EQ(bin_lookup->word, json_lookup->word);
    REQUIRE_EQ(bin_lookup->level, json_lookup->level);
    REQUIRE_EQ(bin_lookup->gloss, json_lookup->gloss);

    const std::string sample =
        "The environment requires sustainable development. Developed countries improve communication.";
    const auto json_selected = json_dict.Select(sample);
    const auto bin_selected = bin_dict.Select(sample);
    REQUIRE_EQ(bin_selected.size(), json_selected.size());
    for (std::size_t i = 0; i < bin_selected.size(); ++i)
    {
        REQUIRE_EQ(bin_selected[i].word, json_selected[i].word);
        REQUIRE_EQ(bin_selected[i].level, json_selected[i].level);
    }

    const auto temp_dir =
        std::filesystem::temp_directory_path() /
        ("msime_cet_bin_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(temp_dir);

    REQUIRE_EQ(SentenceVocabulary::ResolveDictionaryPath(temp_dir), temp_dir / "cet.json");
    std::filesystem::copy_file(bin_path, temp_dir / "cet.bin");
    REQUIRE_EQ(SentenceVocabulary::ResolveDictionaryPath(temp_dir), temp_dir / "cet.bin");

    // Flip a payload byte so CRC32 fails -> must return empty without crashing.
    std::ifstream in(bin_path, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE(bytes.size() > 64);
    bytes[40] ^= 0x5A;
    {
        std::ofstream corrupt(temp_dir / "corrupt.bin", std::ios::binary);
        corrupt.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    const SentenceVocabulary::Dictionary corrupt_dict(temp_dir / "corrupt.bin");
    REQUIRE(!corrupt_dict.Lookup("environment").has_value());
    REQUIRE(corrupt_dict.Select(sample).empty());

    // Truncated .bin must also yield empty dictionary cleanly without JSON fallback.
    {
        std::ofstream trunc(temp_dir / "truncated.bin", std::ios::binary);
        trunc.write("AC", 2);
    }
    const SentenceVocabulary::Dictionary trunc_dict(temp_dir / "truncated.bin");
    REQUIRE(!trunc_dict.Lookup("environment").has_value());

    std::error_code ec;
    std::filesystem::remove_all(temp_dir, ec);
}
