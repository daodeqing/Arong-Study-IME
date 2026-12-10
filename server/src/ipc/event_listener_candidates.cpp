// 候选页的构建与发布：按输入模式查候选（PrepareCandidateList）、组页并发布给候选窗，
// 以及调频用的排序键和翻页时的候选扩展。
#include "ipc/event_listener_internal.h"
#include <Windows.h>
#include <string>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <utility>
#include "ipc.h"
#include "ipc/candidate_expansion_policy.h"
#include "ipc/candidate_ui_owner.h"
#include "ipc/input_key_policy.h"
#include "utils/common_utils.h"
#include <utf8.h>
#include "global/globals.h"
#include "engine/common/string_utils.h"
#include "engine/quanpin/quanpin_query.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "cloud/cloud_translation.h"
#include "cloud/output_translation.h"
#include "cloud/sentence_translation.h"
#include "ipc/output_language_policy.h"
#include "english/english_ime.h"
#include "config/ime_config.h"
#include "log/candidate_diag_log.h"

using namespace event_listener_detail;

namespace
{
std::string BuildCurrentCandidatePage();
void PrepareCandidateTranslationRequest();

std::string g_candidate_translation_scope;

std::mutex g_vocab_warmup_mutex;
std::thread g_vocab_warmup_thread;
bool g_vocab_warmup_started = false;

std::filesystem::path SentenceVocabularyPath()
{
    return SentenceVocabulary::ResolveDictionaryPath(std::filesystem::path(CommonUtils::get_ime_data_path_w()) /
                                                     L"assets" / L"vocabulary");
}

std::shared_ptr<const SentenceVocabulary::Dictionary> CandidateVocabulary()
{
    if (auto dict = SentenceVocabulary::TrySharedDictionary())
    {
        return dict;
    }
    FanyNamedPipe::WarmupSentenceVocabularyAsync();
    return nullptr;
}

bool BuildTranslationQuery(const WordItem &item, EnglishIme::TranslationQuery &query)
{
    const std::string &visible = item.word;
    if (visible.empty())
        return false;
    if (item.source == CandidateSource::EnglishDictionary && !item.pinyin.empty())
    {
        query = {item.pinyin, EnglishIme::TranslationDirection::EnglishToChinese};
        return true;
    }

    bool has_ascii_letter = false;
    bool english = true;
    std::string normalized;
    normalized.reserve(visible.size());
    for (const unsigned char ch : visible)
    {
        if (ch >= 'A' && ch <= 'Z')
        {
            normalized.push_back(static_cast<char>(ch + ('a' - 'A')));
            has_ascii_letter = true;
        }
        else if (ch >= 'a' && ch <= 'z')
        {
            normalized.push_back(static_cast<char>(ch));
            has_ascii_letter = true;
        }
        else if (ch == ' ' || ch == '-' || ch == '\'')
        {
            normalized.push_back(static_cast<char>(ch));
        }
        else
        {
            english = false;
            break;
        }
    }
    if (english && has_ascii_letter)
    {
        query = {std::move(normalized), EnglishIme::TranslationDirection::EnglishToChinese};
        return true;
    }
    if (CommonUtils::count_han_chars(visible) > 0)
    {
        query = {visible, EnglishIme::TranslationDirection::ChineseToEnglish};
        return true;
    }
    return false;
}
} // namespace

namespace event_listener_detail
{
void EnsureCandidatePageReady()
{
    if (!Global::candidate_ui.page_words.empty())
    {
        return;
    }
    if (Global::candidate_ui.items.empty())
    {
        return;
    }
    BuildCurrentCandidatePage();
}

std::wstring BuildUiLessCandidatePageW()
{
    EnsureCandidatePageReady();
    auto &ui = Global::candidate_ui;
    if (ui.page_words.empty() && !ui.items.empty())
    {
        BuildCurrentCandidatePage();
    }
    std::wstring page;
    for (size_t i = 0; i < ui.page_words.size(); ++i)
    {
        if (i != 0)
        {
            page += L',';
        }
        page += ui.page_words[i];
    }
    return page;
}
} // namespace event_listener_detail

