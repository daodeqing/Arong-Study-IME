#include <Windows.h>
#include "input_state_shortcuts.h"
#include "ipc_negotiation.h"
#include "uiless_page.h"

#include <algorithm>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

class Pipe
{
  public:
    explicit Pipe(const wchar_t *name)
    {
        const auto deadline = GetTickCount64() + 15000;
        while (GetTickCount64() < deadline)
        {
            handle_ = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (handle_ != INVALID_HANDLE_VALUE)
            {
                DWORD mode = PIPE_READMODE_MESSAGE | PIPE_NOWAIT;
                if (SetNamedPipeHandleState(handle_, &mode, nullptr, nullptr))
                    return;
                CloseHandle(handle_);
                handle_ = INVALID_HANDLE_VALUE;
                throw std::runtime_error("Could not configure probe pipe");
            }
            Sleep(10);
        }
        throw std::runtime_error("Server did not open its pipe within 15 seconds");
    }
    ~Pipe()
    {
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
    }
    Pipe(const Pipe &) = delete;
    Pipe &operator=(const Pipe &) = delete;

    template <typename T> void Write(const T &packet)
    {
        DWORD written = 0;
        if (!WriteFile(handle_, &packet, sizeof(packet), &written, nullptr) || written != sizeof(packet))
            throw std::runtime_error("Could not write a complete probe frame");
    }

    template <typename T> T Read()
    {
        const auto deadline = GetTickCount64() + 5000;
        while (GetTickCount64() < deadline)
        {
            T packet{};
            DWORD read = 0;
            if (ReadFile(handle_, &packet, sizeof(packet), &read, nullptr))
            {
                if (read == sizeof(packet))
                    return packet;
                if (read != 0)
                    throw std::runtime_error("Truncated probe frame");
            }
            else if (GetLastError() != ERROR_NO_DATA)
                throw std::runtime_error("Probe pipe disconnected before its expected reply");
            Sleep(5);
        }
        throw std::runtime_error("Server did not acknowledge the probe within 5 seconds");
    }

