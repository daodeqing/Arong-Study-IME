#pragma once

#include "pinyin_candidate_provider.h"
#include "../core/scheme_type.h"
#include <optional>
#include <string>

class ProviderRegistry
{
  public:
    explicit ProviderRegistry(const ShuangpinProfile &shuangpin_profile = GetXiaoheShuangpinProfile(),
                              metasequoia::RuntimePaths paths = metasequoia::RuntimePaths::legacy());
    ICandidateProvider &resolve(SchemeType scheme_type);
    std::optional<WordItem> find_candidate(SchemeType scheme_type, const std::string &key, const std::string &value);
    bool can_expand_initial_candidates(const QueryRequest &request, const std::vector<WordItem> &candidates) const;
    bool expand_initial_candidates(const QueryRequest &request, std::vector<WordItem> &candidates);
    void reset_cache(SchemeType scheme_type);
    void reset_sentence_cache()
    {
        pinyin_provider_.reset_sentence_cache();
    }
    int create_word(SchemeType scheme_type, std::string pinyin, std::string word);
    int update_weight_by_pinyin_and_word(SchemeType scheme_type, std::string pinyin, std::string word);
    int delete_by_pinyin_and_word(SchemeType scheme_type, std::string pinyin, std::string word);

  private:
    const metasequoia::RuntimePaths paths_;
    PinyinCandidateProvider pinyin_provider_;
};
