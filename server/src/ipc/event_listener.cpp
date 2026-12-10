#include "event_listener.h"
#include <Windows.h>
#include <debugapi.h>
#include <ioapiset.h>
#include <string>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <utility>
#include <unordered_map>
#include "Ipc.h"
#include "ipc/async_request_origin.h"
#include "ipc/candidate_ui_owner.h"
#include "ipc/input_key_policy.h"
#include "defines/defines.h"
#include "ipc.h"
#include "defines/globals.h"
#include "utils/common_utils.h"
#include "global/globals.h"
#include "window/caret_state_indicator.h"
#include "window/caret_state_indicator_policy.h"
#include "utils/ime_utils.h"
#include "cloud/cloud_translation.h"
#include "english/english_ime.h"
#include "config/ime_config.h"
#include "engine/contracts/uiless_page.h"
#include "log/candidate_diag_log.h"
#include "ipc/event_listener_internal.h"
#include "cloud/sentence_translation.h"
#include "ipc/output_language_policy.h"

using namespace event_listener_detail;

namespace event_listener_detail
{
bool g_english_input_mode = false;
std::atomic_bool g_output_language_english{OutputLanguagePolicy::InitialOutputLanguageIsEnglish()};
} // namespace event_listener_detail

namespace
{
// Sticky UILess for the active Main-pipe client. When set, never raise the
// candidate HWND — hosts (games) draw via ITfUIElementSink instead.
bool g_activate_uiless = false;
bool g_session_uiless = false;
} // namespace

namespace
{
// 界面线程记下的鼠标操作所在页面代次，0 表示没有。不走任务队列：排在它前面的异步结果
// 必须在合并前就看到它，而且鼠标事件不能打断翻页任务的合并。
std::atomic<std::uint64_t> g_candidate_ui_interaction_generation{0};
} // namespace

namespace event_listener_detail
{
std::unordered_map<std::string, CandidateTranslationGloss> g_candidate_translation_glosses;
std::string g_candidate_translation_signature;

// 副候选框：Ctrl+Enter 在高亮候选有多条译义时，把候选框整个换成那几条译义，让空格/
// 数字键像选普通候选一样选一条上屏。输入串一个字都没动，所以退出这个子模式时把原来的
// items / 页码 / 高亮位原样放回去就行，不需要重新查词。
bool g_translation_candidates_active = false;
std::vector<WordItem> g_translation_saved_items;
int g_translation_saved_page_index = 0;
int g_translation_saved_selected_index = 0;
bool g_translation_saved_selection_started = false;

std::string TranslationIdentity(const EnglishIme::TranslationQuery &query)
{
    return GetConfiguredTranslation()->target_language + ":" +
           (query.direction == EnglishIme::TranslationDirection::EnglishToChinese ? "e:" : "z:") + query.key;
}

bool IsCandidateSubPageActive()
{
    return g_translation_candidates_active;
}

void LatchCandidateUiInteraction()
{
    const std::uint64_t generation = g_candidate_ui_interaction_generation.exchange(0, std::memory_order_acq_rel);
    // 只认用户操作时屏幕上那一页；之后已经换了一批候选，就不该冻结新的这批。
    if (generation != 0 && generation == Global::LoadCandidatePageSnapshot()->generation)
        Global::candidate_ui.begin_selection();
}

bool CanMergeAsyncCandidates()
{
    return !IsCandidateSubPageActive() && !Global::candidate_ui.selection_started;
}

bool IsUiLessMode()
{
    return g_activate_uiless || g_session_uiless;
}

void ApplyUiLessFromPacket(const FanyImeNamedpipeData &pipe_data)
{
    const bool wasUiLess = IsUiLessMode();
    if (pipe_data.event_type == FanyImePipeEventType::ClientActivated)
    {
        g_activate_uiless = (pipe_data.keycode != 0);
        g_session_uiless = g_activate_uiless;
    }
    else if (FanyImePipeEventType::IsRouteDeactivation(pipe_data.event_type))
    {
        g_activate_uiless = false;
        g_session_uiless = false;
    }
    else if (pipe_data.event_type == FanyImePipeEventType::KeyEvent ||
             pipe_data.event_type == FanyImePipeEventType::InputStateAction ||
             pipe_data.event_type == FanyImePipeEventType::ShowCandidateWnd ||
             pipe_data.event_type == FanyImePipeEventType::MoveCandidateWnd ||
             pipe_data.event_type == FanyImePipeEventType::HideCandidateWnd)
    {
        g_session_uiless = g_activate_uiless || ((pipe_data.modifiers_down & FanyImePipeFlags::UiLess) != 0);
    }

    if (!wasUiLess && IsUiLessMode())
    {
        g_candidate_translation_signature.clear();
        g_candidate_translation_glosses.clear();
        EnglishIme::ClearTranslations();
        // A prior non-UILess session may have left the candidate HWND visible;
        // hide it immediately when the host takes over drawing.
        ::is_global_wnd_cand_shown = false;
        Global::SetCandidateWindowRenderedVisible(false);
        if (::global_hwnd && IsWindow(::global_hwnd))
        {
            PostMessage(::global_hwnd, WM_HIDE_MAIN_WINDOW, 0, 0);
        }
        // Same for a caret badge shown just before the host went UILess.
        if (const HWND caretState = ::global_hwnd_caret_state)
        {
            PostMessage(caretState, WM_HIDE_CARET_STATE, 0, 0);
        }
    }
}

// Dedicated English queries (English mode, Y mode) publish a placeholder page
// while the dictionary lookup is in flight: empty in English mode, the bare
// typed word in Y mode (see PrepareCandidateList). Painting it collapsed the
// card to one row, and ApplyEnglishCandidates grew it back a moment later — a
// height flash on every keystroke. The English worker answers every non-empty
// input (no match becomes the raw fallback) and that answer requests its own
// show, so the placeholder is never worth painting. Set by PrepareCandidateList
// for each dedicated query, cleared when its answer is applied.
bool g_dedicated_english_answer_pending = false;
} // namespace event_listener_detail

