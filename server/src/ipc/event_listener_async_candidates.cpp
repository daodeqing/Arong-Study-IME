// 异步候选结果回到任务线程后的合并：云联想、AI 联想、神经重排、专用英文、译文，以及混输
// （英文、emoji、颜文字、日期时间）。
#include "ipc/event_listener_internal.h"
#include <Windows.h>
#include <string>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <utility>
#include "ipc.h"
#include "ipc/candidate_selection_policy.h"
#include "ipc/candidate_ui_owner.h"
#include "global/globals.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "cloud/cloud_translation.h"
#include "cloud/translation_gloss.h"
#include "english/english_ime.h"
#include "config/ime_config.h"
#include "mixed/mixed_candidates.h"

using namespace event_listener_detail;

namespace FanyNamedPipe
{
// 专用英文状态的整页英文候选。中文里混进来的英文走 ApplyMixedCandidates。
void ApplyEnglishCandidates(std::vector<WordItem> candidates, const std::string &input, uint64_t generation)
{
    const std::string session_input =
        g_inputSession != nullptr ? g_inputSession->get_pinyin_sequence_with_cases() : std::string{};
    const bool dedicated_mode = g_english_input_mode;
    if (!dedicated_mode || !EnglishIme::IsCurrent(input, generation, dedicated_mode) || g_inputSession == nullptr ||
        session_input != input || GlobalIme::composition.creating_word.active || IsCandidateSubPageActive())
    {
        return;
    }
    // 等着这次答复时候选窗还没显示，用户只是在看不见的原文占位上按了方向键，不算开始选词：
    // 照常换上英文候选，答复同时放行被扣下的显示。
    if (Global::candidate_ui.selection_started && !g_dedicated_english_answer_pending)
        return;

    auto &items = Global::candidate_ui.items;
    std::string context_input = input;
    std::transform(context_input.begin(), context_input.end(), context_input.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    user_dictionary::apply_fixed_positions(user_dictionary::default_user_db_path(), "english:" + context_input,
                                           candidates, false, {}, false);
    if (candidates.empty() && !input.empty())
    {
        // A raw fallback is selectable, but it is not an english.db row
        // and therefore must not participate in dictionary mutations.
        candidates.emplace_back("", input, 0, CandidateSource::Generated);
    }
    items = std::move(candidates);
    Global::candidate_ui.item_total_count = static_cast<int>(items.size());
    Global::candidate_ui.page_index = 0;
    Global::candidate_ui.select_first_on_page();
    Global::candidate_ui.selection_started = false;
    Global::candidate_ui.clear_page();
    g_dedicated_english_answer_pending = false;
    RefreshCandidatePageUi(true);
    PushUiLessCandidatesToOwner();
}

void ApplyCandidateTranslations(std::vector<EnglishIme::TranslationResult> results, uint64_t generation, bool merge)
{
    const bool englishInputChineseOutput = g_english_input_mode && !IsEnglishOutputEnabled();
    if (!EnglishIme::IsTranslationCurrent(generation) ||
        (!GetConfiguredCandidateTranslationsEnabled() && !englishInputChineseOutput) || IsUiLessMode() ||
        g_candidate_translation_signature.empty() || IsCandidateSubPageActive())
        return;

    std::vector<EnglishIme::TranslationQuery> misses;
    // The page reads its glosses from g_candidate_translation_glosses when it is
    // built, so an unchanged map means the page on screen is already current.
    // Most lookups on a new keystroke hit words the previous page already
    // glossed; repainting for them cost a full candidate frame per keystroke.
    bool glosses_changed = false;
    for (auto &result : results)
    {
        std::string gloss = std::move(result.gloss);
        // Merged results come from the cloud; an unmerged result carries the english.db
        // gloss unless it was empty and the cloud cache had to fill in.
        const bool from_dictionary = !merge && !gloss.empty();
        if (gloss.empty() && !merge)
            gloss = CloudTranslation::LookupCache(result.key, result.direction);
        const std::string identity = TranslationIdentity({result.key, result.direction});
        if (!gloss.empty())
        {
            auto existing = g_candidate_translation_glosses.find(identity);
            if (existing != g_candidate_translation_glosses.end() && existing->second.text == gloss &&
                existing->second.from_dictionary == from_dictionary)
                continue;
            if (g_candidate_translation_glosses.size() >= kMaxCandidateTranslationGlosses &&
                existing == g_candidate_translation_glosses.end())
                g_candidate_translation_glosses.clear();
            g_candidate_translation_glosses[identity] = {std::move(gloss), from_dictionary};
            glosses_changed = true;
        }
        else if (!merge)
        {
            // The authoritative lookup found nothing: drop what an earlier
            // configuration may have cached for this word.
            if (g_candidate_translation_glosses.erase(identity) > 0)
                glosses_changed = true;
            const bool cloud_translatable = result.direction == EnglishIme::TranslationDirection::EnglishToChinese
                                                ? CloudTranslation::IsCloudTranslatableEnglish(result.key)
                                                : CloudTranslation::IsCloudTranslatableChinese(result.key);
            if (cloud_translatable)
                misses.push_back({result.key, result.direction});
        }
    }
    const FanyImeIpc::CandidateUiOwner owner = SnapshotCandidateUiOwner();
    if (glosses_changed && owner && IsPipeActivationCurrent(owner.client_id, owner.activation_epoch))
        RefreshCandidatePageUi(true);
    if (!merge)
        CloudTranslation::RequestMisses(std::move(misses), generation);
}

namespace
{
// 去掉列表里同来源的旧候选和与已有候选同文本的新候选，返回剩下的新候选。
std::vector<WordItem> ReplaceSourceAndDeduplicate(std::vector<WordItem> &items, CandidateSource source,
                                                  std::vector<WordItem> candidates)
{
    items.erase(
        std::remove_if(items.begin(), items.end(), [source](const WordItem &item) { return item.source == source; }),
        items.end());
    std::vector<WordItem> unique_candidates;
    for (auto &candidate : candidates)
    {
        const bool duplicate = std::any_of(items.begin(), items.end(),
                                           [&](const WordItem &item) { return item.word == candidate.word; }) ||
                               std::any_of(unique_candidates.begin(), unique_candidates.end(),
                                           [&](const WordItem &item) { return item.word == candidate.word; });
        if (!duplicate)
            unique_candidates.push_back(std::move(candidate));
    }
    return unique_candidates;
}
} // namespace

// 混输线程（MixedCandidates）查完一次输入后，把英文合进当前候选，只刷新一次候选窗。
// 开关在这里再核一遍：请求发出后用户可能刚在设置页关掉了它。
void ApplyMixedCandidates(MixedCandidates::Result result, const std::string &input, uint64_t generation)
{
    if (!GetConfiguredEnglishCandidatesEnabled() || !MixedCandidates::IsCurrent(input, generation) ||
        g_inputSession == nullptr || g_english_input_mode || !CanMergeAsyncCandidates() ||
        (g_inputSession->current_scheme_type() != SchemeType::Quanpin &&
         g_inputSession->current_scheme_type() != SchemeType::Shuangpin) ||
        g_inputSession->get_pinyin_sequence_with_cases() != input ||
        (GlobalIme::composition.creating_word.active && !GetConfiguredSentenceTranslationEnabled()))
    {
        return;
    }

    auto &items = Global::candidate_ui.items;
    const size_t size_before = items.size();
    bool changed = false;

    auto english = ReplaceSourceAndDeduplicate(items, CandidateSource::EnglishDictionary, std::move(result.english));
    if (!english.empty())
    {
        changed = true;
        user_dictionary::apply_fixed_positions(user_dictionary::default_user_db_path(), EnglishRankingContextKey(),
                                               english, false);
        const size_t insert_index = std::min<size_t>(1, items.size());
        items.insert(items.begin() + static_cast<std::ptrdiff_t>(insert_index), std::move(english.front()));
        user_dictionary::apply_fixed_positions(user_dictionary::default_user_db_path(), CurrentRankingContextKey(),
                                               items, false, {}, false);
        for (size_t index = 1; index < english.size(); ++index)
            items.push_back(std::move(english[index]));
    }

    // 全被去重掉、列表也没少东西时，屏幕上的那页就是对的，不必重画。
    if (!changed && items.size() == size_before)
        return;
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, CurrentEnglishPlacement(items));

    Global::candidate_ui.item_total_count = static_cast<int>(items.size());
    Global::candidate_ui.page_index = 0;
    Global::candidate_ui.select_first_on_page();
    Global::candidate_ui.clear_page();
    RefreshCandidatePageUi(true);
    PushUiLessCandidatesToOwner();
}
} // namespace FanyNamedPipe
