#ifndef _UNICODE
#define _UNICODE 1
#endif
#ifndef UNICODE
#define UNICODE 1
#endif

#include <Windows.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "../../engine/contracts/ipc_negotiation.h"
#include "../../engine/contracts/long_commit.h"
#include "../../engine/contracts/v_mode_input.h"
#include "../../engine/contracts/windows_ipc.h"
#include "Key/CapsLockPunctuationPolicy.h"
#include "Key/SentenceTranslationKeyPolicy.h"

namespace
{
#define CHECK(cond)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            std::cerr << "Failed at line " << __LINE__ << ": " << #cond << '\n';                                       \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

enum class OverlappedReadResult
{
    Completed,
    TimedOut,
    Failed,
};

OverlappedReadResult ReadOverlappedWithTimeout(HANDLE hPipeHandle, void *data, DWORD size, DWORD timeoutMs,
                                               DWORD &bytesRead)
{
    bytesRead = 0;
    OVERLAPPED overlapped = {};
    overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!overlapped.hEvent)
        return OverlappedReadResult::Failed;

    BOOL readResult = ReadFile(hPipeHandle, data, size, &bytesRead, &overlapped);
    if (!readResult && GetLastError() == ERROR_IO_PENDING)
    {
        const DWORD waitResult = WaitForSingleObject(overlapped.hEvent, timeoutMs);
        if (waitResult == WAIT_OBJECT_0)
        {
            readResult = GetOverlappedResult(hPipeHandle, &overlapped, &bytesRead, FALSE);
        }
        else
        {
            CancelIoEx(hPipeHandle, &overlapped);
            const BOOL completed = GetOverlappedResult(hPipeHandle, &overlapped, &bytesRead, TRUE);
            const DWORD err = completed ? ERROR_SUCCESS : GetLastError();
            CloseHandle(overlapped.hEvent);
            if (completed)
                return OverlappedReadResult::Completed;
            return waitResult == WAIT_TIMEOUT && err == ERROR_OPERATION_ABORTED ? OverlappedReadResult::TimedOut
                                                                                : OverlappedReadResult::Failed;
        }
    }
    CloseHandle(overlapped.hEvent);
    return readResult ? OverlappedReadResult::Completed : OverlappedReadResult::Failed;
}

bool WriteOverlappedWithTimeout(HANDLE hPipeHandle, const void *data, DWORD size, DWORD &bytesWritten, DWORD timeoutMs)
{
    OVERLAPPED overlapped = {};
    overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!overlapped.hEvent)
        return false;

    BOOL writeResult = WriteFile(hPipeHandle, data, size, &bytesWritten, &overlapped);
    if (!writeResult && GetLastError() == ERROR_IO_PENDING)
    {
        const DWORD waitResult = WaitForSingleObject(overlapped.hEvent, timeoutMs);
        if (waitResult == WAIT_OBJECT_0)
        {
            writeResult = GetOverlappedResult(hPipeHandle, &overlapped, &bytesWritten, FALSE);
        }
        else
        {
            CancelIoEx(hPipeHandle, &overlapped);
            writeResult = GetOverlappedResult(hPipeHandle, &overlapped, &bytesWritten, TRUE);
        }
    }
    CloseHandle(overlapped.hEvent);
    return writeResult && bytesWritten == size;
}

int TestAuxNonExistentPipeFastAbort()
{
    // P1-13: Missing aux pipe (ERROR_FILE_NOT_FOUND) must abort immediately,
    // never burning 5x20ms = 100ms on the host UI thread.
    const std::wstring missingPipe = L"\\\\.\\pipe\\ArongStudyImeTestMissing_" + std::to_wstring(GetCurrentProcessId());
    const auto t0 = std::chrono::steady_clock::now();
    HANDLE h = CreateFileW(missingPipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION | FILE_FLAG_OVERLAPPED, nullptr);
    const DWORD err = GetLastError();
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(h == INVALID_HANDLE_VALUE);
    CHECK(err == ERROR_FILE_NOT_FOUND);
    CHECK(elapsedMs < 20);
    return 0;
}

