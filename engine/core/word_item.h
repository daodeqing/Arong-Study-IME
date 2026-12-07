#pragma once

#include "scheme_type.h"
#include <string>
#include <cstdint>
#include <utility>

enum class CandidateSource
{
    Database,
    UserDatabase,
    EnglishDictionary,
    Generated,
};

struct WordItem
{
    // The input code matched by this candidate.  This remains scheme/raw-input
    // oriented because composition advancement must consume exactly what the
    // user typed (including abbreviated pinyin).
    std::string pinyin;
    // The complete quanpin key read from the database.  It is deliberately
    // separate from pinyin: abbreviated quanpin and shuangpin candidates use
    // their typed code for advancement, but phrase creation must persist a
    // complete, unambiguous pronunciation.
    std::string canonical_pinyin;
    std::string word;
    std::int64_t weight = 0;
    CandidateSource source = CandidateSource::Database;
    // Scheme that produced this candidate (Quanpin or Shuangpin).
    SchemeType scheme = SchemeType::Quanpin;
    int fixed_position = 0;
    bool fuzzy = false; // Matched typed code may differ from canonical pronunciation.
    // Non-empty when produced from an autocorrection rule (holds the original typed slice).
    std::string corrected_from;
    // True only for whole-sentence candidates synthesized by the word-lattice decoder.
    // Candidate windows rely on this flag rather than CandidateSource::Generated alone
    // because Generated may also be used by synthetic passthrough/English candidates.
    bool sentence_association = false;

    WordItem() = default;
    WordItem(std::string pinyin_value, std::string word_value, std::int64_t weight_value,
             CandidateSource source_value = CandidateSource::Database, std::string canonical_pinyin_value = {})
        : pinyin(std::move(pinyin_value)), canonical_pinyin(std::move(canonical_pinyin_value)),
          word(std::move(word_value)), weight(weight_value), source(source_value)
    {
    }
};
