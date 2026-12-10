#include "global/globals.h"
#include "global/sentence_caret_buffer.h"
#include "tests/includes/test_framework.h"

#include <string>

TEST_CASE(sentence_caret_buffer_utf8_boundaries_and_utf16_surrogate_offsets)
{
    // "A" (1B, 1 UTF-16) + "你" (3B, 1 UTF-16) + "😀" (4B U+1F600, 2 UTF-16) + "B" (1B, 1 UTF-16)
    const std::string mixed = "A\xE4\xBD\xA0\xF0\x9F\x98\x80"
                              "B";
    REQUIRE_EQ(mixed.size(), std::size_t{9});
    REQUIRE_EQ(FanyIme::Utf8CodepointCount(mixed), std::size_t{4});
    REQUIRE_EQ(FanyIme::Utf8TotalUtf16Units(mixed), std::size_t{5});

    REQUIRE_EQ(FanyIme::AlignUtf8Boundary(mixed, 0), std::size_t{0});
    REQUIRE_EQ(FanyIme::AlignUtf8Boundary(mixed, 1), std::size_t{1});
    REQUIRE_EQ(FanyIme::AlignUtf8Boundary(mixed, 2), std::size_t{1}); // middle of "你"
    REQUIRE_EQ(FanyIme::AlignUtf8Boundary(mixed, 3), std::size_t{1});
    REQUIRE_EQ(FanyIme::AlignUtf8Boundary(mixed, 4), std::size_t{4});
    REQUIRE_EQ(FanyIme::AlignUtf8Boundary(mixed, 6), std::size_t{4}); // middle of "😀"
    REQUIRE_EQ(FanyIme::AlignUtf8Boundary(mixed, 8), std::size_t{8});
    REQUIRE_EQ(FanyIme::AlignUtf8Boundary(mixed, 9), std::size_t{9});
    REQUIRE_EQ(FanyIme::AlignUtf8Boundary(mixed, 99), std::size_t{9});

    REQUIRE_EQ(FanyIme::Utf8BytesToUtf16Units(mixed, 0), std::size_t{0});
    REQUIRE_EQ(FanyIme::Utf8BytesToUtf16Units(mixed, 1), std::size_t{1});
    REQUIRE_EQ(FanyIme::Utf8BytesToUtf16Units(mixed, 4), std::size_t{2});
    REQUIRE_EQ(FanyIme::Utf8BytesToUtf16Units(mixed, 8), std::size_t{4});
    REQUIRE_EQ(FanyIme::Utf8BytesToUtf16Units(mixed, 9), std::size_t{5});
}

TEST_CASE(sentence_caret_buffer_navigation_and_mid_sentence_editing)
{
    FanyIme::SentenceCaretBuffer buffer;
    buffer.InsertAtCursor("\xE4\xBD\xA0\xE5\xA5\xBD", "nihao");  // 你好
    buffer.InsertAtCursor("\xE4\xB8\x96\xE7\x95\x8C", "shijie"); // 世界
    REQUIRE_EQ(buffer.Word(), std::string("\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C"));
    REQUIRE(buffer.IsCursorAtEnd());
    REQUIRE_EQ(buffer.CursorUtf16Offset(), std::size_t{4});

    REQUIRE(buffer.MoveLeft());
    REQUIRE(!buffer.IsCursorAtEnd());
    REQUIRE_EQ(buffer.Prefix(), std::string_view("\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96"));
    REQUIRE_EQ(buffer.Suffix(), std::string_view("\xE7\x95\x8C"));
    REQUIRE_EQ(buffer.CursorUtf16Offset(), std::size_t{3});

    REQUIRE(buffer.MoveLeft());
    REQUIRE_EQ(buffer.Prefix(), std::string_view("\xE4\xBD\xA0\xE5\xA5\xBD"));
    REQUIRE_EQ(buffer.Suffix(), std::string_view("\xE4\xB8\x96\xE7\x95\x8C"));
    REQUIRE_EQ(buffer.CursorUtf16Offset(), std::size_t{2});

    // Mid-sentence insert preserves suffix and advances cursor past inserted text.
    buffer.InsertAtCursor("\xF0\x9F\x98\x80", ""); // 😀
    REQUIRE_EQ(buffer.Prefix(), std::string_view("\xE4\xBD\xA0\xE5\xA5\xBD\xF0\x9F\x98\x80"));
    REQUIRE_EQ(buffer.Suffix(), std::string_view("\xE4\xB8\x96\xE7\x95\x8C"));
    REQUIRE_EQ(buffer.CursorUtf16Offset(), std::size_t{4}); // 你(1)+好(1)+😀(2)
    REQUIRE_EQ(buffer.TotalUtf16Units(), std::size_t{6});

    // DeleteAtCursor removes 1 UTF-8 codepoint immediately after cursor ("世").
    REQUIRE(buffer.DeleteAtCursor());
    REQUIRE_EQ(buffer.Suffix(), std::string_view("\xE7\x95\x8C"));

    // BackspaceAtCursor removes 1 UTF-8 codepoint immediately before cursor ("😀").
    REQUIRE(buffer.BackspaceAtCursor());
    REQUIRE_EQ(buffer.Prefix(), std::string_view("\xE4\xBD\xA0\xE5\xA5\xBD"));
    REQUIRE_EQ(buffer.CursorUtf16Offset(), std::size_t{2});

    REQUIRE(buffer.MoveHome());
    REQUIRE(!buffer.MoveHome());
    REQUIRE_EQ(buffer.CursorBytes(), std::size_t{0});
    REQUIRE(!buffer.BackspaceAtCursor());

    REQUIRE(buffer.MoveEnd());
    REQUIRE(!buffer.MoveEnd());
    REQUIRE(buffer.IsCursorAtEnd());
    REQUIRE(!buffer.DeleteAtCursor());
}