namespace
{
// 卷轴展开面板一次最多带出的后续候选数。滚到底部时界面会请求再展开一批，
// 已加载的候选超过这个数时只显示前面这些。
constexpr size_t kExpandedCandidateLimit = 300;

std::string BuildCurrentCandidatePage()
{
    auto &ui = Global::candidate_ui;
    ui.clear_page();
    // 副候选框里装的是译文，不是这次输入的候选：右侧译文和来源角标都不适用，
    // 而且 g_candidate_translation_glosses 还留着原候选的译文，照常查会把译文再标注一遍。
    const bool translation_page = g_translation_candidates_active;

    // 组页时读一次徽标配置，循环内不再逐条查
    const bool show_fixed_badge = GetConfiguredCandidateFixedBadge();
    const std::string fixed_badge_style = GetConfiguredCandidateFixedBadgeStyle();
    const bool show_sentence_source_badge = GetConfiguredAssocSentenceSourceBadge();
    const bool show_autocorrect_marker = GetConfiguredQuanpinAutocorrectMarker();
    const bool show_translation_pos = GetConfiguredCandidateTranslationShowPos();
    const bool single_translation_sense = GetConfiguredCandidateTranslationSingleSense();

    const int start = ui.current_page_start();
    const int loop = ui.current_page_count();

    int maxCount = 0;
    std::string candidate_string;
    const bool sentence_vocab_enabled = GetConfiguredSentenceVocabularyEnabled();
    const auto candidate_vocab = sentence_vocab_enabled ? CandidateVocabulary() : nullptr;
    std::vector<SentenceVocabulary::Entry> page_english_vocab;
    std::unordered_set<std::string> seen_english_vocab;
    int first_english_vocab_view = -1;
    bool has_sentence_fallback_notes = false;
    for (int i = 0; i < loop; i++)
    {
        const auto &item = ui.items[start + i];
        const std::string word = CandidateTextForOutput(item.word);

        CandidateViewItem view;
        view.text = word;
        if (GetConfiguredSentenceTranslationEnabled() && sentence_vocab_enabled &&
            item.source == CandidateSource::Generated)
        {
            const auto sentence = SentenceTranslation::Current();
            if (sentence.status == SentenceTranslation::Status::Ready && sentence.translation == word &&
                sentence.source == CandidateTextForOutput(GlobalIme::composition.creating_word.word) &&
                IsEnglishOutputEnabled() && !IsSensitiveInputField())
            {
                view.learning_notes = SentenceVocabulary::Format(sentence.vocabulary);
                has_sentence_fallback_notes = !view.learning_notes.empty();
            }
        }
        if (candidate_vocab && item.source == CandidateSource::EnglishDictionary && page_english_vocab.size() < 5)
        {
            const std::string &lookup_word = item.pinyin.empty() ? item.word : item.pinyin;
            if (const auto entry = candidate_vocab->Lookup(lookup_word))
            {
                if (seen_english_vocab.insert(entry->word).second)
                {
                    if (first_english_vocab_view < 0)
                        first_english_vocab_view = i;
                    page_english_vocab.push_back(*entry);
                }
            }
        }
        if (show_autocorrect_marker && !item.corrected_from.empty())
        {
            // Correction-sourced candidates carry a light visible marker (PRD R5/AC7),
            // unless the user turned it off via quanpin.autocorrect_marker.
            // Only the display text is touched: commits, word frequency updates and
            // pinned-position lookups read item.word / page_words and must never see
            // the marker suffix.
            view.text += "*";
        }
        if (show_sentence_source_badge && item.source == CandidateSource::Generated && item.sentence_association)
        {
            view.badge = " 〔Trigram〕";
        }
        view.fixed_position = item.fixed_position > 0;
        ApplyFixedPositionBadge(view, show_fixed_badge, fixed_badge_style);
        std::string raw_translation;
        bool dictionary_translation = false;
        EnglishIme::TranslationQuery translation_query;
        if (!translation_page && BuildTranslationQuery(item, translation_query))
        {
            const auto gloss = g_candidate_translation_glosses.find(TranslationIdentity(translation_query));
            if (gloss != g_candidate_translation_glosses.end())
            {
                raw_translation = gloss->second.text;
                dictionary_translation = gloss->second.from_dictionary;
            }
        }
        view.translation = FanyImeIpc::FormatTranslationGlossForDisplay(
            raw_translation, show_translation_pos, single_translation_sense,
            single_translation_sense && dictionary_translation);
        const std::string visible = view.text + view.annotation + view.badge;
        const int display_length = static_cast<int>(utf8::distance(visible.begin(), visible.end()));
        candidate_string += CandidateViewHtml(view);
        // Ctrl+Enter consumes the original senses, independently of display preferences.
        ui.page_glosses.push_back(string_to_wstring(raw_translation));
        ui.page_views.push_back(std::move(view));
        maxCount = (std::max)(maxCount, display_length);
        ui.page_words.push_back(string_to_wstring(word));
        if (i < loop - 1)
        {
            candidate_string += ",";
        }
    }

    if (!page_english_vocab.empty() && first_english_vocab_view >= 0 &&
        static_cast<size_t>(first_english_vocab_view) < ui.page_views.size())
    {
        std::string formatted = SentenceVocabulary::Format(page_english_vocab);
        if (!formatted.empty())
        {
            if (has_sentence_fallback_notes)
            {
                const size_t newline = formatted.find('\n');
                if (newline != std::string::npos)
                    formatted = "\n" + formatted.substr(newline + 1);
            }
            auto &target = ui.page_views[static_cast<size_t>(first_english_vocab_view)].learning_notes;
            if (!target.empty() && formatted.front() != '\n')
                target += "\n";
            target += formatted;
        }
    }

    if (maxCount > 2)
    {
        ui.cur_page_max_word_len = maxCount;
    }
    ui.cur_page_item_cnt = loop;
    if (!ui.page_words.empty())
    {
        ui.selected_index_in_page = std::clamp(ui.selected_index_in_page, 0, loop - 1);
        ui.selected_text = ui.page_words[ui.selected_index_in_page];
    }
    return candidate_string;
}

void PrepareCandidateTranslationRequest()
{
    const auto owner = event_listener_detail::SnapshotCandidateUiOwner();
    const bool sentence_mode = owner && FanyNamedPipe::SentenceModeForClient(owner.client_id);
    // Whole-sentence learning must not launch separate word-gloss requests.
    const bool englishInputChineseOutput = g_english_input_mode && !IsEnglishOutputEnabled();
    const bool enabled =
        !IsUiLessMode() && !sentence_mode && (GetConfiguredCandidateTranslationsEnabled() || englishInputChineseOutput);
    auto &ui = Global::candidate_ui;
    if (IsCandidateSubPageActive())
    {
        // 译文页不再查译文。已经取出的 glosses 也不能清，退出子模式后原候选还要用。
        return;
    }
    if (!enabled)
    {
        g_candidate_translation_glosses.clear();
    }
    if (!enabled || ui.items.empty())
    {
        // An empty page (English mode between keystrokes, or the end of a
        // composition) only cancels the pending lookups; the cache stays for
        // the next page.
        if (!g_candidate_translation_signature.empty())
        {
            g_candidate_translation_signature.clear();
            EnglishIme::ClearTranslations();
            CloudTranslation::Clear();
        }
        return;
    }
    const std::string scope = CloudTranslation::ActiveProviderScope();
    if (scope != g_candidate_translation_scope)
    {
        g_candidate_translation_scope = scope;
        g_candidate_translation_glosses.clear();
    }

    std::vector<EnglishIme::TranslationQuery> queries;
    std::string signature;
    const int start = ui.current_page_start();
    const int count = ui.current_page_count();
    for (int i = 0; i < count; ++i)
    {
        EnglishIme::TranslationQuery query;
        if (!BuildTranslationQuery(ui.items[start + i], query))
            continue;
        const std::string identity = TranslationIdentity(query);
        signature += std::to_string(identity.size()) + ":" + identity;
        if (std::none_of(queries.begin(), queries.end(), [&](const auto &existing) {
                return existing.key == query.key && existing.direction == query.direction;
            }))
            queries.push_back(std::move(query));
    }

    if (signature == g_candidate_translation_signature)
        return;
    g_candidate_translation_signature = std::move(signature);
    CloudTranslation::Clear();
    EnglishIme::RequestTranslations(std::move(queries), GetConfiguredTranslation()->target_language == "en");
}

// Copy the page the worker just finished into an immutable snapshot for the UI thread. This is the single publish
// point: set_items() and clear_page() are only intermediate steps of a rebuild, so publishing there would hand the UI a
// half-built page.
void PublishBuiltCandidatePage(const std::wstring &candidate_string)
{
    const auto &ui = Global::candidate_ui;
    auto snapshot = std::make_shared<Global::CandidatePageSnapshot>();
    FanyNamedPipe::PopulateSentencePreview(*snapshot);
    snapshot->page_views = ui.page_views;
    snapshot->page_words = ui.page_words;
    snapshot->candidate_string = candidate_string;
    snapshot->page_index = ui.page_index;
    snapshot->selected_index_in_page = ui.selected_index_in_page;
    snapshot->page_count = ui.current_page_count();
    snapshot->page_item_count = ui.cur_page_item_cnt;
    snapshot->has_previous_page = ui.has_prev_page();
    snapshot->has_next_page =
        ui.has_next_page() || (ui.is_current_page_full() && FanyNamedPipe::CanExpandCandidatesKeepingPagePosition());
    if (Global::candidate_expand_panel_open.load(std::memory_order_acquire) && !IsUiLessMode())
    {
        // 展开面板只显示文字，徽标与译文仍只在首行（当前页）上。
        const size_t start = static_cast<size_t>(ui.current_page_start() + ui.current_page_count());
        const size_t end = (std::min)(ui.items.size(), start + kExpandedCandidateLimit);
        snapshot->expanded_start = static_cast<int>(start);
        for (size_t i = start; i < end; ++i)
            snapshot->expanded_words.push_back(string_to_wstring(CandidateTextForOutput(ui.items[i].word)));
    }
    // Stamp before publishing so the UI thread can echo back exactly which page it painted.
    snapshot->generation = ++Global::candidate_page_generation;
    Global::PublishCandidatePageSnapshot(std::move(snapshot));
}
} // namespace

