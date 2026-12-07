#pragma once
#include "../quanpin/quanpin_dictionary.h"

#include "../core/query_request.h"
#include "../core/word_item.h"
#include "shuangpin_dictionary.h"
#include <string>
#include <vector>

class ShuangpinEngine
{
  public:
    explicit ShuangpinEngine(const ShuangpinProfile &profile = GetXiaoheShuangpinProfile(),
                             metasequoia::RuntimePaths paths = metasequoia::RuntimePaths::legacy());
    std::vector<WordItem> query(const QueryRequest &request);
    bool can_expand_initial_candidates(const QueryRequest &request, const std::vector<WordItem> &candidates) const;
    bool expand_initial_candidates(const QueryRequest &request, std::vector<WordItem> &candidates);
    std::optional<WordItem> find_candidate(const std::string &key, const std::string &value);
    int create_word(std::string pinyin, std::string word);
    int update_weight_by_pinyin_and_word(std::string pinyin, std::string word);
    int delete_by_pinyin_and_word(std::string pinyin, std::string word);
    void reset_cache();
    void reset_sentence_cache();

  private:
    const ShuangpinProfile profile_;
    ShuangpinDictionary dictionary_;
    std::unique_ptr<QuanpinDictionary> fuzzy_dictionary_;
    metasequoia::RuntimePaths paths_;
    std::string expandable_initial_code(const QueryRequest &request) const;
    std::vector<WordItem> append_fuzzy(std::vector<WordItem> exact, const std::string &raw_segmentation,
                                       metasequoia::FuzzyPinyinOptions options);
};
