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
        SentenceState st(false);
        const auto act = st.AddSelection("你好");
        EXPECT(act.commit_now);
        EXPECT(act.commit_text == "你好");
        EXPECT(!st.HasSentence());
    }

    // 2. Sentence mode accumulation, punctuation, Backspace chunk undo, Enter wait-and-auto-commit
    {
        SentenceState st(true);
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

    // 3. Edit / Watchdog cancels pending auto-commit without losing Chinese buffer
    {
        SentenceState st(true);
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
        SentenceState first(true);
        SentenceState second(true);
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

    // 4. Unified labels, direct Enter for pure non-Han buffers, and mixed Han+English translation
    {
        SentenceState st_cn(false);
        EXPECT(st_cn.BarLabel(true) == "中");
        EXPECT(st_cn.BarLabel(false) == "en");

        SentenceState st(true);
        EXPECT(st.BarLabel(true) == "EN译");
        EXPECT(st.BarLabel(false) == "en");

        // Pure non-Han residual buffer commits directly on Enter without requiring translation
        st.InsertAtCursor("git 123");
        const auto enter_plain = st.HandleEnter(true);
        EXPECT(enter_plain.commit_now);
        EXPECT(enter_plain.commit_text == "git 123");
        EXPECT(!st.HasSentence());

        // Mixed Han + English buffer translates via API on Enter and commits raw text on Ctrl+Enter
        st.InsertAtCursor("我在用git");
        EXPECT(st.Phase() == TranslationPhase::Pending);
        const auto ctrl_enter = st.HandleCtrlEnter();
        EXPECT(ctrl_enter.commit_now);
        EXPECT(ctrl_enter.commit_text == "我在用git");
    }

    // 5. Max sentence codepoint cap (80 Han chars)
    {
        SentenceState st(true);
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
        SentenceState st(true);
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

        SentenceState st(true);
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

    // 8. UTF-8 codepoint-aligned cursor navigation (ASCII + 3-byte Han + 4-byte CJK Ext-B & Emoji)
    {
        SentenceState st(true);
        // "A" (1) + "你" (3) + "𠀀" (4: F0 A0 80 80) + "😀" (4: F0 9F 98 80) + "好" (3) = 15 bytes, 5 codepoints
        const std::string mixed = "A你\xF0\xA0\x80\x80\xF0\x9F\x98\x80好";
        st.InsertAtCursor(mixed, "mixed");
        EXPECT(st.Buffer() == mixed);
        EXPECT(st.CodepointLength() == 5);
        EXPECT(st.CursorBytes() == 15);
        EXPECT(st.IsCursorAtEnd());
        EXPECT(st.Prefix() == mixed);
        EXPECT(st.Suffix().empty());

        st.MoveLeft();
        EXPECT(st.CursorBytes() == 12); // before "好"
        EXPECT(st.Suffix() == "好");

        st.MoveLeft();
        EXPECT(st.CursorBytes() == 8); // before "😀" (4 bytes)
        EXPECT(st.Suffix() == "\xF0\x9F\x98\x80好");

        st.MoveLeft();
        EXPECT(st.CursorBytes() == 4); // before "𠀀" (4 bytes)
        EXPECT(st.Prefix() == "A你");

        st.MoveLeft();
        EXPECT(st.CursorBytes() == 1); // before "你" (3 bytes)
        EXPECT(st.Prefix() == "A");

        st.MoveLeft();
        EXPECT(st.CursorBytes() == 0);
        st.MoveLeft(); // clamped at 0
        EXPECT(st.CursorBytes() == 0);

        st.MoveRight();
        EXPECT(st.CursorBytes() == 1);
        st.MoveRight();
        EXPECT(st.CursorBytes() == 4);
        st.MoveRight();
        EXPECT(st.CursorBytes() == 8);
        st.MoveEnd();
        EXPECT(st.CursorBytes() == 15);
        EXPECT(st.IsCursorAtEnd());
        st.MoveRight(); // clamped at end
        EXPECT(st.CursorBytes() == 15);
        st.MoveHome();
        EXPECT(st.CursorBytes() == 0);

        // SetCursorBytes clamps and snaps mid-codepoint offsets safely to codepoint start
        st.SetCursorBytes(2); // inside "你" (1..4) -> snaps to 1
        EXPECT(st.CursorBytes() == 1);
        st.SetCursorBytes(6); // inside "𠀀" (4..8) -> snaps to 4
        EXPECT(st.CursorBytes() == 4);
        st.SetCursorBytes(11); // inside "😀" (8..12) -> snaps to 8
        EXPECT(st.CursorBytes() == 8);
        st.SetCursorBytes(999); // past end -> clamps to 15
        EXPECT(st.CursorBytes() == 15);
    }

    // 9. Pure cursor movement causes 0 API calls, preserves Ready preview, and cancels pending_auto_commit_
    {
        SentenceState st(true);
        st.InsertAtCursor("今天天气真好", "jintiantianqizhenhao");
        const std::uint64_t rev = st.Revision();
        st.OnTranslationResult(rev, "今天天气真好", TranslationPhase::Ready, "The weather is great today.", {});
        EXPECT(st.Phase() == TranslationPhase::Ready);

        const auto ml = st.MoveLeft();
        EXPECT(!ml.request_translation && !ml.cancel_translation && !ml.cancel_watchdog);
        EXPECT(st.Revision() == rev);
        EXPECT(st.Phase() == TranslationPhase::Ready);
        EXPECT(st.Translation() == "The weather is great today.");

        const auto mr = st.MoveRight();
        const auto mh = st.MoveHome();
        const auto me = st.MoveEnd();
        const auto sc = st.SetCursorBytes(6);
        EXPECT(!mr.request_translation && !mh.request_translation && !me.request_translation &&
               !sc.request_translation);
        EXPECT(st.Revision() == rev);
        EXPECT(st.Phase() == TranslationPhase::Ready);

        // Arm pending_auto_commit_ via Enter while Pending, then move cursor -> cancels watchdog without bumping rev
        st.DismissTranslation();
        const auto enter = st.HandleEnter(true);
        EXPECT(enter.arm_watchdog);
        EXPECT(st.IsPendingAutoCommit());
        const std::uint64_t pending_rev = st.Revision();
        const auto move_cancel = st.MoveLeft();
        EXPECT(move_cancel.cancel_watchdog);
        EXPECT(!move_cancel.request_translation);
        EXPECT(!st.IsPendingAutoCommit());
        EXPECT(st.Revision() == pending_rev);
    }

    // 10. Mid-sentence InsertAtCursor, uniform 1-char BackspaceAtCursor, DeleteAtCursor, and Ctrl+Backspace chunk undo
    {
        SentenceState st(true);
        st.InsertAtCursor("今天", "jintian");
        st.InsertAtCursor("天气", "tianqi");
        EXPECT(st.Buffer() == "今天天气");
        EXPECT(st.CursorBytes() == 12);

        // Move between "今" and "天" (offset 3), insert "明天" preserving suffix "天天气"
        st.SetCursorBytes(3);
        const auto ins = st.InsertAtCursor("明天", "mingtian");
        EXPECT(!ins.rejected);
        EXPECT(ins.request_translation);
        EXPECT(st.Buffer() == "今明天天天气");
        EXPECT(st.CursorBytes() == 9);
        EXPECT(st.Prefix() == "今明天");
        EXPECT(st.Suffix() == "天天气");

        // Mid-sentence BackspaceAtCursor deletes 1 UTF-8 char before cursor ("天" at 6..9)
        const auto bs_mid = st.BackspaceAtCursor();
        EXPECT(bs_mid.restore_pinyin.empty());
        EXPECT(st.Buffer() == "今明天天气");
        EXPECT(st.CursorBytes() == 6);
        EXPECT(st.Prefix() == "今明");
        EXPECT(st.Suffix() == "天天气");

        // Mid-sentence DeleteAtCursor deletes 1 UTF-8 char after cursor ("天" at 6..9)
        const auto del_mid = st.DeleteAtCursor();
        EXPECT(st.Buffer() == "今明天气");
        EXPECT(st.CursorBytes() == 6);
        EXPECT(st.Prefix() == "今明");
        EXPECT(st.Suffix() == "天气");

        // Mid-sentence BackspaceChunkUndo falls back cleanly to 1-char delete
        const auto ctrl_bs_mid = st.BackspaceChunkUndo();
        EXPECT(ctrl_bs_mid.restore_pinyin.empty());
        EXPECT(st.Buffer() == "今天气");
        EXPECT(st.CursorBytes() == 3);

        // Mid-sentence AppendPunctuation inserts at cursor_bytes_
        const auto punc_mid = st.AppendPunctuation("，");
        EXPECT(!punc_mid.rejected);
        EXPECT(st.Buffer() == "今，天气");
        EXPECT(st.CursorBytes() == 6);

        // At tail: uniform 1-char BackspaceAtCursor deletes 1 char ("气"), not the whole chunk
        st.MoveEnd();
        const auto bs_tail = st.BackspaceAtCursor();
        EXPECT(bs_tail.restore_pinyin.empty());
        EXPECT(st.Buffer() == "今，天");
        EXPECT(st.CursorBytes() == 9);

        // Ctrl+Backspace (BackspaceChunkUndo) after partial 1-char edit at tail falls back cleanly to 1-char delete
        const auto cbs1 = st.BackspaceChunkUndo();
        EXPECT(cbs1.restore_pinyin.empty());
        EXPECT(st.Buffer() == "今，");

        // Now tail matches the intact punctuation chunk "，", so BackspaceChunkUndo pops it
        const auto cbs2 = st.BackspaceChunkUndo();
        EXPECT(cbs2.restore_pinyin.empty());
        EXPECT(st.Buffer() == "今");

        // Inserting a fresh chunk at tail and pressing Ctrl+Backspace restores its original_pinyin
        st.InsertAtCursor("世界", "shijie");
        EXPECT(st.Buffer() == "今世界");
        const auto cbs3 = st.BackspaceChunkUndo();
        EXPECT(cbs3.restore_pinyin == "shijie");
        EXPECT(st.Buffer() == "今");
        EXPECT(st.CursorBytes() == 3);

        // DeleteAtCursor at end is a safe no-op; BackspaceAtCursor at 0 is a safe no-op
        const std::uint64_t rev_noop = st.Revision();
        EXPECT(!st.DeleteAtCursor().request_translation);
        EXPECT(st.Revision() == rev_noop);
        st.MoveHome();
        EXPECT(!st.BackspaceAtCursor().request_translation);
        EXPECT(st.Revision() == rev_noop);

        // DeleteAtCursor deletes 4-byte emoji cleanly
        st.InsertAtCursor("\xF0\x9F\x98\x80");
        st.MoveHome();
        st.DeleteAtCursor();
        EXPECT(st.Buffer() == "今");
        EXPECT(st.CursorBytes() == 0);

        // Reset restores cursor_bytes_ to 0
        st.MoveEnd();
        st.Reset();
        EXPECT(st.CursorBytes() == 0);
        EXPECT(!st.HasSentence());

        // Mid-sentence InsertAtCursor enforces kMaxSentenceCodepoints = 80 before mutating
        std::string eighty;
        for (int i = 0; i < 80; ++i) {
            eighty += "中";
        }
        EXPECT(!st.InsertAtCursor(eighty).rejected);
        st.SetCursorBytes(30);
        const auto rej = st.InsertAtCursor("文");
        EXPECT(rej.rejected);
        EXPECT(st.CodepointLength() == 80);
        EXPECT(st.CursorBytes() == 30);
    }

    // 11. Clause navigation (Ctrl+Left / Ctrl+Right) across Chinese & ASCII punctuation
    {
        SentenceState st(true);
        st.InsertAtCursor("今天天气，真好！hello");
        const std::uint64_t rev = st.Revision();

        st.MoveLeftClause();
        EXPECT(st.Suffix() == "hello");
        st.MoveLeftClause();
        EXPECT(st.Suffix() == "真好！hello");
        st.MoveLeftClause();
        EXPECT(st.CursorBytes() == 0);

        st.MoveRightClause();
        EXPECT(st.Prefix() == "今天天气，");
        st.MoveRightClause();
        EXPECT(st.Prefix() == "今天天气，真好！");
        st.MoveRightClause();
        EXPECT(st.IsCursorAtEnd());
        EXPECT(st.Revision() == rev);
    }

    if (g_failures != 0) {
        return EXIT_FAILURE;
    }
    std::cout << "test_sentence_state passed\n";
    return EXIT_SUCCESS;
}