namespace
{
bool IsDedicatedEnglishAnswerPending()
{
    // ApplyEnglishCandidates refuses answers in these states, so nothing
    // would ever release the show.
    return g_dedicated_english_answer_pending && !GlobalIme::composition.creating_word.active &&
           !IsCandidateSubPageActive();
}
} // namespace

namespace event_listener_detail
{
void RequestShowCandidateWindow()
{
    if (IsUiLessMode() || !::global_hwnd)
    {
        CAND_DIAG_LOGF(L"show request skipped uiless={} hwnd_present={}", IsUiLessMode(), ::global_hwnd != nullptr);
        return;
    }
    if (IsDedicatedEnglishAnswerPending())
    {
        CAND_DIAG_LOGF(L"show request deferred to english query raw_units={}",
                       GlobalIme::composition.raw_input_with_cases.size());
        return;
    }
    bool expected = false;
    if (!g_candidate_show_msg_pending.compare_exchange_strong(expected, true))
    {
        CAND_DIAG_LOGF(L"show request coalesced raw_units={} candidate_count={}",
                       GlobalIme::composition.raw_input_with_cases.size(), Global::candidate_ui.items.size());
        return;
    }
    CAND_DIAG_LOGF(L"show request posted raw_units={} candidate_count={}",
                   GlobalIme::composition.raw_input_with_cases.size(), Global::candidate_ui.items.size());
    if (!PostMessage(::global_hwnd, WM_SHOW_MAIN_WINDOW, 0, 0))
    {
        g_candidate_show_msg_pending.store(false);
    }
}

// Drop every published candidate page and hide the candidate window without
// touching the composition session. The creating-word state can survive with no
// pinyin left after a segment Backspace, and that state must not be reset just
// because there is nothing left to offer as candidates.
void HideCandidateWindowAndDropItems()
{
    // Drop published candidates before a queued show can re-render an
    // empty-preedit + stale-candidate view.
    Global::CandidateString.clear();
    Global::ClearCandidatePageSnapshot();
    Global::candidate_ui.set_items({});
    // Clear the shown flag first so async callbacks refuse to resurrect the
    // window, then post the actual hide message.
    ::is_global_wnd_cand_shown = false;
    Global::SetCandidateWindowRenderedVisible(false);
    if (::global_hwnd && IsWindow(::global_hwnd))
    {
        PostMessage(::global_hwnd, WM_HIDE_MAIN_WINDOW, 0, 0);
    }
}
} // namespace event_listener_detail

