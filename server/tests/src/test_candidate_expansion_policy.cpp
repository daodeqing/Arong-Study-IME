#include "ipc/candidate_expansion_policy.h"
#include "tests/includes/test_framework.h"

#include <algorithm>
#include <string>
#include <vector>

namespace
{
std::vector<WordItem> LocalCandidates(int count)
{
    std::vector<WordItem> items;
    for (int index = 0; index < count; ++index)
        items.emplace_back("ni", "local-" + std::to_string(index), count - index);
    return items;
}

std::vector<WordItem> MixedCandidates()
{
    return {WordItem("ni", "Ni", 100, CandidateSource::EnglishDictionary),
            WordItem("ninja", "Ninja", 50, CandidateSource::EnglishDictionary),
            WordItem("ni", "拟议", 10, CandidateSource::Generated)};
}
} // namespace

TEST_CASE(candidate_expansion_preserves_mixed_results_before_entering_a_partial_last_page)
{
    Global::CandidateUiState ui;
    ui.page_size = 8;
    auto initial = LocalCandidates(24);
    const auto mixed = MixedCandidates();
    initial.insert(initial.end(), mixed.begin(), mixed.end());
    FanyImeIpc::NormalizeMixedCandidateOrder(initial);
    ui.set_items(std::move(initial));
    ui.page_index = 2;
    ui.selected_index_in_page = 1;
    REQUIRE(ui.is_next_page_partial_last_page());

    // This is the replacement step used by ExpandCandidatesKeepingPagePosition after the
    // session has loaded its next batch. The old set_items(expanded) loses English candidates.
    FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, LocalCandidates(60));
    REQUIRE_EQ(ui.page_index, 2);
    REQUIRE_EQ(ui.selected_index_in_page, 1);
    REQUIRE_EQ(ui.item_total_count, 62);
    REQUIRE_EQ(ui.items[0].word, std::string("local-0"));
    REQUIRE_EQ(ui.items[1].source, CandidateSource::EnglishDictionary);
    REQUIRE_EQ(ui.items[1].word, std::string("Ni"));
    REQUIRE_EQ(ui.items.back().word, std::string("Ninja"));

    while (ui.has_next_page())
        ++ui.page_index;
    REQUIRE_EQ(ui.page_index, 7);
    REQUIRE_EQ(ui.current_page_count(), 6);
}

TEST_CASE(candidate_expansion_refills_the_current_last_page_and_keeps_learned_english_placement)
{
    Global::CandidateUiState ui;
    ui.page_size = 8;
    auto initial = LocalCandidates(24);
    const auto mixed = MixedCandidates();
    initial.insert(initial.end(), mixed.begin(), mixed.end());
    ui.set_items(std::move(initial));
    ui.page_index = 3;
    ui.selected_index_in_page = 1;
    REQUIRE(!ui.has_next_page());
    REQUIRE(!ui.is_current_page_full());
    FanyImeIpc::EnglishPlacement placement;
    placement.slot = 6;
    placement.input = "ni";
    placement.page_size = 8;

    FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, LocalCandidates(60), placement);
    REQUIRE_EQ(ui.page_index, 3);
    REQUIRE_EQ(ui.selected_index_in_page, 1);
    REQUIRE(ui.is_current_page_full());
    const auto english_index = FanyImeIpc::SlottedEnglishIndex(ui.items);
    REQUIRE(english_index.has_value());
    REQUIRE_EQ(*english_index, size_t{6});
}

TEST_CASE(candidate_expansion_deduplicates_results_and_preserves_fixed_english_metadata)
{
    Global::CandidateUiState ui;
    auto initial = LocalCandidates(24);
    auto mixed = MixedCandidates();
    mixed.front().fixed_position = 1;
    mixed.front().corrected_from = "metadata";
    initial.insert(initial.end(), mixed.begin(), mixed.end());
    ui.set_items(std::move(initial));

    auto expanded = LocalCandidates(60);
    expanded.push_back(mixed[1]);
    expanded.emplace_back("ni", "generated-word", 0, CandidateSource::Generated);
    FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, expanded);
    REQUIRE_EQ(ui.item_total_count, 63);
    REQUIRE_EQ(ui.items[0].word, std::string("Ni"));
    REQUIRE_EQ(ui.items[0].fixed_position, 1);
    REQUIRE_EQ(ui.items[0].corrected_from, std::string("metadata"));
    REQUIRE_EQ(
        std::count_if(ui.items.begin(), ui.items.end(), [](const WordItem &item) { return item.word == "Ninja"; }), 1);

    FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, std::move(expanded));
    REQUIRE_EQ(ui.item_total_count, 63);
}

