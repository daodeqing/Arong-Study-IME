#include "engine.h"

#include "../quanpin/fuzzy_pinyin.h"
#include "shuangpin_query.h"
#include "shuangpin_utils.h"

#include <algorithm>

ShuangpinEngine::ShuangpinEngine(const ShuangpinProfile &profile, metasequoia::RuntimePaths paths)
    : profile_(profile), dictionary_(profile, paths), paths_(std::move(paths))
{
}

std::optional<WordItem> ShuangpinEngine::find_candidate(const std::string &key, const std::string &value)
{
    return dictionary_.find_candidate(key, value);
}

std::vector<WordItem> ShuangpinEngine::query(const QueryRequest &request)
{
    if (!request.valid)
    {
        return {};
    }

    dictionary_.set_sentence_association(request.sentence_association);
    dictionary_.set_fuzzy_pinyin(request.fuzzy_pinyin);

    const std::string pure_input = shuangpin::remove_manual_delimiters(request.raw_input);
    if (pure_input.empty())
    {
        return {};
    }

    const std::string segmentation = shuangpin::segment_input(request.raw_input, profile_);
    return append_fuzzy(dictionary_.generateSeries(pure_input, segmentation, request.raw_input), segmentation,
                        request.fuzzy_pinyin);
}

std::string ShuangpinEngine::expandable_initial_code(const QueryRequest &request) const
{
    if (request.scheme != SchemeType::Shuangpin)
    {
        return {};
    }

    const std::string segmentation = shuangpin::segment_input(request.raw_input, profile_);
    const size_t separator = segmentation.find('\'');
    std::string initial_code = segmentation.substr(0, separator);
    return initial_code.size() == 1 ? initial_code : std::string{};
}

bool ShuangpinEngine::can_expand_initial_candidates(const QueryRequest &request,
                                                    const std::vector<WordItem> &candidates) const
{
    const std::string initial_code = expandable_initial_code(request);
    return !initial_code.empty() && ShuangpinDictionary::can_expand_initial_candidates(initial_code, candidates);
}

bool ShuangpinEngine::expand_initial_candidates(const QueryRequest &request, std::vector<WordItem> &candidates)
{
    const std::string initial_code = expandable_initial_code(request);
    if (initial_code.empty())
    {
        return false;
    }

    return dictionary_.expand_initial_candidates(initial_code, candidates, request.raw_input);
}

int ShuangpinEngine::create_word(std::string pinyin, std::string word)
{
    return dictionary_.create_word(std::move(pinyin), std::move(word));
}

int ShuangpinEngine::update_weight_by_pinyin_and_word(std::string pinyin, std::string word)
{
    return dictionary_.update_weight_by_pinyin_and_word(std::move(pinyin), std::move(word));
}

int ShuangpinEngine::delete_by_pinyin_and_word(std::string pinyin, std::string word)
{
    return dictionary_.delete_by_pinyin_and_word(std::move(pinyin), std::move(word));
}

void ShuangpinEngine::reset_cache()
{
    dictionary_.reset_cache();
    if (fuzzy_dictionary_)
        fuzzy_dictionary_->reset_cache();
}

void ShuangpinEngine::reset_sentence_cache()
{
    dictionary_.reset_sentence_cache();
    if (fuzzy_dictionary_)
        fuzzy_dictionary_->reset_sentence_cache();
}

std::vector<WordItem> ShuangpinEngine::append_fuzzy(std::vector<WordItem> exact, const std::string &raw_segmentation,
                                                    metasequoia::FuzzyPinyinOptions options)
{
    if (!options.rules)
        return exact;
    if (!fuzzy_dictionary_)
        fuzzy_dictionary_ = std::make_unique<QuanpinDictionary>(std::string{}, paths_);
    const auto typed = quanpin::split_segments(raw_segmentation);
    auto fuzzy =
        fuzzy_dictionary_->fuzzy_candidates(shuangpin::to_quanpin_segmentation(raw_segmentation, profile_), options);
    for (auto &item : fuzzy)
    {
        const auto count = quanpin::split_segments(item.pinyin).size();
        if (count > typed.size())
            continue;
        item.pinyin = quanpin::join_segments(quanpin::Segments(typed.begin(), typed.begin() + count));
    }
    return quanpin::merge_fuzzy_candidates(std::move(exact), std::move(fuzzy),
                                           [](const WordItem &item) { return item.pinyin.size(); });
}