namespace event_listener_detail
{
void RefreshCandidatePageUi(bool show_window)
{
    PrepareCandidateTranslationRequest();
    const std::string candidate_string = BuildCurrentCandidatePage();
    FanyNamedPipe::RequestCurrentOutputTranslations();
    const std::wstring published = IsUiLessMode() ? BuildUiLessCandidatePageW() : string_to_wstring(candidate_string);
    ::WriteDataToSharedMemory(published, true);
    PublishBuiltCandidatePage(published);
    CAND_DIAG_LOGF(L"candidate UI refreshed show={} uiless={} items={} page_words={} selected={} page={} "
                   L"serialized_units={}",
                   show_window, IsUiLessMode(), Global::candidate_ui.items.size(),
                   Global::candidate_ui.page_words.size(), Global::candidate_ui.selected_index_in_page,
                   Global::candidate_ui.page_index, candidate_string.size());
    if (show_window)
    {
        RequestShowCandidateWindow();
    }
}
} // namespace event_listener_detail

namespace FanyNamedPipe
{
void WarmupSentenceVocabularyAsync()
{
    if (SentenceVocabulary::TrySharedDictionary() != nullptr)
    {
        return;
    }
    std::lock_guard lock(g_vocab_warmup_mutex);
    if (g_vocab_warmup_started)
    {
        return;
    }
    g_vocab_warmup_started = true;
    const auto path = SentenceVocabularyPath();
    g_vocab_warmup_thread = std::thread([path] {
        (void)SentenceVocabulary::LoadSharedDictionary(path);
        FanyNamedPipe::EnqueueSentenceVocabReadyTask();
    });
}

void JoinSentenceVocabularyWarmup()
{
    std::thread to_join;
    {
        std::lock_guard lock(g_vocab_warmup_mutex);
        to_join = std::move(g_vocab_warmup_thread);
    }
    if (to_join.joinable())
    {
        to_join.join();
    }
}

void RequestCurrentOutputTranslations()
{
    // 整页逐词批译会挤占模型请求；整句模式只预取已经确认的最新中文。
    const auto owner = SnapshotCandidateUiOwner();
    if (owner && SentenceModeForClient(owner.client_id))
        UpdateSentenceTranslationPreview();
}

std::string CurrentRankingContextKey()
{
    std::string converted = g_inputSession->get_quanpin();
    if (converted.empty())
        converted = g_inputSession->get_pinyin_segmentation();
    if (g_inputSession->get_pinyin_sequence().size() == 1)
        return converted;
    std::string plain = converted;
    plain.erase(std::remove(plain.begin(), plain.end(), '\''), plain.end());
    // 与引擎侧 InputSession::position_context 同一规则（quanpin::correction_aliases_enabled 只看
    // 换位、邻键两个开关）：全拼跟纠错开关走，双拼保持原样。
    const bool correction_aliases = g_inputSession->current_scheme_type() == SchemeType::Shuangpin ||
                                    GetConfiguredQuanpinAutocorrectTransposition() ||
                                    GetConfiguredQuanpinAutocorrectNeighbor();
    const auto cuts = quanpin::cut_pinyin_by_mode(plain, "correction", correction_aliases);
    return cuts.empty() ? converted : quanpin::join_segments(cuts.front());
}

std::string EnglishInputKey()
{
    std::string key = g_inputSession->get_pinyin_sequence_with_cases();
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return key;
}

std::string EnglishRankingContextKey()
{
    return "english:" + EnglishInputKey();
}

int EnglishSlotMaximum()
{
    return (std::max)(GetConfiguredCandidatePageSize() - 1, 1);
}

FanyImeIpc::EnglishPlacement CurrentEnglishPlacement(const std::vector<WordItem> &items)
{
    FanyImeIpc::EnglishPlacement placement;
    placement.page_size = static_cast<size_t>(EnglishSlotMaximum()) + 1;
    placement.first_page_count = static_cast<size_t>(GetConfiguredEnglishMixedInputFirstPageCount());
    // 没有英文候选就用不上，省掉一次用户库查询。
    if (!g_inputSession || std::none_of(items.begin(), items.end(), [](const WordItem &item) {
            return item.source == CandidateSource::EnglishDictionary;
        }))
        return placement;
    placement.input = EnglishInputKey();
    placement.require_exact = g_inputSession->reads_as_pinyin();
    // 调频关闭时不用学到的槽位，英文回到默认位置。
    if (GetConfiguredFrequencyAdjustment().mode != "disabled")
    {
        if (const auto slot = user_dictionary::english_slot(user_dictionary::default_user_db_path(), placement.input))
            placement.slot = static_cast<size_t>(std::clamp(*slot, 0, EnglishSlotMaximum()));
    }
    return placement;
}

namespace
{
bool CandidateListAcceptsExpansion()
{
    // 译文页是一份固定的列表，session 里再多的候选也不属于它。
    return !IsCandidateSubPageActive() && g_inputSession;
}
} // namespace

bool CanExpandCandidatesKeepingPagePosition()
{
    return CandidateListAcceptsExpansion() && g_inputSession->can_expand_initial_candidates();
}

// Pulls the next batch of candidates out of the session without disturbing
// where the user currently is: set_items resets the page and the selection, so
// both are restored afterwards. Returns false when nothing more was loaded, or
// when everything loaded was already on the list.
bool ExpandCandidatesKeepingPagePosition()
{
    auto &ui = Global::candidate_ui;
    if (!CandidateListAcceptsExpansion() || !g_inputSession->expand_initial_candidates())
    {
        return false;
    }
    auto expanded = g_inputSession->get_candidates();
    user_dictionary::apply_fixed_positions(
        user_dictionary::default_user_db_path(), CurrentRankingContextKey(), expanded, true,
        [](const std::string &key, const std::string &value) { return g_inputSession->find_candidate(key, value); },
        false);
    return FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, std::move(expanded),
                                                                CurrentEnglishPlacement(ui.items));
}

