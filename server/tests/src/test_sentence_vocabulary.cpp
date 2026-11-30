#include "tests/includes/test_framework.h"
#include "cloud/sentence_vocabulary.h"
#include "mixed/english_abbreviations.h"
#include <filesystem>
#include <string>
#include <unordered_set>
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
