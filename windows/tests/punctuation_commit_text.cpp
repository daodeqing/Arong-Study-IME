#include "Key/PunctuationCommitText.h"

#include <string>

int main()
{
    // Do not use assert: Release builds must execute these checks too.

    // #747: selecting 你 out of nihao leaves hao in the composition, and the
    // highlighted candidate only answers for hao. The selected prefix has to
    // ride along with the punctuation or it is dropped with the range.
    if (BuildPunctuationCommitText(L"你", L"好，") != L"你好，")
    {
        return 1;
    }
    // Remaining raw emptied but the created word still alive: pure punctuation.
    if (BuildPunctuationCommitText(L"你", L"，") != L"你，")
    {
        return 2;
    }
    // Numpad '.' keeps its ASCII form but still carries the selection.
    if (BuildPunctuationCommitText(L"你", L".") != L"你.")
    {
        return 3;
    }
    // Nothing was selected: this must return the same bytes it was handed, so
    // every ordinary punctuation commit keeps behaving exactly as before.
    if (BuildPunctuationCommitText(L"", L"。") != L"。")
    {
        return 4;
    }
    if (BuildPunctuationCommitText(L"", L"") != L"")
    {
        return 5;
    }
    // The prefix goes in front and never replaces the punctuation: the last
    // character is still what the punctuation key resolved to, which is what
    // the paired-punctuation and reversible-space decisions read.
    const std::wstring quoted = BuildPunctuationCommitText(L"北京", L"“");
    if (quoted != L"北京“" || quoted.back() != L'“' || quoted.size() != std::wstring(L"北京").size() + 1)
    {
        return 6;
    }
    // A selection with no punctuation text still commits the selection.
    if (BuildPunctuationCommitText(L"你好", L"") != L"你好")
    {
        return 7;
    }

    // P1-10: Highlighted-candidate punctuation commit must respect English
    // punctuation mode and keep VK_DECIMAL / VK_DIVIDE / '-' / '+' and
    // empty-resolution fallbacks unified across KeyHandler and WindowProc.
    int smartCalls = 0;
    const auto chineseResolver = [&smartCalls](wchar_t wch) {
        return [&smartCalls, wch]() -> std::wstring {
            ++smartCalls;
            if (wch == L',')
                return L"，";
            if (wch == L'!')
                return L"！";
            return L"";
        };
    };

    // English punctuation mode: append raw ASCII punctuation without invoking smart Chinese resolver.
    if (BuildHighlightedCandidatePunctuationCommit(L"你好", 0xBC /*VK_OEM_COMMA*/, L',', false,
                                                   chineseResolver(L',')) != L"你好," ||
        smartCalls != 0)
    {
        return 8;
    }
    if (BuildHighlightedCandidatePunctuationCommit(L"你好", '1', L'!', false, chineseResolver(L'!')) != L"你好!" ||
        smartCalls != 0)
    {
        return 9;
    }
    // Chinese punctuation mode: '-', '+', VK_DECIMAL, VK_DIVIDE emit raw ASCII fallback.
    if (BuildHighlightedCandidatePunctuationCommit(L"你好", 0xBD /*VK_OEM_MINUS*/, L'-', true, chineseResolver(L'-')) !=
            L"你好-" ||
        smartCalls != 0)
    {
        return 10;
    }
    if (BuildHighlightedCandidatePunctuationCommit(L"你好", 0xBB /*VK_OEM_PLUS*/, L'+', true, chineseResolver(L'+')) !=
            L"你好+" ||
        smartCalls != 0)
    {
        return 11;
    }
    if (BuildHighlightedCandidatePunctuationCommit(L"你好", 0x6E /*VK_DECIMAL*/, L',', true, chineseResolver(L',')) !=
            L"你好." ||
        smartCalls != 0)
    {
        return 12;
    }
    if (BuildHighlightedCandidatePunctuationCommit(L"你好", 0x6F /*VK_DIVIDE*/, L'/', true, chineseResolver(L'/')) !=
            L"你好/" ||
        smartCalls != 0)
    {
        return 13;
    }
    // Chinese punctuation mode: normal punctuation resolves to Chinese form.
    if (BuildHighlightedCandidatePunctuationCommit(L"你好", 0xBC, L',', true, chineseResolver(L',')) != L"你好，" ||
        smartCalls != 1)
    {
        return 14;
    }
    // Chinese punctuation mode: unmapped punctuation falls back to raw wch instead of dropping it.
    if (BuildHighlightedCandidatePunctuationCommit(L"你好", 0xBF, L'/', true, chineseResolver(L'/')) != L"你好/" ||
        smartCalls != 2)
    {
        return 15;
    }

    return 0;
}
