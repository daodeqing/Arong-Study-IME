// Disposable check after installing the product on a Windows test machine.
// From the desired MSVC architecture's prompt:
// cl /nologo /EHsc /W4 registered-tsf-edit-probe.cpp ole32.lib uuid.lib user32.lib dwmapi.lib
// Exit 2 indicates an unavailable input desktop or Chinese TSF profile.
#include <Windows.h>
#include <dwmapi.h>
#include <msctf.h>
#include <ole2.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <cwchar>

using Microsoft::WRL::ComPtr;

namespace
{
constexpr LANGID kChinese = 0x0804;
constexpr CLSID kArong = {0x7b7c69a5, 0xa68d, 0x5cf5, {0xaa, 0x75, 0x7d, 0xcf, 0xc3, 0x8c, 0x9a, 0x4d}};
constexpr GUID kArongProfile = {0x30eb48a3, 0x0163, 0x5ab7, {0xbb, 0x67, 0x72, 0xe8, 0x77, 0x12, 0xca, 0xb3}};

void PumpFor(DWORD waitMs)
{
    const ULONGLONG until = GetTickCount64() + waitMs;
    do
    {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(10);
    } while (GetTickCount64() < until);
}

bool OnInputDesktop()
{
    const HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop)
    {
        std::printf("OpenInputDesktop error=%lu\n", GetLastError());
        return false;
    }
    wchar_t input[128]{};
    wchar_t current[128]{};
    const bool names =
        GetUserObjectInformationW(desktop, UOI_NAME, input, sizeof(input), nullptr) &&
        GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, current, sizeof(current), nullptr);
    CloseDesktop(desktop);
    std::printf("Desktop names available=%d, input=%ls, thread=%ls\n", names, input, current);
    return names && std::wcscmp(input, current) == 0;
}

bool SendKeys(HWND host, HWND edit, WORD key, bool control = false)
{
    if (GetForegroundWindow() != host || GetFocus() != edit)
        return false;
    if (control)
    {
        INPUT keys[4]{};
        for (auto &event : keys)
            event.type = INPUT_KEYBOARD;
        keys[0].ki.wVk = keys[3].ki.wVk = VK_CONTROL;
        keys[1].ki.wVk = keys[2].ki.wVk = key;
        keys[2].ki.dwFlags = keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
        return SendInput(4, keys, sizeof(INPUT)) == 4;
    }
    INPUT keys[2]{};
    keys[0].type = keys[1].type = INPUT_KEYBOARD;
    keys[0].ki.wVk = keys[1].ki.wVk = key;
    keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
    return SendInput(2, keys, sizeof(INPUT)) == 2;
}

void TraceEdit(HWND edit, const char *stage, wchar_t (&text)[96])
{
    const HWND candidate = FindWindowW(L"ArongStudyIme_windows", L"ArongStudyImecandwnd");
    DWORD cloak = 0;
    const bool cloakKnown =
        candidate && SUCCEEDED(DwmGetWindowAttribute(candidate, DWMWA_CLOAKED, &cloak, sizeof(cloak)));
    const bool shown = candidate && IsWindowVisible(candidate) && (!cloakKnown || !cloak);
    const int length = GetWindowTextW(edit, text, ARRAYSIZE(text));
    const bool loaded = GetModuleHandleW(L"ArongStudyImeTsf.dll") != nullptr;
    std::printf("%s Arong DLL loaded=%d candidate_window=%d shown=%d cloak_known=%d EDIT code units:", stage, loaded,
                candidate != nullptr, shown, cloakKnown);
    for (int index = 0; index < length; ++index)
        std::printf(" %04x", static_cast<unsigned>(text[index]));
    std::puts("");
}

int Run(HWND host, HWND edit, bool sentenceTranslation)
{
    SetForegroundWindow(host);
    SetFocus(edit);
    PumpFor(250);
    if (GetForegroundWindow() != host || GetFocus() != edit)
    {
        std::puts("Test EDIT could not take foreground keyboard focus.");
        return 2;
    }

    ComPtr<ITfInputProcessorProfiles> languages;
    HRESULT result = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(languages.GetAddressOf()));
    if (FAILED(result))
        return 1;
    ComPtr<ITfInputProcessorProfileMgr> profiles;
    if (FAILED(languages.As(&profiles)))
        return 1;
    LANGID current = 0;
    result = languages->GetCurrentLanguage(&current);
    if (FAILED(result) || current != kChinese)
        result = languages->ChangeCurrentLanguage(kChinese);
    PumpFor(250);
    languages->GetCurrentLanguage(&current);
    std::printf("ChangeCurrentLanguage result=0x%08lx active_language=%04x\n", static_cast<unsigned long>(result),
                static_cast<unsigned>(current));
    if (current != kChinese)
        return 2;

    result = profiles->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, kChinese, kArong, kArongProfile, nullptr,
                                       TF_IPPMF_FORPROCESS);
    std::printf("ActivateProfile result=0x%08lx\n", static_cast<unsigned long>(result));
    PumpFor(1000);
    TF_INPUTPROCESSORPROFILE active{};
    result = profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &active);
    if (result != S_OK || active.clsid != kArong || active.guidProfile != kArongProfile)
    {
        wchar_t clsid[48]{};
        StringFromGUID2(active.clsid, clsid, ARRAYSIZE(clsid));
        std::printf("Arong TSF profile not active: result=0x%08lx CLSID=%ls\n", static_cast<unsigned long>(result),
                    clsid);
        return 2;
    }

    constexpr WORD keys[] = {'N', 'I', 'H', 'A', 'O'};
    for (const WORD key : keys)
    {
        if (!SendKeys(host, edit, key))
        {
            std::puts("Lost keyboard focus or SendInput could not inject keystrokes.");
            return 2;
        }
        PumpFor(140);
    }
    wchar_t text[96]{};
    TraceEdit(edit, "before Space", text);
    if (!SendKeys(host, edit, VK_SPACE))
        return 2;
    if (sentenceTranslation)
    {
        PumpFor(450);
        TraceEdit(edit, "after Space before Ctrl+Enter", text);
        if (!SendKeys(host, edit, VK_RETURN, true))
            return 2;
    }
    PumpFor(2000);
    TraceEdit(edit, sentenceTranslation ? "after Ctrl+Enter" : "after Space", text);
    const bool loaded = GetModuleHandleW(L"ArongStudyImeTsf.dll") != nullptr;
    return loaded && std::wcscmp(text, L"\u4f60\u597d") == 0 ? 0 : 1;
}
} // namespace

int main(int argc, char **argv)
{
    const bool sentenceTranslation = argc == 2 && std::strcmp(argv[1], "--sentence-translation") == 0;
    if (!OnInputDesktop())
        return 2;
    const HRESULT result = OleInitialize(nullptr);
    if (FAILED(result))
        return 1;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const HWND host = CreateWindowExW(0, L"STATIC", L"Arong TSF EDIT probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 120, 120,
                                      510, 190, nullptr, nullptr, instance, nullptr);
    const HWND edit = host ? CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE, 12,
                                             12, 470, 120, host, nullptr, instance, nullptr)
                           : nullptr;
    const int status = edit ? Run(host, edit, sentenceTranslation) : 1;
    if (host)
        DestroyWindow(host);
    OleUninitialize();
    return status;
}