namespace
{
std::mutex g_async_request_mutex;
uint64_t g_english_generation = 0;
uint64_t g_mixed_generation = 0;
AsyncRequestOrigin g_english_request_origin;
AsyncRequestOrigin g_mixed_request_origin;
// 当前按键来自密码 / PIN 输入框（TSF 按 InputScope 判定）：不启用整句翻译。
bool g_sensitive_input_field = false;
std::mutex g_status_snapshot_mutex;
int g_latest_status_snapshot = -1;
bool g_latest_english_input_mode = false;
} // namespace

namespace event_listener_detail
{
// Global CN/EN authority for input.ime_mode_scope = "global".
// -1 until first StatusSnapshot or lazy seed from default_ime_mode.
int g_authoritative_cn_mode = -1;
} // namespace event_listener_detail

namespace
{
// The toolbar is global but the mode is per TSF client, so an activation would
// otherwise keep displaying the outgoing client's mode until the incoming one
// happens to send its first snapshot. Entries are dropped when the client's
// main pipe unregisters.
std::unordered_map<uint64_t, int> g_client_status_snapshots;

HWND g_status_snapshot_window = nullptr;
std::mutex g_candidate_ui_owner_mutex;
FanyImeIpc::CandidateUiOwnerState g_candidate_ui_owner;
} // namespace

namespace event_listener_detail
{
void PublishCandidateUiOwner(uint64_t client_id, uint64_t activation_epoch)
{
    std::lock_guard lock(g_candidate_ui_owner_mutex);
    g_candidate_ui_owner.publish(client_id, activation_epoch);
}
} // namespace event_listener_detail

namespace
{
void ClearCandidateUiOwner()
{
    std::lock_guard lock(g_candidate_ui_owner_mutex);
    g_candidate_ui_owner.clear();
}
} // namespace

namespace event_listener_detail
{
FanyImeIpc::CandidateUiOwner SnapshotCandidateUiOwner()
{
    std::lock_guard lock(g_candidate_ui_owner_mutex);
    return g_candidate_ui_owner.snapshot();
}

bool CandidateUiOwnerIsCurrent(const FanyImeIpc::CandidateUiOwner &owner)
{
    std::lock_guard lock(g_candidate_ui_owner_mutex);
    return g_candidate_ui_owner.matches(owner);
}

void PublishStatusSnapshotValue(int packed_state)
{
    std::lock_guard lock(g_status_snapshot_mutex);
    g_latest_status_snapshot = packed_state;
    const bool has_window = g_status_snapshot_window && IsWindow(g_status_snapshot_window);
    if (has_window)
    {
        PostMessage(g_status_snapshot_window, UPDATE_FTB_STATUS, packed_state, 0);
    }
}
} // namespace event_listener_detail

namespace
{
void PublishEnglishInputModeValue(bool enabled)
{
    std::lock_guard lock(g_status_snapshot_mutex);
    g_latest_english_input_mode = enabled;
    const bool has_window = g_status_snapshot_window && IsWindow(g_status_snapshot_window);
    if (has_window)
    {
        PostMessage(g_status_snapshot_window, UPDATE_FTB_ENGLISH_INPUT_MODE, enabled ? 1 : 0, 0);
    }
}
} // namespace