TEST_CASE(candidate_expansion_rebuilds_local_candidates_without_carrying_stale_generated_entries)
{
    Global::CandidateUiState ui;
    ui.set_items({WordItem("ni", "old-local", 1), WordItem("ni", "old-generated", 0, CandidateSource::Generated)});
    auto expanded = LocalCandidates(60);
    FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, expanded);
    REQUIRE_EQ(ui.item_total_count, 60);
    for (size_t index = 0; index < expanded.size(); ++index)
        REQUIRE_EQ(ui.items[index].word, expanded[index].word);
}

TEST_CASE(candidate_expansion_keeps_every_visible_position_after_selection_started)
{
    Global::CandidateUiState ui;
    ui.page_size = 3;
    auto initial = LocalCandidates(5);
    initial.insert(initial.begin() + 1, WordItem("ni", "english", 0, CandidateSource::EnglishDictionary));
    ui.set_items(initial);
    ui.page_index = 1;
    ui.selected_index_in_page = 1;
    ui.begin_selection();

    // 新的引擎结果顺序已经变化，且带有重复的英文候选；扩展只能在原列表后追加新词。
    auto expanded = LocalCandidates(10);
    std::reverse(expanded.begin(), expanded.end());
    expanded.push_back(initial[1]);
    REQUIRE(FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, std::move(expanded)));
    REQUIRE(ui.selection_started);
    REQUIRE_EQ(ui.page_index, 1);
    REQUIRE_EQ(ui.selected_index_in_page, 1);
    REQUIRE_EQ(ui.item_total_count, 11);
    for (size_t index = 0; index < initial.size(); ++index)
    {
        REQUIRE_EQ(ui.items[index].word, initial[index].word);
        REQUIRE(ui.items[index].source == initial[index].source);
    }
    REQUIRE_EQ(ui.items[6].word, std::string("local-9"));
    REQUIRE_EQ(ui.items.back().word, std::string("local-5"));
    REQUIRE(ui.has_next_page());
}

TEST_CASE(candidate_expansion_after_selection_keeps_same_word_with_other_pinyin_or_source)
{
    Global::CandidateUiState ui;
    ui.page_size = 3;
    ui.set_items({WordItem("hang", "行", 2), WordItem("ni", "english", 0, CandidateSource::EnglishDictionary)});
    ui.begin_selection();

    // 多音字和生成词与已显示的同字，却是另外的候选；与界面独有的英文同字的本地候选仍要挡掉。
    std::vector<WordItem> expanded{WordItem("hang", "行", 2), WordItem("xing", "行", 1),
                                   WordItem("hang", "行", 0, CandidateSource::Generated), WordItem("ni", "english", 0)};
    REQUIRE(FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, std::move(expanded)));
    REQUIRE_EQ(ui.item_total_count, 4);
    REQUIRE_EQ(ui.items[2].pinyin, std::string("xing"));
    REQUIRE(ui.items[3].source == CandidateSource::Generated);
}

TEST_CASE(candidate_expansion_after_selection_reports_no_change_when_nothing_new)
{
    Global::CandidateUiState ui;
    ui.page_size = 3;
    ui.set_items(LocalCandidates(4));
    ui.begin_selection();

    auto expanded = LocalCandidates(4);
    std::reverse(expanded.begin(), expanded.end());
    REQUIRE(!FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, std::move(expanded)));
    REQUIRE_EQ(ui.item_total_count, 4);
    REQUIRE_EQ(ui.items.front().word, std::string("local-0"));
}