// Moves one page in `offset`'s direction, expanding the candidate list first
// when the move would run off the end. Anything other than Unchanged needs a
// UI refresh.
PageMoveResult MoveCandidatePage(int offset)
{
    auto &ui = Global::candidate_ui;
    ui.begin_selection();
    if (offset > 0 && ui.is_next_page_partial_last_page())
    {
        // Populate the last partial page before entering it, so the first
        // display of that page is already full.
        ExpandCandidatesKeepingPagePosition();
    }
    else if (offset > 0 && !ui.has_next_page())
    {
        const bool current_page_was_full = ui.is_current_page_full();
        if (ExpandCandidatesKeepingPagePosition() && !current_page_was_full)
        {
            // Newly loaded items first fill the unused slots on the current last
            // page. Refresh that page instead of skipping those items by
            // advancing immediately.
            return PageMoveResult::CurrentPageRefilled;
        }
    }
    if (offset < 0 ? ui.has_prev_page() : ui.has_next_page())
    {
        ui.page_index += offset;
        return PageMoveResult::Moved;
    }
    return PageMoveResult::Unchanged;
}

int MoveToExpandedCandidate(int absolute_index, const std::wstring &expected_text)
{
    auto &ui = Global::candidate_ui;
    if (ui.page_size <= 0 || expected_text.empty())
        return -1;
    const auto matches = [&](size_t index) {
        return string_to_wstring(CandidateTextForOutput(ui.items[index].word)) == expected_text;
    };
    // 点下去之后候选可能被异步结果插队；下标对不上时按显示文字重新定位，同字取最靠前的那个。
    size_t index = static_cast<size_t>((std::max)(absolute_index, 0));
    if (index >= ui.items.size() || !matches(index))
    {
        index = 0;
        while (index < ui.items.size() && !matches(index))
            ++index;
        if (index >= ui.items.size())
            return -1;
    }
    ui.begin_selection();
    ui.page_index = static_cast<int>(index) / ui.page_size;
    ui.selected_index_in_page = static_cast<int>(index) % ui.page_size;
    ui.clear_page();
    return ui.selected_index_in_page;
}