  private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

void Require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

unsigned ReadModeRepliesUntilFocusReady(Pipe &workers, std::uint64_t focus_token)
{
    unsigned mode_replies = 0;
    for (unsigned count = 0; count < 64; ++count)
    {
        const auto reply = workers.Read<FanyImeNamedpipeDataToTsfWorkerThread>();
        if (reply.msg_type == FanyImeWorkerReplyType::InputModeChanged)
            ++mode_replies;
        if (reply.msg_type == FanyImeWorkerReplyType::FocusSessionReady)
        {
            Require(std::wstring(reply.data) == std::to_wstring(focus_token), "Focus token changed");
            return mode_replies;
        }
    }
    throw std::runtime_error("Compatible client did not reach the active session barrier");
}

void ProbeStatusSnapshotConvergence(Pipe &main, Pipe &workers, FanyImeNamedpipeData &activation)
{
    FanyImeNamedpipeData snapshot{};
    snapshot.event_type = FanyImePipeEventType::StatusSnapshot;
    snapshot.client_id = activation.client_id;
    snapshot.keycode = 1;

    const auto check_snapshot = [&](unsigned expected_mode_replies) {
        main.Write(snapshot);
        // Same focus token: this explicit retry is idempotent and supplies an
        // ordered worker-pipe barrier after the preceding status snapshot.
        main.Write(activation);
        Require(ReadModeRepliesUntilFocusReady(workers, activation.request_id) == expected_mode_replies,
                "Repeated status snapshots amplified full policy replies");
    };
    check_snapshot(2); // First snapshot sync plus the explicit activation's sync.
    check_snapshot(1); // Only the explicit activation sync; an old DLL echo stops.
    check_snapshot(1);

    // A genuinely new focus session still gets its own first-snapshot sync.
    ++activation.request_id;
    main.Write(activation);
    Require(ReadModeRepliesUntilFocusReady(workers, activation.request_id) == 1,
            "New focus activation did not synchronize mode exactly once");
    check_snapshot(2);
    check_snapshot(1);
}

enum class InputProbe
{
    None,
    Pinyin,
    SentencePinyin,
};

void ProbePinyin(Pipe &main, Pipe &replies, Pipe &workers, std::uint64_t client, bool sentence_mode,
                 bool english_output)
{
    constexpr std::wstring_view expected = L"你好";
    std::uint64_t request = 1000;
    const auto toggle_output = [&](bool expect_english) {
        FanyImeNamedpipeData action{};
        action.event_type = FanyImePipeEventType::InputStateAction;
        action.client_id = client;
        action.request_id = ++request;
        action.keycode = static_cast<std::uint32_t>(FanyImeInputStateShortcuts::Action::OutputLanguage);
        main.Write(action);
        for (int frame = 0; frame < 32; ++frame)
        {
            const auto reply = workers.Read<FanyImeNamedpipeDataToTsfWorkerThread>();
            if (reply.msg_type == FanyImeWorkerReplyType::OutputLanguageChanged)
            {
                Require(reply.data[0] == (expect_english ? L'1' : L'0'), "Sentence output language did not change");
                return;
            }
        }
        throw std::runtime_error("Server did not acknowledge the sentence output language");
    };
    // Leave sentence mode active but keep the probe independent of any API configuration.
    if (sentence_mode && english_output)
        toggle_output(false);

    const auto send_key = [&](std::uint32_t keycode, wchar_t character, std::uint32_t modifiers = 0) {
        FanyImeNamedpipeData key{};
        key.event_type = FanyImePipeEventType::KeyEvent;
        key.client_id = client;
        key.request_id = ++request;
        key.keycode = keycode;
        key.wch = character;
        // Request the candidate page through the same contract used by a host-drawn TSF list.
        key.modifiers_down = FanyImePipeFlags::UiLess | modifiers;
        main.Write(key);
        const auto reply = replies.Read<FanyImeNamedpipeDataToTsf>();
        Require(reply.request_id == request, "Pinyin key reply did not match its request");
        return reply;
    };
    const auto reply_text = [](const FanyImeNamedpipeDataToTsf &reply) {
        const auto end = std::find(std::begin(reply.candidate_string), std::end(reply.candidate_string), L'\0');
        return std::wstring(std::begin(reply.candidate_string), end);
    };

    FanyImeUiLessPage::Payload candidates;
    for (const wchar_t letter : std::wstring_view(L"nihao"))
    {
        const auto reply = send_key(static_cast<std::uint32_t>(letter - L'a' + L'A'), letter);
        Require(reply.msg_type == FanyImeReplyType::UiLessComposition, "Pinyin letter did not return a candidate page");
        candidates = FanyImeUiLessPage::Parse(reply_text(reply));
    }
    const auto leading_candidate = std::wstring_view(candidates.page).substr(0, candidates.page.find(L','));
    Require(candidates.hasPage && leading_candidate == expected, "The first candidate for nihao was not 你好");

    const auto space = send_key(VK_SPACE, L' ');
    if (sentence_mode)
    {
        Require(space.msg_type == FanyImeReplyType::NeedToCreateWord && reply_text(space) == L"\t你好\t你好",
                "Space did not retain 你好 in sentence composition");
        const auto commit = send_key(VK_RETURN, L'\r', 2u); // Ctrl
        Require(commit.msg_type == FanyImeReplyType::CommitExactText && reply_text(commit) == expected,
                "Ctrl+Enter did not commit the selected Chinese sentence");
        if (english_output)
            toggle_output(true);
        std::cout << "Real Server: sentence-mode Pinyin, Space selection and Ctrl+Enter Chinese commit passed\n";
        return;
    }
    Require(space.msg_type == FanyImeReplyType::Normal || space.msg_type == FanyImeReplyType::CommitExactText,
            "Space did not commit the first Pinyin candidate");
    Require(reply_text(space) == expected, "Space did not commit 你好");
    std::cout << "Real Server: nihao returned the expected Chinese candidate and Space committed it\n";
}

void Probe(unsigned sequence, bool legacy, bool incompatible, bool character_set_shortcut = false,
           InputProbe input_probe = InputProbe::None)
{
    const auto client = (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32) | sequence;
    Pipe replies(FANY_IME_TO_TSF_NAMED_PIPE);
    FanyImePipeHello endpoint{};
    endpoint.client_id = client;
    endpoint.pipe_role = FanyImePipeRole::ToTsf;
    replies.Write(endpoint);
    Require(replies.Read<FanyImeNamedpipeDataToTsf>().msg_type == FanyImeReplyType::PipeReady,
            "Reply endpoint was not registered");
    Pipe workers(FANY_IME_TO_TSF_WORKER_THREAD_NAMED_PIPE);
    endpoint.pipe_role = FanyImePipeRole::ToTsfWorkerThread;
    workers.Write(endpoint);
    Require(workers.Read<FanyImeNamedpipeDataToTsfWorkerThread>().msg_type == FanyImeWorkerReplyType::PipeReady,
            "Worker endpoint was not registered");

    Pipe main(FANY_IME_NAMED_PIPE);
    const bool sentence_mode = input_probe == InputProbe::SentencePinyin;
    const std::uint32_t sentence_capabilities = FanyImeProtocol::CompositionRestore | FanyImeProtocol::SentenceTranslation |
                                                FanyImeProtocol::SentenceAutoCommit | FanyImeProtocol::InputStateShortcuts;
    auto hello = FanyImeProtocol::Hello(client, sequence,
                                        FanyImeProtocol::Capabilities | (sentence_mode ? sentence_capabilities : 0u) |
                                            (character_set_shortcut ? FanyImeProtocol::CharacterSetShortcut : 0u));
    if (legacy)
    {
        hello = {};
        hello.client_id = client;
        hello.event_type = FanyImePipeEventType::ClientHello;
    }
    if (incompatible)
        ++hello.wch;
    main.Write(hello);
    if (!legacy)
    {
        const auto acknowledgement = replies.Read<FanyImeNamedpipeDataToTsf>();
        Require(acknowledgement.request_id == sequence, "Registration correlation was lost");
        if (incompatible)
        {
            Require(acknowledgement.msg_type == FanyImeReplyType::ProtocolMismatch,
                    "Server accepted an incompatible major protocol");
            return;
        }
        Require(FanyImeProtocol::AcceptReply(acknowledgement, sequence), "Versioned registration failed");
        Require(((FanyImeProtocol::ReplyCapabilities(acknowledgement) & FanyImeProtocol::CharacterSetShortcut) != 0) ==
                    character_set_shortcut,
                "Character-set shortcut capability was not negotiated correctly");
        if (sentence_mode)
            Require((FanyImeProtocol::ReplyCapabilities(acknowledgement) & sentence_capabilities) ==
                        sentence_capabilities,
                    "Sentence translation capabilities were not negotiated");
    }

    FanyImeNamedpipeData activation{};
    activation.event_type = FanyImePipeEventType::ClientActivated;
    activation.client_id = client;
    activation.request_id = sequence + 100;
    main.Write(activation);
    bool activated = false;
    bool english_output = false;
    bool sentence_enabled = false;
    for (int count = 0; count < 32; ++count)
    {
        const auto reply = workers.Read<FanyImeNamedpipeDataToTsfWorkerThread>();
        if (reply.msg_type == FanyImeWorkerReplyType::OutputLanguageChanged)
            english_output = reply.data[0] == L'1';
        if (reply.msg_type == FanyImeWorkerReplyType::SentenceTranslationChanged)
            sentence_enabled = reply.data[0] == L'1';
        if (reply.msg_type == FanyImeWorkerReplyType::FocusSessionReady)
        {
            Require(std::wstring(reply.data) == std::to_wstring(activation.request_id), "Focus token changed");
            activated = true;
            break;
        }
    }
    Require(activated, "Compatible client did not reach the active session barrier");
    Require(!sentence_mode || sentence_enabled, "The Server configuration does not enable sentence translation");
    if (input_probe == InputProbe::None)
        ProbeStatusSnapshotConvergence(main, workers, activation);
    else
        ProbePinyin(main, replies, workers, client, sentence_mode, english_output);
    activation.event_type = FanyImePipeEventType::ClientDeactivated;
    main.Write(activation);
}

int main(int argc, char **argv)
{
    try
    {
        if (argc == 2 && std::string_view(argv[1]) == "--check-pinyin")
        {
            Probe(1, false, false, false, InputProbe::Pinyin);
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-sentence-pinyin")
        {
            Probe(1, false, false, false, InputProbe::SentencePinyin);
            return 0;
        }
        Require(argc == 1, "Usage: msime-ipc-probe [--check-pinyin|--check-sentence-pinyin]");
        Probe(1, false, false);
        Probe(2, true, false);
        Probe(3, false, true);
        Probe(4, false, false); // reconnect after the rejected client
        Probe(5, false, false, true);
        Probe(1, false, false); // A new registration of the original client must sync again.
        std::cout
            << "Real Server: new client, legacy client, version rejection, reconnect, optional shortcut capability "
               "and bounded status synchronization passed\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
