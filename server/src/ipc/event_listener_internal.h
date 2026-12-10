#pragma once

// event_listener*.cpp 之间共享的内部声明：拆分前同在 event_listener.cpp 里、现在跨文件使用的状态、类型与函数。
// 只给 server/src/ipc/event_listener*.cpp 包含，其他地方不要引用。

#include <Windows.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "ipc.h"
#include "ipc/async_request_origin.h"
#include "ipc/candidate_selection_policy.h"
#include "ipc/candidate_ui_owner.h"
#include "ipc/event_listener.h"
#include "window/caret_state_indicator_policy.h"

// IPC logging is compiled out. The macros still have to *mention* their arguments, otherwise every
// parameter of the log helpers below is unreferenced (C4100). sizeof keeps the arguments in an
// unevaluated context, so nothing is computed and no side effect runs — only the name is used.
template <typename... Args> int FanyIpcDiscardLogArgs(const Args &...);
#define FANY_IPC_LOG_RAW(message) ((void)sizeof(FanyIpcDiscardLogArgs(message)))
#define FANY_IPC_LOGW(message) ((void)sizeof(FanyIpcDiscardLogArgs(message)))
#define FANY_IPC_LOGF(...) ((void)sizeof(FanyIpcDiscardLogArgs(__VA_ARGS__)))

namespace Global
{
struct CandidatePageSnapshot;
}

namespace event_listener_detail
{
using AsyncRequestOrigin = FanyImeIpc::AsyncRequestOrigin;

extern bool g_english_input_mode;
extern std::atomic_bool g_output_language_english;
// Glosses are a cache keyed by TranslationIdentity, not the current page's
// results: the next keystroke's page mostly repeats the same words, and
// rebuilding it without their glosses first shrank every row, then grew it back
// once the lookup answered. Bounded like candidate caches, and dropped whenever
// the provider set changes (the target language is already in the identity).
constexpr size_t kMaxCandidateTranslationGlosses = 2048;
struct CandidateTranslationGloss
{
    std::string text;
    // english.db glosses use ", " between synonyms of one sense; an AI gloss is
    // a sentence whose commas are punctuation, so only dictionary glosses may be
    // trimmed at them.
    bool from_dictionary = false;
};
extern std::unordered_map<std::string, CandidateTranslationGloss> g_candidate_translation_glosses;
extern std::string g_candidate_translation_signature;
extern bool g_translation_candidates_active;
extern std::vector<WordItem> g_translation_saved_items;
extern int g_translation_saved_page_index;
extern int g_translation_saved_selected_index;
extern bool g_translation_saved_selection_started;
extern bool g_dedicated_english_answer_pending;
extern int g_authoritative_cn_mode;

std::string TranslationIdentity(const EnglishIme::TranslationQuery &query);
// 译文页正占着候选框：items 不是这次输入的候选，异步结果不能往里合并，也不能按会话扩展。
bool IsCandidateSubPageActive();
// 把界面线程记下的鼠标操作落到 candidate_ui.selection_started。工作线程每取一个任务先调一次，
// 这样排在鼠标操作之前入队的异步结果也看得到它。
void LatchCandidateUiInteraction();
// 异步候选（英文、混输）能否改动当前列表：子页占着或用户已开始选词时都不行。
bool CanMergeAsyncCandidates();
bool IsUiLessMode();
void ApplyUiLessFromPacket(const FanyImeNamedpipeData &pipe_data);
void RequestShowCandidateWindow();
void HideCandidateWindowAndDropItems();

void PublishCandidateUiOwner(uint64_t client_id, uint64_t activation_epoch);
FanyImeIpc::CandidateUiOwner SnapshotCandidateUiOwner();
bool CandidateUiOwnerIsCurrent(const FanyImeIpc::CandidateUiOwner &owner);
void PublishStatusSnapshotValue(int packed_state);
void SetEnglishInputMode(bool enabled);
bool IsEnglishOutputEnabled();
bool IsSensitiveInputField();
void SetSensitiveInputField(bool sensitive_field);
void ToggleOutputLanguage(uint64_t client_id, uint64_t activation_epoch, int anchor_x, int anchor_y);
void SendOutputLanguageState(uint64_t client_id, uint64_t activation_epoch);
void PostOutputTranslationFallbackBadge(int anchor_x, int anchor_y);
void RememberClientStatusSnapshot(uint64_t client_id, int packed_state);
void ForgetClientStatusSnapshot(uint64_t client_id);
int RecallClientStatusSnapshot(uint64_t client_id);
void PostCaretStateBadge(FanyImeUi::CaretStateBadge badge, int x, int y);
void PostOutputLanguageBadge(bool english, int x, int y);

void UpdateEnglishInput(const std::string &input, uint64_t client_id = 0, uint64_t activation_epoch = 0,
                        bool dedicated_mode = false);
// 混输英文的查询请求；request.input 为空表示取消。
void UpdateMixedInput(MixedCandidates::Request request, uint64_t client_id = 0, uint64_t activation_epoch = 0);
AsyncRequestOrigin FindEnglishRequestOrigin(const std::string &input, uint64_t generation);
AsyncRequestOrigin FindMixedRequestOrigin(const std::string &input, uint64_t generation);
std::string CandidateTextForOutput(const std::string &text);
std::wstring BuildCreateWordPipePayload(const std::string &remaining_raw_input_with_cases,
                                        const std::string &current_word, const std::wstring &caret_suffix = {});
std::wstring BuildSentenceCaretSuffix(uint64_t client_id, std::size_t raw_caret);
// Safe PostMessage wrappers: never post to a null/destroyed HWND (which would
// leak messages into the calling thread's undrained thread message queue).
bool PostToMainWindow(UINT msg, WPARAM wparam = 0, LPARAM lparam = 0);
bool PostToFtbWindow(UINT msg, WPARAM wparam = 0, LPARAM lparam = 0);
// segmented_pinyin 定下来之后调用：双拼组合时把原串切分和全拼切分记进 GlobalIme::composition，
// 供「双拼显示全拼」使用，其余组合清空。
void SyncShuangpinPreeditForms();

// event_listener_candidates.cpp
void EnsureCandidatePageReady();
std::wstring BuildUiLessCandidatePageW();
void RefreshCandidatePageUi(bool show_window);

// event_listener_pipes.cpp
void WakeNamedPipeListenersForShutdown();
void NotifyReversePipeMonitor();
} // namespace event_listener_detail

