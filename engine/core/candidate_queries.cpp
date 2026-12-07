#include "candidate_queries.h"
#include "data_path.h"
#include "../contracts/assets/assets.h"
#include <algorithm>
#include <cctype>
#include <iterator>
#include <unordered_set>
namespace metasequoia
{
std::vector<WordItem> CandidateQueries::mixed(std::vector<WordItem> candidates, const std::string &prefix,
                                              SchemeType scheme, EnglishInputOptions english_options,
                                              bool dedicated_english)
{
    if (!english_options.mixed_candidates || dedicated_english ||
        (scheme != SchemeType::Quanpin && scheme != SchemeType::Shuangpin))
    {
        return candidates;
    }

    if (prefix.empty())
    {
        return candidates;
    }

    std::unordered_set<std::string> seen;
    for (const auto &candidate : candidates)
    {
        seen.insert(candidate.word);
    }

    const auto collect_unique = [&](std::vector<WordItem> items) {
        std::vector<WordItem> unique;
        unique.reserve(items.size());
        for (auto &candidate : items)
        {
            if (seen.insert(candidate.word).second)
            {
                unique.push_back(std::move(candidate));
            }
        }
        return unique;
    };

    std::vector<WordItem> english_candidates;
    const bool lower_ascii_prefix = std::all_of(
        prefix.begin(), prefix.end(), [](unsigned char character) { return character >= 'a' && character <= 'z'; });
    if (prefix.size() >= english_options.minimum_prefix && lower_ascii_prefix)
    {
        english_candidates = collect_unique(english_dictionary().query_mixed_prefix(prefix));
    }

    std::size_t priority_slot = std::min<std::size_t>(1, candidates.size());
    if (!english_candidates.empty())
    {
        candidates.insert(candidates.begin() + static_cast<std::ptrdiff_t>(priority_slot),
                          std::move(english_candidates.front()));
        english_candidates.erase(english_candidates.begin());
        ++priority_slot;
    }

    candidates.insert(candidates.end(), std::make_move_iterator(english_candidates.begin()),
                      std::make_move_iterator(english_candidates.end()));
    return candidates;
}

EnglishDictionary &CandidateQueries::english_dictionary()
{
    if (!english_dictionary_)
    {
        english_dictionary_ =
            std::make_unique<EnglishDictionary>(path_to_utf8(paths_.dictionary(assets::english_dictionary)), false,
                                                path_to_utf8(paths_.resource(assets::translations)));
    }
    return *english_dictionary_;
}

} // namespace metasequoia
