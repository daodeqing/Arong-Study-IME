#include "pinyin_candidate_provider.h"
#include "../core/scheme_type.h"
#include "../shuangpin/shuangpin_query.h"
#include "../shuangpin/shuangpin_utils.h"

PinyinCandidateProvider::PinyinCandidateProvider(const ShuangpinProfile &shuangpin_profile,
                                                 metasequoia::RuntimePaths paths)
    : shuangpin_profile_(shuangpin_profile), paths_(std::move(paths)), quanpin_engine_(paths_)
{
}

ShuangpinEngine &PinyinCandidateProvider::shuangpin() const
{
    std::lock_guard lock(shuangpin_mutex_);
    if (!shuangpin_engine_)
    {
        shuangpin_engine_.emplace(shuangpin_profile_, paths_);
    }
    return *shuangpin_engine_;
}

std::vector<WordItem> PinyinCandidateProvider::query(const QueryRequest &request)
{
    if (!request.valid)
    {
        return {};
    }

    std::vector<WordItem> candidates;
    if (request.scheme == SchemeType::Shuangpin)
    {
        candidates = shuangpin().query(request);
    }
    else if (request.scheme == SchemeType::Quanpin)
    {
        candidates = quanpin_engine_.query(request);
    }
    else
    {
        return {};
    }

    for (WordItem &item : candidates)
    {
        item.scheme = request.scheme;
    }
    return candidates;
}

bool PinyinCandidateProvider::can_expand_initial_candidates(const QueryRequest &request,
                                                            const std::vector<WordItem> &candidates) const
{
    if (request.scheme == SchemeType::Shuangpin)
    {
        return shuangpin().can_expand_initial_candidates(request, candidates);
    }
    if (request.scheme == SchemeType::Quanpin)
    {
        return quanpin_engine_.can_expand_initial_candidates(request, candidates);
    }
    return false;
}

bool PinyinCandidateProvider::expand_initial_candidates(const QueryRequest &request, std::vector<WordItem> &candidates)
{
    bool expanded = false;
    if (request.scheme == SchemeType::Shuangpin)
    {
        expanded = shuangpin().expand_initial_candidates(request, candidates);
    }
    else if (request.scheme == SchemeType::Quanpin)
    {
        expanded = quanpin_engine_.expand_initial_candidates(request, candidates);
    }
    // 展开出来的候选同样要带上方案，否则双拼会话选中/删除它们时会按默认 Quanpin 路由到全拼引擎，
    // 跳过双拼到全拼的键归一化。
    if (expanded)
    {
        for (WordItem &item : candidates)
        {
            item.scheme = request.scheme;
        }
    }
    return expanded;
}

void PinyinCandidateProvider::reset_cache()
{
    quanpin_engine_.reset_cache();
    std::lock_guard lock(shuangpin_mutex_);
    if (shuangpin_engine_)
        shuangpin_engine_->reset_cache();
}

void PinyinCandidateProvider::reset_sentence_cache()
{
    quanpin_engine_.reset_sentence_cache();
    std::lock_guard lock(shuangpin_mutex_);
    if (shuangpin_engine_)
        shuangpin_engine_->reset_sentence_cache();
}

int PinyinCandidateProvider::create_word(SchemeType scheme, std::string pinyin, std::string word)
{
    if (scheme == SchemeType::Shuangpin)
    {
        return shuangpin().create_word(std::move(pinyin), std::move(word));
    }
    return quanpin_engine_.create_word(std::move(pinyin), std::move(word));
}

int PinyinCandidateProvider::update_weight_by_pinyin_and_word(SchemeType scheme, std::string pinyin, std::string word)
{
    if (scheme == SchemeType::Shuangpin)
    {
        return shuangpin().update_weight_by_pinyin_and_word(std::move(pinyin), std::move(word));
    }
    return quanpin_engine_.update_weight_by_pinyin_and_word(std::move(pinyin), std::move(word));
}

int PinyinCandidateProvider::delete_by_pinyin_and_word(SchemeType scheme, std::string pinyin, std::string word)
{
    if (scheme == SchemeType::Shuangpin)
    {
        return shuangpin().delete_by_pinyin_and_word(std::move(pinyin), std::move(word));
    }
    return quanpin_engine_.delete_by_pinyin_and_word(std::move(pinyin), std::move(word));
}

std::optional<WordItem> PinyinCandidateProvider::find_candidate(SchemeType scheme, const std::string &key,
                                                                const std::string &value)
{
    std::optional<WordItem> found = scheme == SchemeType::Shuangpin ? shuangpin().find_candidate(key, value)
                                                                    : quanpin_engine_.find_candidate(key, value);
    // 固定位置补入的候选按查它的方案打标，调频与删除才会回到同一个引擎。
    if (found)
    {
        found->scheme = scheme == SchemeType::Shuangpin ? SchemeType::Shuangpin : SchemeType::Quanpin;
    }
    return found;
}
