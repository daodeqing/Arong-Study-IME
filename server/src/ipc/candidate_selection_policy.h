#pragma once

#include "engine/core/word_item.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace FanyImeIpc
{
constexpr bool ShouldEnterCreatingWord(CandidateSource /*source*/, bool continues_composition) noexcept
{
    return continues_composition;
}

// 整句落库的长度上限，对标词库里短语自身的上限
// （quanpin::WordLatticeOptions::max_phrase_syllables）。再长的整句只是这一次输入
// 的产物，落库除了撑大用户词库没有别的作用。
constexpr size_t kMaxLearnedSentenceSyllables = 7;

inline size_t CountCanonicalSyllables(const std::string &canonical_pinyin) noexcept
{
    if (canonical_pinyin.empty())
    {
        return 0;
    }
    return 1 + static_cast<size_t>(std::count(canonical_pinyin.begin(), canonical_pinyin.end(), '\''));
}

// 猜出来的整句来源：词格 Generated。
// 它不是词库里已有的行，落库/学习判定同类处理。
constexpr bool IsGuessedSentenceSource(CandidateSource source) noexcept
{
    return source == CandidateSource::Generated;
}

// 整句候选独立上屏——不接在造词前缀后面、自己就是整条输入——时是否该落库。该落：整句是
// 猜出来的，词库里没有它那一行，调频改的是已有的行，改不到它。不落库的话用户选多少次，
// 下次它仍然要靠猜，也仍然排在词库里那条同音短语后面。
inline bool ShouldStoreStandaloneSentence(CandidateSource source,
                                          const std::string &candidate_canonical_pinyin) noexcept
{
    if (!IsGuessedSentenceSource(source))
    {
        return false;
    }
    const size_t syllables = CountCanonicalSyllables(candidate_canonical_pinyin);
    return syllables > 0 && syllables <= kMaxLearnedSentenceSyllables;
}

// Special candidates commit through an early return in ProcessSelectionKey,
// before the creating-word completion block that normally persists a composed
// phrase.  A lattice whole-sentence candidate therefore has to be stored at
// that early return instead, in both shapes it can take:
//   - 它接在造词前缀后面、结束一段造词时，前后两段都要有 canonical quanpin，否则
//     拼不出完整读音。这一支的长度由用户一段段选出来，维持原样不设上限；
//   - 它自己就是整条输入时，按 ShouldStoreStandaloneSentence 判定。
inline bool ShouldStoreEarlyReturnPhrase(CandidateSource source, bool creating_word_active,
                                         const std::string &prefix_canonical_pinyin,
                                         const std::string &candidate_canonical_pinyin) noexcept
{
    const bool early_return_source = source == CandidateSource::Generated;
    if (!early_return_source || candidate_canonical_pinyin.empty())
    {
        return false;
    }
    if (!creating_word_active)
    {
        return ShouldStoreStandaloneSentence(source, candidate_canonical_pinyin);
    }
    return !prefix_canonical_pinyin.empty();
}

// 异步候选插入到前 count 个本地候选之后。
inline size_t IndexAfterLocalCandidates(const std::vector<WordItem> &items, size_t count)
{
    return (std::min)(count, items.size());
}

// 中英混输里首个英文候选该排在哪。英文词库和中文词库的权重不在一个量纲上，不能拿来比大小
// （曾经英文调频写成「全表最高 + 1000」，选一次 zaire 就永久压过「在」），位置只由这里决定：
//   slot           按输入学到的槽位（user_dictionary::english_slot）：它在列表里的下标，0 是首位。
//                  没学过时用默认位置。
//   require_exact  输入能读成拼音时置位：和输入完全相同的英文词优先占槽位，默认紧跟第一个中文
//                  候选；没有精确匹配时由最前的补全词（zai → zaire）占槽位，默认退到首页末位。
//   input          小写的当前输入，用来认精确匹配。
//   page_size      每页候选数，给补全词的默认位置和槽位上限用；0 表示不限。
//   first_page_count 首页最多显示几个英文词，落在首页的固定英文也算在内，但占槽位的英文总留一个；
//                  默认仍为一个，不挤掉英文前面的中文首选。
struct EnglishPlacement
{
    std::optional<size_t> slot;
    bool require_exact = false;
    std::string input;
    size_t page_size = 0;
    size_t first_page_count = 1;
};

inline bool IsExactEnglishMatch(const WordItem &item, const EnglishPlacement &placement)
{
    return item.source == CandidateSource::EnglishDictionary && item.pinyin == placement.input;
}

// 占着英文槽位的那个候选在列表里的下标；没有未固定位置的英文时为空。
// NormalizeMixedCandidateOrder 不让固定了位置的英文占槽位，并把占槽位的英文放在其余未固定的英文前面，
// 所以列表里第一个未固定的英文就是它。
inline std::optional<size_t> SlottedEnglishIndex(const std::vector<WordItem> &items)
{
    const auto english = std::find_if(items.begin(), items.end(), [](const WordItem &item) {
        return item.source == CandidateSource::EnglishDictionary && item.fixed_position == 0;
    });
    if (english == items.end())
        return std::nullopt;
    return static_cast<size_t>(english - items.begin());
}

// Keep asynchronous mixed-input English candidates in stable priority slots
// regardless of worker completion timing. The learned English slot
// (EnglishPlacement) moves the English candidate away from that default
// afterwards, and explicit fixed positions are reapplied last.
inline void NormalizeMixedCandidateOrder(std::vector<WordItem> &items, size_t local_prefix_slots = 1,
                                         const EnglishPlacement &english_placement = {})
{
    std::vector<WordItem> local_candidates;
    std::vector<WordItem> english_candidates;
    std::vector<WordItem> fixed_english_candidates;
    local_candidates.reserve(items.size());

    for (auto &item : items)
    {
        switch (item.source)
        {
        case CandidateSource::EnglishDictionary:
            // 固定了位置的英文不进可移动英文组，不占槽位，最后按固定位置插回；落在首页的固定词
            // 另外计入首页英文数。它若留在组里，第二次归一化时会挤掉上次显示的另一条补全词，
            // 异步结果回来时首页就会反复跳动。
            if (item.fixed_position > 0)
                fixed_english_candidates.push_back(std::move(item));
            else
                english_candidates.push_back(std::move(item));
            break;
        default:
            local_candidates.push_back(std::move(item));
            break;
        }
    }

    items = std::move(local_candidates);
    auto insert_at = [&](size_t index, WordItem candidate) {
        const auto offset = static_cast<std::ptrdiff_t>((std::min)(index, items.size()));
        items.insert(items.begin() + offset, std::move(candidate));
    };

    // 能读成拼音的输入优先让精确匹配占槽位：把它挪到英文组最前；没有精确匹配时占槽位的是补全词。
    const bool english_takes_slot = !english_candidates.empty();
    bool completion_takes_slot = false;
    if (english_takes_slot && english_placement.require_exact)
    {
        const auto exact =
            std::find_if(english_candidates.begin(), english_candidates.end(),
                         [&](const WordItem &item) { return IsExactEnglishMatch(item, english_placement); });
        completion_takes_slot = exact == english_candidates.end();
        if (!completion_takes_slot)
            std::rotate(english_candidates.begin(), exact, exact + 1);
    }

    size_t slot = IndexAfterLocalCandidates(items, local_prefix_slots);
    std::optional<size_t> english_index;
    if (english_takes_slot)
    {
        english_index = (std::min)(slot, items.size());
        insert_at(slot++, std::move(english_candidates.front()));
        english_candidates.erase(english_candidates.begin());
    }

    // 落在首页的固定英文占首页英文数，也占首页的位置。
    const size_t page_size = english_placement.page_size;
    const auto fixed_within = [&](size_t positions) {
        return static_cast<size_t>(
            std::count_if(fixed_english_candidates.begin(), fixed_english_candidates.end(),
                          [&](const WordItem &item) { return static_cast<size_t>(item.fixed_position) <= positions; }));
    };
    const size_t fixed_on_first_page = fixed_within(page_size);

    // 额外英文也从已经排好序的真实词库结果取，不生成词形。默认位置在英文前面的候选（中文首选）
    // 和首页上的固定英文都留在首页；每页太小时回到单个英文的原有行为。
    // 占槽位的英文总保留一个，与固定英文无关，未知页大小也沿用原行为。
    const size_t page_end = page_size > fixed_on_first_page ? page_size - fixed_on_first_page : 0;
    const size_t protected_prefix = english_index ? *english_index : 1;
    const size_t english_capacity = page_end > protected_prefix ? page_end - protected_prefix : 1;
    const size_t english_budget = (std::max)(english_placement.first_page_count, size_t{1});
    const size_t movable_budget = english_budget > fixed_on_first_page ? english_budget - fixed_on_first_page : 1;
    const size_t requested_count = page_size > 0 ? (std::min)(movable_budget, english_capacity) : 1;
    std::vector<WordItem> first_page_english;
    if (english_index && requested_count > 1)
    {
        std::vector<std::string> selected_keys{items[*english_index].pinyin};
        for (auto candidate = english_candidates.begin();
             candidate != english_candidates.end() && selected_keys.size() < requested_count;)
        {
            if (std::find(selected_keys.begin(), selected_keys.end(), candidate->pinyin) != selected_keys.end())
            {
                ++candidate;
                continue;
            }
            selected_keys.push_back(candidate->pinyin);
            first_page_english.push_back(std::move(*candidate));
            candidate = english_candidates.erase(candidate);
        }
    }
    const size_t english_group_size = first_page_english.size() + 1;
    const size_t english_slot_maximum = page_size > 0
                                            ? (page_end > english_group_size ? page_end - english_group_size : 0)
                                            : (std::numeric_limits<size_t>::max)();

    for (auto &candidate : english_candidates)
        items.push_back(std::move(candidate));

    // 把英文从默认位置挪到学到的槽位；没学过的补全词挪到首页末位。
    std::optional<size_t> target = english_placement.slot;
    if (!target && completion_takes_slot)
        target = english_placement.page_size > 0 ? english_slot_maximum : items.size();
    if (english_index && target)
    {
        target = (std::min)(*target, english_slot_maximum);
        WordItem candidate = std::move(items[*english_index]);
        items.erase(items.begin() + static_cast<std::ptrdiff_t>(*english_index));
        english_index = (std::min)(*target == 0 ? IndexAfterLocalCandidates(items, 0) : *target, items.size());
        insert_at(*english_index, std::move(candidate));
    }

    // 首个英文仍服从原有精确匹配/按输入调频，选中的其余英文紧随其后；所有手工固定位置
    // 在最后重新应用，仍有最高优先级。重复归一化和候选扩展不会改变英文组内部的顺序。
    if (english_index)
    {
        size_t next = *english_index + 1;
        for (auto &candidate : first_page_english)
            insert_at(next++, std::move(candidate));
    }

    std::stable_sort(
        fixed_english_candidates.begin(), fixed_english_candidates.end(),
        [](const WordItem &left, const WordItem &right) { return left.fixed_position < right.fixed_position; });
    for (auto &candidate : fixed_english_candidates)
        insert_at(static_cast<size_t>(candidate.fixed_position - 1), std::move(candidate));
}
} // namespace FanyImeIpc
