#include "core/sentence_state.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

int g_failures = 0;

void Expect(bool cond, const char *expr, int line) {
    if (!cond) {
        std::cerr << "FAIL at line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define EXPECT(expr) Expect(static_cast<bool>(expr), #expr, __LINE__)

} // namespace

int main() {
    using namespace arong_study;

    // 1. Plain pinyin mode (sentence translation disabled): Space commits immediately
    {
        SentenceState st(false, true);
        const auto act = st.AddSelection("你好");
        EXPECT(act.commit_now);
        EXPECT(act.commit_text == "你好");
        EXPECT(!st.HasSentence());
    }

    // 2. Sentence mode accumulation, punctuation, Backspace chunk undo, Enter wait-and-auto-commit
    {
        SentenceState st(true, true);
        EXPECT(st.BarLabel(true) == "EN译");

        const auto a1 = st.AddSelection("今天");
        EXPECT(!a1.commit_now);
        EXPECT(a1.request_translation);
        EXPECT(!a1.request_immediate);
        EXPECT(a1.translation_source == "今天");
        EXPECT(st.Buffer() == "今天");

        const auto a2 = st.AddSelection("天气真好");
        EXPECT(a2.request_translation);
        EXPECT(st.Buffer() == "今天天气真好");

        const auto a3 = st.AppendPunctuation("。");
        EXPECT(a3.request_translation);
        EXPECT(st.Buffer() == "今天天气真好。");

        // Backspace undoes punctuation first, then chunk
        const auto u1 = st.BackspaceUndo();
        EXPECT(st.Buffer() == "今天天气真好");
        EXPECT(u1.request_translation);

        // Press Enter while translation is still pending -> arms auto-commit + immediate flush + watchdog
        const auto enter_act = st.HandleEnter(true);
        EXPECT(!enter_act.commit_now);
        EXPECT(enter_act.request_translation);
        EXPECT(enter_act.request_immediate);
        EXPECT(enter_act.arm_watchdog);
        EXPECT(st.IsPendingAutoCommit());
        EXPECT(st.BarLabel(true) == "译…");

        const std::uint64_t rev = st.Revision();
        // Stale revision must be ignored completely!
        const auto stale = st.OnTranslationResult(rev - 1, "今天天气真好", TranslationPhase::Ready, "Stale text", {});
        EXPECT(!stale.commit_now);
        EXPECT(st.IsPendingAutoCommit());

        // Matching revision delivers auto-commit!
        const auto ready = st.OnTranslationResult(rev, "今天天气真好", TranslationPhase::Ready,
                                                  "The weather is really nice today.", {});
        EXPECT(ready.commit_now);
        EXPECT(ready.commit_text == "The weather is really nice today.");
        EXPECT(ready.cancel_watchdog);
        EXPECT(ready.clear_composition);
        EXPECT(!st.HasSentence());
        EXPECT(!st.IsPendingAutoCommit());
    }

    // 3. Edit / Shift / Watchdog cancels pending auto-commit without losing Chinese buffer
    {
        SentenceState st(true, true);
        st.AddSelection("测试");
        const auto e1 = st.HandleEnter(true);
        EXPECT(e1.arm_watchdog);
        EXPECT(st.IsPendingAutoCommit());

        // Watchdog expires -> keeps Chinese buffer intact
        const auto to = st.OnWatchdogTimeout(e1.watchdog_request_id);
        EXPECT(!to.commit_now);
        EXPECT(to.cancel_translation);
        EXPECT(!st.IsPendingAutoCommit());
        EXPECT(st.Phase() == TranslationPhase::TimedOut);
        EXPECT(st.Buffer() == "测试");

        // Ctrl+Enter commits Chinese immediately
        const auto ce = st.HandleCtrlEnter();
        EXPECT(ce.commit_now);
        EXPECT(ce.commit_text == "测试");
        EXPECT(!st.HasSentence());
    }

    // Two input contexts sharing a worker must never share a revision.
    {
        SentenceState first(true, true);
        SentenceState second(true, true);
        first.AddSelection("你好", "nihao");
        second.AddSelection("你好", "nihao");
        const auto old_revision = first.Revision();
        EXPECT(old_revision != second.Revision());
        first.HandleEnter(true);
        const auto escape = first.DismissTranslation();
        EXPECT(escape.cancel_translation);
        EXPECT(escape.cancel_watchdog);
        EXPECT(first.Buffer() == "你好");
        EXPECT(!first.OnTranslationResult(old_revision, "你好", TranslationPhase::Ready, "Hello.", {}).commit_now);
        EXPECT(first.Translation().empty());
        const auto undo = first.BackspaceUndo();
        EXPECT(undo.restore_pinyin == "nihao");
        EXPECT(first.Buffer().empty());

        second.HandleEnter(true);
        const auto offline = second.OnTranslationResult(second.Revision(), "你好", TranslationPhase::Offline, {}, {});
        EXPECT(offline.cancel_watchdog);
        EXPECT(!offline.commit_now);
        EXPECT(second.Buffer() == "你好");
        EXPECT(second.TranslationStateString() == "offline");
        EXPECT(second.HandleEnter(true).request_retry);
    }

    // 4. Shift toggles output mode while preserving Chinese buffer
    {
        SentenceState st(true, true);
        st.AddSelection("你好");
        EXPECT(st.IsEnglishOutput());
        const auto sh = st.ToggleShift();
        EXPECT(!st.IsEnglishOutput());
        EXPECT(st.BarLabel(true) == "cn");
        (void)sh;

        // Enter in CN output mode commits Chinese directly
        const auto enter_cn = st.HandleEnter(true);
        EXPECT(enter_cn.commit_now);
        EXPECT(enter_cn.commit_text == "你好");
    }

    // 5. Max sentence codepoint cap (80 Han chars)
    {
        SentenceState st(true, true);
        std::string chunk;
        for (int i = 0; i < 40; ++i) {
            chunk += "中";
        }
        EXPECT(st.AddSelection(chunk).notice.empty());
        EXPECT(!st.AddSelection(chunk).rejected);
        EXPECT(st.CodepointLength() == 80);
        const auto overflow = st.AddSelection("文");
        EXPECT(overflow.rejected);
        EXPECT(!overflow.notice.empty());
        EXPECT(st.CodepointLength() == 80);
    }

    // 5b. InvalidateTranslation bumps revision, clears stale preview, and re-requests
    {
        SentenceState st(true, true);
        st.AddSelection("测试句子");
        const std::uint64_t rev1 = st.Revision();
        st.OnTranslationResult(rev1, "测试句子", TranslationPhase::Ready, "Test sentence.", {});
        EXPECT(st.Phase() == TranslationPhase::Ready);
        EXPECT(st.Translation() == "Test sentence.");

        const auto inv = st.InvalidateTranslation();
        EXPECT(st.Revision() > rev1);
        EXPECT(st.Phase() == TranslationPhase::Pending);
        EXPECT(st.Translation().empty());
        EXPECT(inv.request_translation);
        EXPECT(inv.request_retry);
        EXPECT(inv.translation_source == "测试句子");

        // Stale pre-invalidation result is ignored
        const auto stale = st.OnTranslationResult(rev1, "测试句子", TranslationPhase::Ready, "Old preset.", {});
        EXPECT(!stale.commit_now);
        EXPECT(st.Phase() == TranslationPhase::Pending);

        // Background/unfocused invalidation transitions cleanly to Idle without requesting a job
        const auto bg = st.InvalidateTranslation(false);
        EXPECT(st.Phase() == TranslationPhase::Idle);
        EXPECT(!bg.request_translation);
        EXPECT(!bg.cancel_translation);
    }

    // 6. UTF-8 Han & English validation
    EXPECT(SentenceState::ContainsHan("今天"));
    EXPECT(!SentenceState::ContainsHan("Hello world!"));
    EXPECT(SentenceState::IsValidEnglishTranslation("Hello, world!"));
    EXPECT(!SentenceState::IsValidEnglishTranslation("Hello 世界"));
    EXPECT(!SentenceState::IsValidEnglishTranslation("123456"));

    // 7. Normalized cache keys, Han char counts, 2-Han auto-preview gate & single-char Enter flush
    {
        EXPECT(SentenceState::CountHanCodepoints("") == 0);
        EXPECT(SentenceState::CountHanCodepoints("你API") == 1);
        EXPECT(SentenceState::CountHanCodepoints("你好。") == 2);
        EXPECT(SentenceState::NormalizeCacheKey("  今天天气真好。 ") == "今天天气真好");
        EXPECT(SentenceState::NormalizeCacheKey("\xE3\x80\x80今天天气真好 .\xE3\x80\x82") == "今天天气真好");
        EXPECT(SentenceState::NormalizeCacheKey("今天天气真好？") == "今天天气真好？");

        SentenceState st(true, true);
        const auto single = st.AddSelection("你");
        EXPECT(!single.commit_now);
        EXPECT(!single.request_translation);
        EXPECT(single.cancel_translation);
        EXPECT(st.Phase() == TranslationPhase::Idle);
        EXPECT(st.StatusLine(true).find("满 2 字") != std::string::npos);

        // Selecting 2nd Han char wakes background auto-preview
        const auto two = st.AddSelection("好");
        EXPECT(two.request_translation);
        EXPECT(!two.request_immediate);
        EXPECT(st.Phase() == TranslationPhase::Pending);

        // Undoing back to 1 Han char cancels background auto-preview cleanly
        const auto back = st.BackspaceUndo();
        EXPECT(back.cancel_translation);
        EXPECT(!back.request_translation);
        EXPECT(st.Phase() == TranslationPhase::Idle);

        // Explicit Enter bypasses 2-Han gate and flushes single-char translation immediately
        const auto enter_one = st.HandleEnter(true);
        EXPECT(enter_one.request_translation);
        EXPECT(enter_one.request_immediate);
        EXPECT(enter_one.arm_watchdog);

        // Offline status line contract
        const auto off = st.OnTranslationResult(st.Revision(), "你", TranslationPhase::Offline, {}, {});
        EXPECT(off.cancel_watchdog);
        EXPECT(st.StatusLine(true).find("离线") != std::string::npos);

        // ResumeAutoPreview transitions Idle -> Pending only when >= 2 Han chars and English output
        st.Reset();
        st.AddSelection("今天天气");
        EXPECT(st.Phase() == TranslationPhase::Pending);
        st.DismissTranslation();
        EXPECT(st.Phase() == TranslationPhase::Idle);
        const auto resumed = st.ResumeAutoPreview();
        EXPECT(resumed.request_translation);
        EXPECT(!resumed.request_immediate);
        EXPECT(!resumed.request_retry);
        EXPECT(resumed.translation_source == "今天天气");
        EXPECT(st.Phase() == TranslationPhase::Pending);
    }

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_sentence_state passed\n";
    return EXIT_SUCCESS;
}