std::string CandidateDatabaseKey(const WordItem &item, const std::string &context_key)
{
    if (!item.canonical_pinyin.empty())
        return item.canonical_pinyin;
    if (g_inputSession->get_pinyin_sequence().size() == 1)
        return item.pinyin;
    auto segments = quanpin::split_segments(context_key);
    const size_t han_count = CommonUtils::count_han_chars(item.word);
    if (segments.empty() || han_count == 0)
        return item.pinyin;
    if (segments.size() > han_count)
        segments.resize(han_count);
    return quanpin::join_segments(segments);
}

std::pair<std::string, std::string> RankingKeysForCandidate(const WordItem &item)
{
    const std::string context_key = CurrentRankingContextKey();
    return {context_key, CandidateDatabaseKey(item, context_key)};
}

// Stopwatch for the per-keystroke candidate build. Everything this function does
// runs on the shared task thread, so a stall anywhere in it delays the hide/show
// messages queued behind it — which is what reaches the screen as flicker. The
// splits exist to tell those segments apart: the engine candidate lookup and the
// user-dictionary fixed-position pass both touch a database, and only a
// measurement says which one is paying for it.
class CandidateBuildTimer
{
  public:
    // Milliseconds since the previous split, then restarts the segment.
    double Split()
    {
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - last_).count();
        last_ = now;
        return ms;
    }
    double TotalMs() const
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start_).count();
    }

  private:
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point last_ = start_;
};

