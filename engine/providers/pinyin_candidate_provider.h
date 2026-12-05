#pragma once

#include "candidate_provider.h"
#include "../quanpin/engine.h"
#include "../shuangpin/engine.h"
#include <mutex>

class PinyinCandidateProvider : public ICandidateProvider
{
  public:
    explicit PinyinCandidateProvider(const ShuangpinProfile &shuangpin_profile = GetXiaoheShuangpinProfile(),
                                     metasequoia::RuntimePaths paths = metasequoia::RuntimePaths::legacy());
    std::vector<WordItem> query(const QueryRequest &request) override;
    std::optional<WordItem> find_candidate(SchemeType scheme, const std::string &key,
                                           const std::string &value) override;
    bool can_expand_initial_candidates(const QueryRequest &request, const std::vector<WordItem> &candidates) const;
    bool expand_initial_candidates(const QueryRequest &request, std::vector<WordItem> &candidates);
    // 双拼直接辅助码，见 ShuangpinEngine::resolve_direct_helpcode。
    bool resolve_direct_helpcode(QueryRequest &request);
    void reset_cache() override;
    void reset_sentence_cache();
    int create_word(SchemeType scheme, std::string pinyin, std::string word) override;
    int update_weight_by_pinyin_and_word(SchemeType scheme, std::string pinyin, std::string word) override;
    int delete_by_pinyin_and_word(SchemeType scheme, std::string pinyin, std::string word) override;
    int cache_dynamic_candidate(SchemeType scheme, const std::string &pinyin, const std::string &word,
                                CandidateSource source) override;
    int cache_dynamic_candidate_for_request(const QueryRequest &request, const std::string &word,
                                            CandidateSource source) override;

    void set_helpcode_keymap(HelpcodeUtils::SharedKeymap table);

  private:
    ShuangpinEngine &shuangpin() const;

    const ShuangpinProfile shuangpin_profile_;
    const metasequoia::RuntimePaths paths_;
    QuanpinEngine quanpin_engine_;
    mutable std::mutex shuangpin_mutex_;
    mutable std::optional<ShuangpinEngine> shuangpin_engine_;
    HelpcodeUtils::SharedKeymap helpcode_keymap_;
};