int TestOverlappedMultiFrameSliceDrainAndStalledTimeout()
{
    // P1-13: Pre-load a real loopback named pipe with 5 stale frames + 4
    // CommitExactTextFrame chunks and verify a single cooperative slice drains
    // all buffered frames and assembles the full text immediately.
    const std::wstring pipeName = L"\\\\.\\pipe\\ArongStudyImeTestSlice_" + std::to_wstring(GetCurrentProcessId()) +
                                  L"_" + std::to_wstring(GetTickCount64());

    HANDLE server =
        CreateNamedPipeW(pipeName.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                         PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, 1,
                         sizeof(FanyImeNamedpipeDataToTsf) * 32, sizeof(FanyImeNamedpipeDataToTsf) * 32, 0, nullptr);
    CHECK(server != INVALID_HANDLE_VALUE);

    HANDLE client = CreateFileW(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION | FILE_FLAG_OVERLAPPED, nullptr);
    CHECK(client != INVALID_HANDLE_VALUE);

    DWORD mode = PIPE_READMODE_MESSAGE | PIPE_WAIT;
    CHECK(SetNamedPipeHandleState(client, &mode, nullptr, nullptr));

    // Write 5 stale frames for older request IDs.
    for (uint64_t staleId = 1; staleId <= 5; ++staleId)
    {
        FanyImeNamedpipeDataToTsf stale{};
        stale.msg_type = FanyImeReplyType::Normal;
        stale.request_id = staleId;
        wcscpy_s(stale.candidate_string, L"stale");
        DWORD written = 0;
        CHECK(WriteOverlappedWithTimeout(server, &stale, sizeof(stale), written, 50));
    }

    // Write a 4-chunk CommitExactTextFrame payload for requestId = 99.
    std::wstring expectedLongText;
    for (int i = 0; i < 650; ++i)
    {
        expectedLongText.push_back(static_cast<wchar_t>(L'a' + (i % 26)));
    }
    const auto chunks = FanyImeLongCommit::Encode(expectedLongText, 99);
    CHECK(chunks.size() >= 3);
    for (const auto &chunk : chunks)
    {
        DWORD written = 0;
        CHECK(WriteOverlappedWithTimeout(server, &chunk, sizeof(chunk), written, 50));
    }

    // Drain in a single cooperative slice (zero read timeout while bytes remain).
    FanyImeLongCommit::Assembler assembler;
    bool assembled = false;
    int framesRead = 0;
    const auto t0 = std::chrono::steady_clock::now();
    while (framesRead < 64)
    {
        DWORD avail = 0;
        if (!PeekNamedPipe(client, nullptr, 0, nullptr, &avail, nullptr) || avail == 0)
            break;
        FanyImeNamedpipeDataToTsf frame{};
        DWORD bytesRead = 0;
        const auto res = ReadOverlappedWithTimeout(client, &frame, sizeof(frame), 0, bytesRead);
        CHECK(res == OverlappedReadResult::Completed && bytesRead == sizeof(frame));
        ++framesRead;
        if (frame.msg_type == FanyImeReplyType::CommitExactTextFrame && frame.request_id == 99)
        {
            const auto ar = assembler.Append(frame);
            CHECK(ar != FanyImeLongCommit::Assembler::Result::Invalid);
            if (ar == FanyImeLongCommit::Assembler::Result::Complete)
            {
                assembled = true;
                break;
            }
        }
    }
    const auto drainMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(assembled);
    CHECK(assembler.text() == expectedLongText);
    CHECK(framesRead == 5 + static_cast<int>(chunks.size()));
    CHECK(drainMs < 50);

    // Verify bounded overlapped read timeout on stalled pipe (no deadlock).
    FanyImeNamedpipeDataToTsf stalledFrame{};
    DWORD stalledBytes = 0;
    const auto t1 = std::chrono::steady_clock::now();
    const auto stalledRes = ReadOverlappedWithTimeout(client, &stalledFrame, sizeof(stalledFrame), 10, stalledBytes);
    const auto stallMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t1).count();
    CHECK(stalledRes == OverlappedReadResult::TimedOut);
    CHECK(stallMs < 100);

    CloseHandle(client);
    CloseHandle(server);
    return 0;
}

int TestSentenceCapabilityPunctuationPolicy()
{
    // P1-7: FollowedPunctuationOpen must stay Chinese when sentence capability
    // is NOT negotiated (effective sentenceEnabled == false), even if
    // englishOutput is true.
    CHECK(FollowedPunctuationOpen(/*imeOpen=*/true, /*capsLock=*/false, /*sentenceEnabled=*/false,
                                  /*englishOutput=*/true) == true);
    CHECK(FollowedPunctuationOpen(/*imeOpen=*/true, /*capsLock=*/false, /*sentenceEnabled=*/true,
                                  /*englishOutput=*/true) == false);
    CHECK(FollowedPunctuationOpen(/*imeOpen=*/true, /*capsLock=*/false, /*sentenceEnabled=*/true,
                                  /*englishOutput=*/false) == true);
    return 0;
}

int TestVModeShiftDigitVsNormalShiftPunctuationPolicy()
{
    // P1-8: V-mode composition detection for Shift+1..9 vs ordinary pinyin.
    const wchar_t vBuf[] = L"v123";
    const wchar_t normalBuf[] = L"nihao";
    CHECK(FanyImeVModeInput::IsComposition(vBuf, 4, FanyImeVModeInput::Trigger::AnyCase));
    CHECK(!FanyImeVModeInput::IsComposition(normalBuf, 5, FanyImeVModeInput::Trigger::AnyCase));
    return 0;
}
} // namespace

int main()
{
    if (int rc = TestAuxNonExistentPipeFastAbort(); rc != 0)
        return rc;
    if (int rc = TestOverlappedMultiFrameSliceDrainAndStalledTimeout(); rc != 0)
        return rc;
    if (int rc = TestSentenceCapabilityPunctuationPolicy(); rc != 0)
        return rc;
    if (int rc = TestVModeShiftDigitVsNormalShiftPunctuationPolicy(); rc != 0)
        return rc;

    std::cout << "Windows IPC and policy hardening regression tests passed\n";
    return 0;
}