namespace event_listener_detail
{
void SetEnglishInputMode(bool enabled)
{
    if (g_english_input_mode == enabled)
    {
        return;
    }
    g_english_input_mode = enabled;
    PublishEnglishInputModeValue(enabled);
}

bool IsEnglishOutputEnabled()
{
    return g_output_language_english.load(std::memory_order_relaxed);
}

bool IsSensitiveInputField()
{
    return g_sensitive_input_field;
}

void SetSensitiveInputField(bool sensitive_field)
{
    g_sensitive_input_field = sensitive_field;
}

void SendOutputLanguageState(uint64_t client_id, uint64_t activation_epoch)
{
    if (client_id == 0 || activation_epoch == 0)
        return;
    SendToTsfWorkerThreadClientViaNamedpipe(client_id, activation_epoch,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::OutputLanguageChanged,
                                            IsEnglishOutputEnabled() ? L"1" : L"0");
}

void ToggleOutputLanguage(uint64_t client_id, uint64_t activation_epoch, int anchor_x, int anchor_y)
{
    g_output_language_english.store(OutputLanguagePolicy::Toggle(IsEnglishOutputEnabled()), std::memory_order_relaxed);
    SendOutputLanguageState(client_id, activation_epoch);
    PostOutputLanguageBadge(IsEnglishOutputEnabled(), anchor_x, anchor_y);
}

void RememberClientStatusSnapshot(uint64_t client_id, int packed_state)
{
    if (client_id == 0)
    {
        return;
    }
    std::lock_guard lock(g_status_snapshot_mutex);
    g_client_status_snapshots[client_id] = packed_state;
}

void ForgetClientStatusSnapshot(uint64_t client_id)
{
    std::lock_guard lock(g_status_snapshot_mutex);
    g_client_status_snapshots.erase(client_id);
}

// Returns -1 when this client has never reported a mode.
int RecallClientStatusSnapshot(uint64_t client_id)
{
    std::lock_guard lock(g_status_snapshot_mutex);
    const auto it = g_client_status_snapshots.find(client_id);
    return it == g_client_status_snapshots.end() ? -1 : it->second;
}

// Caret-badge events are presentation only. They never touch the toolbar or
// the status snapshot: StatusSnapshot remains the single source of mode state.
void PostCaretStateBadge(FanyImeUi::CaretStateBadge badge, int x, int y)
{
    const HWND hwnd = ::global_hwnd_caret_state;
    if (!hwnd || !FanyImeUi::IsUsableCaretAnchor(x, y))
        return;
    auto *request = new (std::nothrow) CaretStateIndicator::ShowRequest{std::move(badge), POINT{x, y}, IsUiLessMode()};
    if (request && !PostMessage(hwnd, WM_SHOW_CARET_STATE, 0, reinterpret_cast<LPARAM>(request)))
        delete request;
}

void PostOutputTranslationFallbackBadge(int anchor_x, int anchor_y)
{
    const HWND hwnd = ::global_hwnd_caret_state;
    if (!hwnd || IsUiLessMode() || !FanyImeUi::IsUsableCaretAnchor(anchor_x, anchor_y))
        return;
    auto *request = new (std::nothrow) CaretStateIndicator::ShowRequest{FanyImeUi::OutputTranslationFallbackBadge(),
                                                                        POINT{anchor_x, anchor_y}, false, true};
    if (request && !PostMessage(hwnd, WM_SHOW_CARET_STATE, 0, reinterpret_cast<LPARAM>(request)))
        delete request;
}

void PostOutputLanguageBadge(bool english, int anchor_x, int anchor_y)
{
    const HWND hwnd = ::global_hwnd_caret_state;
    if (!hwnd || IsUiLessMode() || !FanyImeUi::IsUsableCaretAnchor(anchor_x, anchor_y))
        return;
    auto *request = new (std::nothrow) CaretStateIndicator::ShowRequest{FanyImeUi::OutputLanguageBadge(english),
                                                                        POINT{anchor_x, anchor_y}, false, true};
    if (request && !PostMessage(hwnd, WM_SHOW_CARET_STATE, 0, reinterpret_cast<LPARAM>(request)))
        delete request;
}

void UpdateEnglishInput(const std::string &input, uint64_t client_id, uint64_t activation_epoch, bool dedicated_mode)
{
    std::lock_guard lock(g_async_request_mutex);
    const size_t mixed_min_prefix =
        dedicated_mode ? size_t{1} : static_cast<size_t>(GetConfiguredEnglishMixedInputMinChars());
    EnglishIme::OnInputChanged(input, dedicated_mode, mixed_min_prefix);
    ++g_english_generation;
    g_english_request_origin = input.empty()
                                   ? AsyncRequestOrigin{}
                                   : AsyncRequestOrigin{client_id, activation_epoch, g_english_generation, input};
}

void UpdateMixedInput(MixedCandidates::Request request, uint64_t client_id, uint64_t activation_epoch)
{
    std::lock_guard lock(g_async_request_mutex);
    const std::string input = request.input;
    MixedCandidates::OnInputChanged(std::move(request));
    ++g_mixed_generation;
    g_mixed_request_origin = input.empty() ? AsyncRequestOrigin{}
                                           : AsyncRequestOrigin{client_id, activation_epoch, g_mixed_generation, input};
}

AsyncRequestOrigin FindEnglishRequestOrigin(const std::string &input, uint64_t generation)
{
    std::lock_guard lock(g_async_request_mutex);
    if (g_english_request_origin.generation == generation && g_english_request_origin.input == input)
    {
        return g_english_request_origin;
    }
    return {};
}

AsyncRequestOrigin FindMixedRequestOrigin(const std::string &input, uint64_t generation)
{
    std::lock_guard lock(g_async_request_mutex);
    if (g_mixed_request_origin.generation == generation && g_mixed_request_origin.input == input)
    {
        return g_mixed_request_origin;
    }
    return {};
}

std::string CandidateTextForOutput(const std::string &text)
{
    return text;
}

void SyncShuangpinPreeditForms()
{
    auto &composition = GlobalIme::composition;
    composition.shuangpin_raw_segmentation.clear();
    composition.shuangpin_quanpin_segmentation.clear();
    composition.shuangpin_forms_source.clear();
    // 只有 segmented_pinyin 就是双拼会话自己的切分时才换成全拼：英文模式会把它
    // 改写成按键原串，那些组合里的字母不是双拼编码。
    if (!g_inputSession || g_inputSession->current_scheme_type() != SchemeType::Shuangpin || g_english_input_mode ||
        composition.segmented_pinyin != g_inputSession->get_pinyin_segmentation_with_cases())
    {
        return;
    }
    auto forms = g_inputSession->get_shuangpin_preedit_forms();
    if (forms.quanpin.empty())
    {
        return;
    }
    composition.shuangpin_raw_segmentation = std::move(forms.raw);
    composition.shuangpin_quanpin_segmentation = std::move(forms.quanpin);
    composition.shuangpin_forms_source = composition.segmented_pinyin;
}

bool PostToMainWindow(UINT msg, WPARAM wparam, LPARAM lparam)
{
    const HWND hwnd = ::global_hwnd;
    return hwnd != nullptr && IsWindow(hwnd) && PostMessage(hwnd, msg, wparam, lparam) != FALSE;
}

bool PostToFtbWindow(UINT msg, WPARAM wparam, LPARAM lparam)
{
    const HWND hwnd = ::global_hwnd_ftb;
    return hwnd != nullptr && IsWindow(hwnd) && PostMessage(hwnd, msg, wparam, lparam) != FALSE;
}

std::wstring BuildCreateWordPipePayload(const std::string &remaining_raw_input_with_cases,
                                        const std::string &current_word, const std::wstring &caret_suffix)
{
    // remaining_raw \t committed_word \t display_preedit [\t caret]
    // display_preedit matches the candidate-window preedit (汉字 + 剩余分词).
    // Legacy TSF only reads the first two fields. FitCreateWordPipePayload
    // guarantees the full frame never exceeds CandidateTextCapacity - 1.
    const std::wstring remaining = string_to_wstring(remaining_raw_input_with_cases);
    const std::wstring word = string_to_wstring(CandidateTextForOutput(current_word));
    const std::wstring preedit = BuildTsfPreedit(word, remaining_raw_input_with_cases);
    return FanyImeIpc::FitCreateWordPipePayload(remaining, word, preedit, FanyImePipeLimits::CandidateTextCapacity - 1,
                                                caret_suffix);
}

std::wstring BuildSentenceCaretSuffix(uint64_t client_id, std::size_t raw_caret)
{
    std::wstring suffix = L"\t" + std::to_wstring(raw_caret);
    if (client_id != 0 && ClientNegotiatedSentenceCaretEditing(client_id) &&
        !GlobalIme::composition.creating_word.is_cursor_at_end())
    {
        suffix += L"\t" + std::to_wstring(GlobalIme::composition.creating_word.cursor_utf16_offset());
    }
    return suffix;
}
} // namespace event_listener_detail