namespace FanyNamedPipe
{
enum class TaskType
{
    ShowCandidate,
    HideCandidate,
    HideCaretState,
    MoveCandidate,
    ImeKeyEvent,
    LangbarRightClick,
    IMESwitch,
    PuncSwitch,
    DoubleSingleByteSwitch,
    ApplyEnglishCandidates,
    ApplyCandidateTranslations,
    ApplyMixedCandidates,
    StoreUserPhrase,
    ClientActivated,
    ClientDeactivated,
    ClientSuspended,
    StatusSnapshot,
    UiCommitCandidate,
    UiPinCandidate,
    UiDeleteCandidate,
    UiFixCandidatePosition,
    UiClearCandidatePosition,
    UiPageUp,
    UiPageDown,
    UiCommitCandidateAt,
    UiExpandCandidates,
    ReloadInputSession,
    EnsureInputSessionMatchesConfig,
    ApplyCandidatePageSize,
    RefreshCandidatePage,
    SentenceTranslationResult,
    SentenceVocabReady,
    ResetInputSessionCache,
    ExitEnglishInputMode,
    ToolbarLanguageToggle,
};

enum class PageMoveResult
{
    Unchanged,
    // An expansion filled out the current page; the page index did not move.
    CurrentPageRefilled,
    Moved,
};

// event_listener_candidates.cpp
std::string CurrentRankingContextKey();
std::string EnglishRankingContextKey();
// 混输英文槽位：按小写输入记，是英文在候选列表里的下标，上限是首页末位。
std::string EnglishInputKey();
int EnglishSlotMaximum();
FanyImeIpc::EnglishPlacement CurrentEnglishPlacement(const std::vector<WordItem> &items);
// 只判断 ExpandCandidatesKeepingPagePosition 还有没有可能展开出新候选，不改任何状态。
bool CanExpandCandidatesKeepingPagePosition();
bool ExpandCandidatesKeepingPagePosition();
PageMoveResult MoveCandidatePage(int offset);
// 把当前页挪到卷轴展开面板里点中的那个候选所在的页，返回它在页内的下标；核对不上返回 -1。
int MoveToExpandedCandidate(int absolute_index, const std::wstring &expected_text);
std::pair<std::string, std::string> RankingKeysForCandidate(const WordItem &item);

// event_listener_worker.cpp
void NoteTopCommitPushed(uint64_t client_id, uint64_t activation_epoch);
void EnqueueTask(TaskType type, const FanyImeNamedpipeData &pipeData, uint64_t activation_epoch);
// ranking_candidates 为空时按当前候选页排位。
void EnqueueAdjustCandidateRankingTask(bool english, const std::string &context_key, const std::string &entry_key,
                                       const std::string &word, uint64_t client_id, uint64_t activation_epoch,
                                       const std::vector<WordItem> *ranking_candidates = nullptr);
void EnqueueLearnEnteredEnglishWordTask(const std::string &word);
// 混输英文槽位的调频。selected_index 为空：选中了占槽位的英文（english_index），按名次前移；
// 否则越过了英文选了 selected_index 处的候选，英文后退一位。
void EnqueueLearnEnglishSlotTask(const std::string &code, int english_index, std::optional<int> selected_index,
                                 uint64_t client_id, uint64_t activation_epoch);

// event_listener_keys.cpp
// 把译文页换回进入之前的那一屏；没打开时什么都不做。
void ExitCandidateSubPage();
void HandleToolbarLanguageToggle(bool from_ime_enabled);

// event_listener.cpp
bool SendUiLessCompositionToClient(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id);
// UI-less only: tell the candidate owner that its page changed outside a key reply, so the host redraws the list
// that digits and Space now commit from. A no-op for clients that draw nothing themselves.
void PushUiLessCandidatesToOwner();

// 拆分前 event_listener.cpp 里的前置声明，定义分布在各个 event_listener*.cpp。
void PrepareCandidateList(uint64_t client_id, uint64_t activation_epoch);
void RequestCurrentOutputTranslations();
void HandleImeKey(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id);
void ClearState();
void ProcessSelectionKey(UINT keycode, uint64_t client_id, uint64_t activation_epoch, int forced_index_in_page = -1,
                         bool count_first_word = true);
void WaitForCandidateRenderSync(UINT keycode);
void ApplyEnglishCandidates(std::vector<WordItem> candidates, const std::string &input, uint64_t generation);
void ApplyCandidateTranslations(std::vector<EnglishIme::TranslationResult> results, uint64_t generation, bool merge);
void ApplyMixedCandidates(MixedCandidates::Result result, const std::string &input, uint64_t generation);
void EnqueueStoreUserPhraseTask(const std::string &pinyin, const std::string &word, bool pinyin_is_canonical = false);
void CancelSentenceConfirmation();
std::optional<DWORD> SentenceConfirmationTimeLeft();
void DeliverSentenceTranslationIfReady();
bool DismissSentenceTranslation();
bool ToggleSentencePreview();
void PopulateSentencePreview(Global::CandidatePageSnapshot &page);
void HoldSentenceComposition(uint64_t client_id = 0);
bool RetainSelectedSentence(uint64_t client_id);
bool SentenceModeForClient(uint64_t client_id);
void SendSentenceTranslationState(uint64_t client_id, uint64_t activation_epoch);
void UpdateSentenceTranslationPreview();
bool RefreshSentenceTranslationPreview();
bool AccumulateSentenceCandidate(const WordItem &item, uint64_t client_id, uint64_t activation_epoch);
void PrepareSentenceConfirmation(uint64_t client_id, uint64_t activation_epoch, bool force_chinese = false,
                                 uint64_t request_id = 0);
void HandleSentenceConfirmation(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id,
                                bool force_chinese = false);
bool HandleSentencePunctuation(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id, WCHAR punctuation);
void HandleSentenceRawMerge(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id, bool uppercase);
bool ResolveCandidateItem(int one_based_index, WordItem &item);
bool SendCurrentDataToClient(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id);
} // namespace FanyNamedPipe
