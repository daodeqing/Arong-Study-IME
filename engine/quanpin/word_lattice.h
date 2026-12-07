#pragma once

#include "../core/word_item.h"
#include "engine/ngram/language_model.h"
#include "quanpin_utils.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace quanpin
{

// Phrase-graph + Viterbi beam search over dictionary spans.
// The graph (which words can cover which syllable spans) comes from the
// dictionary; the path score comes from the kenlm trigram in
// engine/ngram. Each hypothesis carries the language model state, so an edge is
// scored as log10 P(word | previous two words) exactly like libime's decoder.
// Dictionary weight only survives as a bounded tiebreak: it decides the order of
// words the language model cannot distinguish (both unseen), and cannot
// outweigh a real n-gram difference.
//
// Without a model (sc.lm missing or unreadable) the decoder falls back to the
// previous uncalibrated unigram heuristic so the IME still produces sentences.
//
// Ranking when merging into an existing candidate list:
//   1. SQLite rows whose key equals the typed syllables exactly
//      (CandidateSource::Database / UserDatabase)
//   2. Lattice full-cover sentences (CandidateSource::Generated)
//   3. Prefix-range and fuzzy rows
// Lattice never displaces the leading run of exact-key hits (e.g. 高碳钢 for
// gktjgh).
//
// merge_lattice_candidates only runs at 2+ complete syllables. Single-syllable
// keys are fully covered by exact SQLite lookup. Abbreviated quanpin segments
// (g'k't) are rejected so WordItem.canonical_pinyin stays a complete
// pronunciation.
//
// Lattice WordItem.weight is log_prob * 1000 and is often negative. List
// order is the ranking; do not sort these rows by weight.

struct LatticeLexeme
{
    std::string key;
    std::string value;
    std::int64_t weight = 0;
    // Penalty subtracted from the edge score (same unit as path score). Fuzzy-reading
    // rows carry a penalty so exact-reading paths remain preferred.
    double penalty = 0.0;
};

using WordLatticeLookup = std::function<std::vector<LatticeLexeme>(const Segments &span)>;

struct LatticePath
{
    std::string sentence;
    std::string key;
    double log_prob = 0;
    std::vector<std::string> words;
};

struct WordLatticeOptions
{
    int beam = 32;
    int nbest = 5;
    // Whether the lattice's best path should become a visible candidate.
    bool include_lattice_best = true;
    // When top-1 duplicates an existing candidate, continue down n-best until a distinct sentence is found.
    bool show_next_on_duplicate = false;
    // Cap on lexemes per span (injected lookups). The DB lookup applies the
    // same cap itself, inside query_exact_segmentations_keyed_flat.
    int span_limit = 32;
    int max_phrase_syllables = 7;
    // The trigram that scores paths. Null (or an unloadable model) selects the
    // heuristic below. Borrowed, not owned; must outlive the call.
    const ngram::LanguageModel *language_model = nullptr;
    // Weight of the dictionary tiebreak, in log10 units per decade of
    // msime.db weight. Deliberately small: the largest plausible weight spread
    // is ~7 decades, so the tiebreak tops out around 0.07 and can only reorder
    // words the model scores identically (in practice, two unknown words that
    // both took the -7.78 penalty).
    double dictionary_tiebreak = 0.01;
    // Reading prior penalty in log10 units to suppress zero-weight rare readings.
    double reading_prior = 1.0;
    double reading_prior_share = 0.01;
    double reading_prior_floor = 5.0;
    // Only used when language_model is unusable. Heuristic unigram normalizer
    // vs phrase-length bonus; single-char msime.db weights are corpus counts
    // while phrase weights are a smaller scale. Never calibrated.
    double unigram_z = 1e6;
    double phrase_length_bonus = 3.0;
};

// Index where a whole-sentence candidate belongs: just past the leading run of
// Database/UserDatabase hits whose key equals the typed syllables exactly.
size_t generated_sentence_insert_position(const std::vector<WordItem> &candidates, const Segments &syllables);

std::vector<LatticePath> decode_word_lattice(const Segments &syllables, const WordLatticeLookup &lookup,
                                             const WordLatticeOptions &options = {});

void merge_lattice_candidates(std::vector<WordItem> &candidates, const Segments &syllables,
                              const WordLatticeLookup &lookup, const std::string &typed_pinyin,
                              const WordLatticeOptions &options = {});

} // namespace quanpin
