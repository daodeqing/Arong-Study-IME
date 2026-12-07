#include "word_lattice.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace quanpin
{
namespace
{

constexpr double kNegInf = -std::numeric_limits<double>::infinity();

std::string join_span(const Segments &span)
{
    std::string key;
    for (size_t i = 0; i < span.size(); ++i)
    {
        if (i)
            key.push_back('\'');
        key += span[i];
    }
    return key;
}

size_t syllable_count_from_key(const std::string &key)
{
    if (key.empty())
        return 0;
    size_t n = 1;
    for (char c : key)
    {
        if (c == '\'')
            ++n;
    }
    return n;
}

struct LatticeEdge
{
    size_t end = 0;
    std::string word;
    std::string key;
    std::int64_t weight = 0;
    // Context-free part of the edge score: the heuristic when there is no
    // model, the dictionary tiebreak when there is one.
    double base_score = 0;
    // Vocabulary index of `word`, resolved once instead of per hypothesis.
    ngram::WordIndex index = 0;
};

// Fallback scorer, used only when no language model is available. Kept on the
// natural-log scale it was written on: nothing mixes it with model scores,
// because the choice is made once per decode, not per edge.
double heuristic_log_prob(std::int64_t weight, size_t syllables, const WordLatticeOptions &options)
{
    const double w = weight > 0 ? static_cast<double>(weight) : 1.0;
    const double z = options.unigram_z > 1.0 ? options.unigram_z : 1e6;
    const double lp = std::log(w);
    // Single-character rows in msime.db are raw corpus counts (often 1e6+);
    // multi-syllable rows are phrase weights on a much smaller scale.
    // libpinyin stores comparable log-probabilities; we approximate that by
    // down-projecting unigrams and giving dictionary phrases a length bonus.
    if (syllables <= 1)
        return lp - std::log(z);
    return lp + options.phrase_length_bonus * static_cast<double>(syllables);
}

// log10 of the dictionary weight, scaled down to a tiebreak. See
// WordLatticeOptions::dictionary_tiebreak for why it has to stay this small.
double dictionary_tiebreak(std::int64_t weight, const WordLatticeOptions &options)
{
    const double w = weight > 0 ? static_cast<double>(weight) : 1.0;
    return options.dictionary_tiebreak * std::log10(w);
}

// log10 P(词|拼音)，用跨度内的权重占比近似。语言模型只认汉字，「卷」「而」这种
// 字它见得多，可它根本不该被 gun / neng 召回——词库里这些多音行权重是 0，占比
// 一算就掉到底，先验替模型补上「这个读音对不对」这一维。
double reading_prior(std::int64_t weight, std::int64_t span_total, const WordLatticeOptions &options)
{
    if (options.reading_prior <= 0 || span_total <= 0)
        return 0;
    const double w = weight > 0 ? static_cast<double>(weight) : 0.0;
    const double share = (w + 1.0) / (static_cast<double>(span_total) + 1.0);
    const double threshold = options.reading_prior_share > 0 ? options.reading_prior_share : 1.0;
    if (share >= threshold)
        return 0;
    const double floor = options.reading_prior_floor > 0 ? -options.reading_prior_floor : kNegInf;
    return options.reading_prior * (std::max)(std::log10(share / threshold), floor);
}

struct Hyp
{
    double score = kNegInf;
    int prev_pos = -1;
    int prev_idx = -1;
    std::string word;
    std::string key;
    // Trailing n-gram context of this path. Unused (and left zeroed) when
    // decoding with the heuristic.
    ngram::State state;
};

void keep_beam(std::vector<Hyp> &column, int beam)
{
    if (static_cast<int>(column.size()) <= beam)
        return;
    std::partial_sort(column.begin(), column.begin() + beam, column.end(),
                      [](const Hyp &a, const Hyp &b) { return a.score > b.score; });
    column.resize(static_cast<size_t>(beam));
}

// The model actually usable for this decode, or null to run the heuristic.
const ngram::LanguageModel *active_model(const WordLatticeOptions &options)
{
    if (options.language_model && options.language_model->valid())
        return options.language_model;
    return nullptr;
}

std::vector<std::vector<LatticeEdge>> build_graph(const Segments &syllables, const WordLatticeLookup &lookup,
                                                  const WordLatticeOptions &options)
{
    const ngram::LanguageModel *model = active_model(options);
    const size_t n = syllables.size();
    std::vector<std::vector<LatticeEdge>> graph(n);
    const size_t max_len = static_cast<size_t>(std::max(1, options.max_phrase_syllables));
    std::unordered_map<std::string, std::vector<LatticeLexeme>> span_cache;
    for (size_t start = 0; start < n; ++start)
    {
        const size_t max_end = (std::min)(n, start + max_len);
        for (size_t end = start + 1; end <= max_end; ++end)
        {
            Segments span(syllables.begin() + static_cast<std::ptrdiff_t>(start),
                          syllables.begin() + static_cast<std::ptrdiff_t>(end));
            const std::string span_key = join_span(span);
            auto cached = span_cache.find(span_key);
            if (cached == span_cache.end())
                cached = span_cache.emplace(span_key, lookup(span)).first;
            const auto &rows = cached->second;
            const size_t take = (std::min)(rows.size(), static_cast<size_t>(std::max(0, options.span_limit)));
            // 先验的分母：跨度内实际参与解码、读音相同的那些行。行数被 span_limit 截断，
            // 截掉的都是权重最低的尾巴，对和的影响可以忽略。按读音分开求和：模糊音把别的
            // 读音的行混进同一跨度，算进一个分母会把敲出读音的行的占比压低。
            std::unordered_map<std::string, std::int64_t> reading_totals;
            for (size_t i = 0; i < take; ++i)
                reading_totals[rows[i].key] += rows[i].weight > 0 ? rows[i].weight : 0;
            for (size_t i = 0; i < take; ++i)
            {
                const auto &row = rows[i];
                if (row.value.empty())
                    continue;
                LatticeEdge edge;
                edge.end = end;
                edge.word = row.value;
                edge.key = row.key.empty() ? span_key : row.key;
                edge.weight = row.weight;
                if (model)
                {
                    edge.index = model->index(edge.word);
                    edge.base_score = dictionary_tiebreak(edge.weight, options) +
                                      reading_prior(edge.weight, reading_totals[row.key], options);
                }
                else
                {
                    edge.base_score = heuristic_log_prob(edge.weight, end - start, options);
                }
                edge.base_score -= row.penalty;
                graph[start].push_back(std::move(edge));
            }
        }
    }
    return graph;
}

size_t utf8_codepoints(const std::string &text)
{
    size_t n = 0;
    for (unsigned char c : text)
    {
        if ((c & 0xC0) != 0x80)
            ++n;
    }
    return n;
}

bool covers_all_syllables(const WordItem &item, size_t n_syllables)
{
    if (n_syllables == 0)
        return false;
    if (utf8_codepoints(item.word) == n_syllables)
        return true;
    if (!item.canonical_pinyin.empty() && syllable_count_from_key(item.canonical_pinyin) == n_syllables)
        return true;
    return false;
}

} // namespace

size_t generated_sentence_insert_position(const std::vector<WordItem> &candidates, const Segments &syllables)
{
    if (syllables.empty())
        return 0;

    // 只有「键与输入完全相等」才算精确命中。音节数相等是不够的：词库查不到精确键时
    // 会退到前缀区间扫描（key >= "gun'qi" AND key < …），gun'qi 因此会捞出 gun'qiu
    // 的「滚球」——同样 2 个音节 2 个字，按音节数判会被误认成精确命中，把整句压到
    // 它们后面。模糊音展开出来的行同理，键与输入不同，也不该挡住整句。
    const std::string typed_key = join_span(syllables);
    const auto is_exact_full_key_hit = [&](const WordItem &item) {
        if (item.source != CandidateSource::Database && item.source != CandidateSource::UserDatabase)
            return false;
        if (!item.canonical_pinyin.empty())
            return item.canonical_pinyin == typed_key;
        // 没带 canonical key 的行无从比对，退回旧的字数判断。词典层现在每一行都带
        // key，这条只为不给历史路径制造回归。
        return covers_all_syllables(item, syllables.size());
    };

    size_t insert_at = 0;
    while (insert_at < candidates.size() && is_exact_full_key_hit(candidates[insert_at]))
        ++insert_at;
    return insert_at;
}

std::vector<LatticePath> decode_word_lattice(const Segments &syllables, const WordLatticeLookup &lookup,
                                             const WordLatticeOptions &options)
{
    if (syllables.empty() || !lookup)
        return {};

    const size_t n = syllables.size();
    const ngram::LanguageModel *model = active_model(options);
    const auto graph = build_graph(syllables, lookup, options);
    std::vector<std::vector<Hyp>> columns(n + 1);
    Hyp start;
    start.score = 0.0;
    // Not begin_state(): the shipped sc.lm is built from an ARPA without
    // <s>/</s>, so a sentence-start context would only carry a word the model
    // has no n-grams for. Starting from the empty context makes the first word
    // score as a plain unigram, which is what that model can actually express.
    if (model)
        start.state = model->null_state();
    columns[0].push_back(std::move(start));

    for (size_t pos = 0; pos < n; ++pos)
    {
        keep_beam(columns[pos], options.beam);
        if (columns[pos].empty())
            continue;
        for (int hi = 0; hi < static_cast<int>(columns[pos].size()); ++hi)
        {
            const Hyp &hyp = columns[pos][static_cast<size_t>(hi)];
            for (const auto &edge : graph[pos])
            {
                Hyp next;
                next.score = hyp.score + edge.base_score;
                if (model)
                    next.score += model->score(hyp.state, edge.index, next.state);
                next.prev_pos = static_cast<int>(pos);
                next.prev_idx = hi;
                next.word = edge.word;
                next.key = edge.key;
                columns[edge.end].push_back(std::move(next));
            }
        }
    }

    auto &final_col = columns[n];
    if (final_col.empty())
        return {};
    std::sort(final_col.begin(), final_col.end(), [](const Hyp &a, const Hyp &b) { return a.score > b.score; });
    const int take = (std::min)(options.nbest, static_cast<int>(final_col.size()));

    std::vector<LatticePath> paths;
    paths.reserve(static_cast<size_t>(take));
    std::unordered_set<std::string> seen;
    for (int i = 0; i < static_cast<int>(final_col.size()) && static_cast<int>(paths.size()) < take; ++i)
    {
        LatticePath path;
        path.log_prob = final_col[static_cast<size_t>(i)].score;
        int pos = static_cast<int>(n);
        int idx = i;
        std::vector<std::string> keys;
        while (pos > 0 && idx >= 0)
        {
            const Hyp &h = columns[static_cast<size_t>(pos)][static_cast<size_t>(idx)];
            path.words.push_back(h.word);
            keys.push_back(h.key);
            pos = h.prev_pos;
            idx = h.prev_idx;
        }
        std::reverse(path.words.begin(), path.words.end());
        std::reverse(keys.begin(), keys.end());
        for (const auto &w : path.words)
            path.sentence += w;
        for (size_t k = 0; k < keys.size(); ++k)
        {
            if (k)
                path.key.push_back('\'');
            path.key += keys[k];
        }
        if (path.sentence.empty() || !seen.insert(path.sentence).second)
            continue;
        paths.push_back(std::move(path));
    }
    return paths;
}

void merge_lattice_candidates(std::vector<WordItem> &candidates, const Segments &syllables,
                              const WordLatticeLookup &lookup, const std::string &typed_pinyin,
                              const WordLatticeOptions &options)
{
    if (!lookup || syllables.size() < 2 || !options.include_lattice_best)
        return;
    if (!has_only_complete_pinyin_segments(syllables))
        return;

    const auto paths = decode_word_lattice(syllables, lookup, options);
    if (paths.empty())
        return;

    std::unordered_set<std::string> already;
    for (const auto &item : candidates)
        already.insert(item.word);

    const LatticePath *selected_path = nullptr;
    for (const LatticePath &path : paths)
    {
        if (already.find(path.sentence) != already.end())
        {
            if (options.show_next_on_duplicate)
                continue;
            break;
        }
        selected_path = &path;
        break;
    }
    if (selected_path == nullptr)
        return;

    // Often negative (log-space). Ranking is insert order, not weight.
    const auto weight = static_cast<std::int64_t>(selected_path->log_prob * 1000.0);
    WordItem item(typed_pinyin, selected_path->sentence, weight, CandidateSource::Generated, selected_path->key);
    item.sentence_association = true;

    const size_t insert_at = generated_sentence_insert_position(candidates, syllables);
    candidates.insert(candidates.begin() + static_cast<std::ptrdiff_t>(insert_at), std::move(item));
}

} // namespace quanpin