TEST_CASE(sentence_caret_buffer_option_a_backspace_and_ctrl_backspace_undo)
{
    FanyIme::SentenceCaretBuffer buffer;
    buffer.InsertAtCursor("\xE6\x88\x91", "wo");                 // 我
    buffer.InsertAtCursor("\xE5\x96\x9C\xE6\xAC\xA2", "xihuan"); // 喜欢

    // Option A: plain Backspace at tail deletes 1 char ("欢"), leaving "我喜".
    REQUIRE(buffer.BackspaceAtCursor());
    REQUIRE_EQ(buffer.Word(), std::string("\xE6\x88\x91\xE5\x96\x9C"));
    REQUIRE(buffer.IsCursorAtEnd());

    // Partial chunk ("喜") has no restorable pinyin -> Ctrl+Backspace falls back to 1-char delete.
    std::string restored;
    REQUIRE(buffer.CtrlBackspace(restored));
    REQUIRE(restored.empty());
    REQUIRE_EQ(buffer.Word(), std::string("\xE6\x88\x91"));

    // Intact earlier chunk ("我") is still undoable with Ctrl+Backspace restoring "wo".
    REQUIRE(buffer.CtrlBackspace(restored));
    REQUIRE_EQ(restored, std::string("wo"));
    REQUIRE(buffer.Empty());
}

TEST_CASE(creating_word_state_tracks_cursor_and_preserves_legacy_at_end_assignments)
{
    GlobalIme::CreatingWordState cw;
    cw.word = "\xE4\xBD\xA0\xE5\xA5\xBD"; // 你好 (legacy direct assignment)
    cw.active = true;
    REQUIRE(cw.is_cursor_at_end());
    REQUIRE_EQ(cw.cursor_utf16_offset(), std::size_t{2});

    REQUIRE(cw.move_left());
    REQUIRE(!cw.is_cursor_at_end());
    REQUIRE_EQ(cw.prefix(), std::string_view("\xE4\xBD\xA0"));
    REQUIRE_EQ(cw.suffix(), std::string_view("\xE5\xA5\xBD"));
    REQUIRE_EQ(cw.cursor_utf16_offset(), std::size_t{1});

    cw.insert_at_cursor("\xE4\xBB\xAC");                                      // 们
    REQUIRE_EQ(cw.word, std::string("\xE4\xBD\xA0\xE4\xBB\xAC\xE5\xA5\xBD")); // 你们好
    REQUIRE_EQ(cw.cursor_utf16_offset(), std::size_t{2});

    REQUIRE(cw.delete_at_cursor()); // deletes 好
    REQUIRE_EQ(cw.word, std::string("\xE4\xBD\xA0\xE4\xBB\xAC"));
    REQUIRE(cw.is_cursor_at_end());

    REQUIRE(cw.backspace_at_cursor()); // deletes 们
    REQUIRE_EQ(cw.word, std::string("\xE4\xBD\xA0"));
    REQUIRE(cw.backspace_at_cursor()); // deletes 你 -> clears
    REQUIRE(cw.word.empty());
    REQUIRE(!cw.active);
}

TEST_CASE(composition_state_tail_backspace_preserves_intact_earlier_snapshot_pinyin)
{
    GlobalIme::CompositionState state;

    // Select "我" ("wo"), then "喜欢" ("xihuan").
    state.push_selection_snapshot("wo");
    state.creating_word.insert_at_cursor("\xE6\x88\x91"); // 我
    state.push_selection_snapshot("xihuan");
    state.creating_word.insert_at_cursor("\xE5\x96\x9C\xE6\xAC\xA2"); // 喜欢
    REQUIRE_EQ(state.selection_history.size(), std::size_t{2});

    // Single-codepoint Backspace deletes "欢", trimming "喜欢" -> clears its stale pinyin.
    REQUIRE(state.creating_word.backspace_at_cursor());
    state.sync_selection_history_after_tail_backspace();
    REQUIRE_EQ(state.creating_word.word, std::string("\xE6\x88\x91\xE5\x96\x9C"));
    REQUIRE_EQ(state.selection_history.size(), std::size_t{2});
    REQUIRE(state.selection_history.back().consumed_raw_input_with_cases.empty());

    // Second Backspace deletes "喜", popping the "喜欢" snapshot and exposing intact "我" ("wo").
    REQUIRE(state.creating_word.backspace_at_cursor());
    state.sync_selection_history_after_tail_backspace();
    REQUIRE_EQ(state.creating_word.word, std::string("\xE6\x88\x91"));
    REQUIRE_EQ(state.selection_history.size(), std::size_t{1});
    REQUIRE_EQ(state.selection_history.back().consumed_raw_input_with_cases, std::string("wo"));

    // Ctrl+Backspace restores "wo" into raw input and clears "我".
    REQUIRE(state.restore_last_selection());
    REQUIRE_EQ(state.raw_input_with_cases, std::string("wo"));
    REQUIRE(state.creating_word.word.empty());
}