void PrepareCandidateList(uint64_t client_id, uint64_t activation_epoch)
{
    CandidateBuildTimer segment;
    // Zero means the branch taken this keystroke has no such segment, not that
    // the segment was instant.
    double queryMs = 0;
    double fixedPosMs = 0;

    auto &ui = Global::candidate_ui;
    std::string pinyin = wstring_to_string(Global::PinyinString);
    const std::string current_input = g_inputSession->get_pinyin_sequence_with_cases();
    std::vector<WordItem> items;
    if (g_english_input_mode)
    {
        // Do not expose transient Chinese/raw fallback candidates while the
        // dedicated English query is in flight.
    }
    else
    {
        items = g_inputSession->get_candidates();
        queryMs = segment.Split();
        user_dictionary::apply_fixed_positions(
            user_dictionary::default_user_db_path(), CurrentRankingContextKey(), items,
            g_inputSession->get_pinyin_sequence().size() == 1,
            [](const std::string &key, const std::string &value) { return g_inputSession->find_candidate(key, value); },
            false);
        fixedPosMs = segment.Split();
        if (g_inputSession->get_pinyin_sequence().size() == 1 && items.size() > 24)
            items.resize(24);
    }

    // R4：光标前缀为空时不造「整串假候选」——前缀为空就该没有候选（候选窗由调用方
    // 收起）。caret 未设置时 prefix_end 等于串长，此分支永不触发，现状零差异。
    if (items.empty() && !g_english_input_mode &&
        !FanyImeIpc::IsCaretPrefixEmpty(g_inputSession->prefix_end(),
                                        g_inputSession->get_pinyin_sequence_with_cases().size()))
    {
        items.emplace_back(pinyin, pinyin, 1, CandidateSource::Generated);
    }

    // Whatever the branch above did that the two splits did not already claim.
    const double branchMs = segment.Split();
    const size_t itemCount = items.size();

    ui.set_items(std::move(items));
    RefreshCandidatePageUi(false);
    PublishCandidateUiOwner(client_id, activation_epoch);
    const double uiMs = segment.Split();

    const SchemeType scheme = g_inputSession->current_scheme_type();
    g_dedicated_english_answer_pending = false;
    if (g_english_input_mode)
    {
        UpdateEnglishInput(current_input, client_id, activation_epoch, true);
        g_dedicated_english_answer_pending = !current_input.empty() && EnglishIme::IsRunning();
    }
    else
    {
        UpdateEnglishInput("");
    }
    const double englishMs = segment.Split();

    MixedCandidates::Request mixed;
    if (!g_english_input_mode && GetConfiguredEnglishCandidatesEnabled() &&
        (scheme == SchemeType::Quanpin || scheme == SchemeType::Shuangpin) &&
        (!GlobalIme::composition.creating_word.active || GetConfiguredSentenceTranslationEnabled()))
    {
        mixed.english = true;
        mixed.english_min_prefix = static_cast<size_t>(GetConfiguredEnglishMixedInputMinChars());
        mixed.english_first_page_count = static_cast<size_t>(GetConfiguredEnglishMixedInputFirstPageCount());
        mixed.input = current_input;
        mixed.scheme = scheme;
    }
    UpdateMixedInput(std::move(mixed), client_id, activation_epoch);
    const double mixedMs = segment.Split();

    CAND_DIAG_LOGF(L"candidate build total_ms={:.1f} query_ms={:.1f} fixed_pos_ms={:.1f} branch_ms={:.1f} "
                   L"ui_ms={:.1f} english_ms={:.1f} mixed_ms={:.1f} items={}",
                   segment.TotalMs(), queryMs, fixedPosMs, branchMs, uiMs, englishMs, mixedMs, itemCount);

    if (!g_english_input_mode && SentenceModeForClient(client_id) && IsEnglishOutputEnabled())
    {
        const auto segments = quanpin::split_segments(g_inputSession->get_pinyin_segmentation());
        if (segments.size() >= 4 && !ui.items.empty() && OutputLanguagePolicy::ContainsHan(ui.items.front().word))
        {
            const auto &cw = GlobalIme::composition.creating_word;
            const std::string spec_source =
                CandidateTextForOutput(std::string(cw.prefix()) + ui.items.front().word + std::string(cw.suffix()));
            SentenceTranslation::RequestSpeculative(spec_source, 300);
        }
        else
        {
            SentenceTranslation::CancelSpeculative();
        }
    }
    else
    {
        SentenceTranslation::CancelSpeculative();
    }
}
} // namespace FanyNamedPipe