namespace FanyNamedPipe
{
void NoteCandidateUiInteraction(uint64_t page_generation)
{
    if (page_generation != 0)
        g_candidate_ui_interaction_generation.store(page_generation, std::memory_order_release);
}

void RegisterStatusSnapshotWindow(HWND toolbar_window)
{
    std::lock_guard lock(g_status_snapshot_mutex);
    g_status_snapshot_window = toolbar_window;
    if (g_latest_status_snapshot >= 0 && g_status_snapshot_window && IsWindow(g_status_snapshot_window))
    {
        PostMessage(g_status_snapshot_window, UPDATE_FTB_STATUS, g_latest_status_snapshot, 0);
    }
    if (g_status_snapshot_window && IsWindow(g_status_snapshot_window))
    {
        PostMessage(g_status_snapshot_window, UPDATE_FTB_ENGLISH_INPUT_MODE, g_latest_english_input_mode ? 1 : 0, 0);
    }
}

bool SendCurrentDataToClient(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id)
{
    const UINT msg_type = Global::MsgTypeToTsf;
    FANY_IPC_LOGF(L"[msime]: [ipc] send-current-data: msg_type={}, units={}", msg_type,
                  ::Global::candidate_ui.selected_text.size());
    const ULONGLONG send_started_at_ms = GetTickCount64();
    const bool sent = SendToTsfClientViaNamedpipe(client_id, activation_epoch, msg_type, request_id,
                                                  ::Global::candidate_ui.selected_text);
    const ULONGLONG send_elapsed_ms = GetTickCount64() - send_started_at_ms;
    if (!sent || send_elapsed_ms >= 8)
    {
        DIAG_LOGF(L"[key-latency] side=server stage=reply-send request={} client={} epoch={} elapsed_ms={} sent={}",
                  request_id, client_id, activation_epoch, send_elapsed_ms, sent);
    }
    if (sent &&
        (msg_type == Global::DataFromServerMsgType::Normal ||
         msg_type == Global::DataFromServerMsgType::CommitExactText) &&
        IsPipeActivationCurrent(client_id, activation_epoch))
    {
        ClearState();
    }
    return sent;
}

namespace
{
std::wstring BuildUiLessPagePayload(const std::wstring &preedit)
{
    const std::wstring page = BuildUiLessCandidatePageW();
    ::WriteDataToSharedMemory(page, true);
    auto &ui = Global::candidate_ui;
    const int selection = ui.page_words.empty()
                              ? 0
                              : std::clamp(ui.selected_index_in_page, 0, static_cast<int>(ui.page_words.size()) - 1);
    return FanyImeUiLessPage::Format(preedit, page, selection,
                                     Global::candidate_page_generation.load(std::memory_order_acquire));
}
} // namespace

bool SendUiLessCompositionToClient(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id)
{
    std::wstring preedit;
    if (GlobalSettings::getTsfPreeditStyleCode() == GlobalSettings::TsfPreeditStyleCode::Pinyin)
    {
        preedit = GetTsfPreedit();
    }
    Global::MsgTypeToTsf = Global::DataFromServerMsgType::UiLessComposition;
    Global::candidate_ui.selected_text = BuildUiLessPagePayload(preedit);
    return SendCurrentDataToClient(client_id, activation_epoch, request_id);
}

void PushUiLessCandidatesToOwner()
{
    if (!IsUiLessMode())
    {
        return;
    }
    const FanyImeIpc::CandidateUiOwner owner = SnapshotCandidateUiOwner();
    if (!owner || !IsPipeActivationCurrent(owner.client_id, owner.activation_epoch))
    {
        return;
    }
    // Preedit is left empty: the push only replaces the list, composition text belongs to the key path.
    SendToTsfWorkerThreadClientViaNamedpipe(owner.client_id, owner.activation_epoch,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::UiLessCandidatesChanged,
                                            BuildUiLessPagePayload(L""));
}

void ClearState()
{
    CancelSentenceConfirmation();
    SentenceTranslation::Cancel();
    ClearCandidateUiOwner();
    UpdateEnglishInput("");
    g_dedicated_english_answer_pending = false;
    // The gloss cache survives the composition: the next one starts from the
    // same common words, and its first frame should already carry them.
    g_candidate_translation_signature.clear();
    g_translation_candidates_active = false;
    g_translation_saved_items.clear();
    g_translation_saved_page_index = 0;
    g_translation_saved_selected_index = 0;
    g_translation_saved_selection_started = false;
    EnglishIme::ClearTranslations();
    CloudTranslation::Clear();
    UpdateMixedInput({});
    /* Clear dict engine state */
    g_inputSession->reset_state();
    /* 造词的状态也要清理 */
    GlobalIme::composition.clear();
    HideCandidateWindowAndDropItems();
}
} // namespace FanyNamedPipe
