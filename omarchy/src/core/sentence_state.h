#pragma once

#include "core/cet_dictionary.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace arong_study {

enum class OutputMode {
    English,
    Chinese,
};

enum class TranslationPhase {
    Idle,
    Pending,
    Ready,
    Failed,
    TimedOut,
    Offline,
    Unconfigured,
};

struct SentenceAction {
    bool commit_now = false;
    std::string commit_text;
    bool request_translation = false;
    bool request_immediate = false;
    bool request_retry = false;
    std::string translation_source;
    bool cancel_translation = false;
    bool arm_watchdog = false;
    std::uint64_t watchdog_request_id = 0;
    bool cancel_watchdog = false;
    bool clear_composition = false;
    bool rejected = false;
    std::string restore_pinyin;
    std::string notice;
};

class SentenceState {
public:
    static constexpr std::size_t kMaxSentenceCodepoints = 80;
    static constexpr std::size_t kMaxTranslationBytes = 4096;
    static constexpr std::uint64_t kAutoCommitWaitMs = 5000;
    static constexpr std::size_t kMinAutoPreviewHanChars = 2;

    explicit SentenceState(bool sentence_mode = false, bool default_english_output = true);

    void SetSentenceModeEnabled(bool enabled);
    bool SentenceModeEnabled() const noexcept {
        return sentence_mode_enabled_;
    }

    void SetOutputMode(OutputMode mode);
    OutputMode GetOutputMode() const noexcept {
        return output_mode_;
    }
    bool IsEnglishOutput() const noexcept {
        return output_mode_ == OutputMode::English;
    }

    bool HasSentence() const noexcept {
        return !buffer_.empty();
    }
    const std::string &Buffer() const noexcept {
        return buffer_;
    }
    std::size_t CursorBytes() const noexcept {
        return cursor_bytes_;
    }
    std::string_view Prefix() const noexcept {
        return std::string_view(buffer_).substr(0, cursor_bytes_);
    }
    std::string_view Suffix() const noexcept {
        return std::string_view(buffer_).substr(cursor_bytes_);
    }
    bool IsCursorAtEnd() const noexcept {
        return cursor_bytes_ == buffer_.size();
    }
    std::size_t CodepointLength() const noexcept;

    TranslationPhase Phase() const noexcept {
        return phase_;
    }
    const std::string &Translation() const noexcept {
        return translation_text_;
    }
    const std::vector<CetEntry> &Vocabulary() const noexcept {
        return vocabulary_;
    }
    bool IsPendingAutoCommit() const noexcept {
        return pending_auto_commit_;
    }
    std::uint64_t Revision() const noexcept {
        return revision_;
    }

    SentenceAction SetCursorBytes(std::size_t byte_pos);
    SentenceAction MoveLeft();
    SentenceAction MoveRight();
    SentenceAction MoveLeftClause();
    SentenceAction MoveRightClause();
    SentenceAction MoveHome();
    SentenceAction MoveEnd();

    SentenceAction InsertAtCursor(std::string_view text, std::string_view original_pinyin = {});
    SentenceAction BackspaceAtCursor();
    SentenceAction DeleteAtCursor();
    SentenceAction BackspaceChunkUndo();

    SentenceAction AddSelection(std::string_view text, std::string_view original_pinyin = {});
    SentenceAction AppendPunctuation(std::string_view punctuation);
    SentenceAction BackspaceUndo();
    SentenceAction HandleEnter(bool api_usable);
    SentenceAction HandleCtrlEnter();
    SentenceAction ToggleShift();
    SentenceAction InvalidateTranslation(bool request_refresh = true);
    SentenceAction ResumeAutoPreview();
    SentenceAction CancelPending();
    SentenceAction DismissTranslation();
    SentenceAction Reset();

    SentenceAction OnTranslationResult(std::uint64_t revision, std::string_view source, TranslationPhase phase,
                                       std::string translation, std::vector<CetEntry> vocabulary);
    SentenceAction OnWatchdogTimeout(std::uint64_t request_id);

    std::string StatusLine(bool api_usable) const;
    std::string BarLabel(bool im_active) const;
    std::string TranslationStateString() const;

    static std::size_t CountUtf8Codepoints(std::string_view text) noexcept;
    static std::size_t CountHanCodepoints(std::string_view text) noexcept;
    static bool ContainsHan(std::string_view text) noexcept;
    static std::string NormalizeCacheKey(std::string_view text);
    static bool IsValidEnglishTranslation(std::string_view text) noexcept;

private:
    void ClearPendingFlags() noexcept;
    void ClearPreview() noexcept;
    void BumpRevision() noexcept;
    void RefreshAfterBufferEdit(SentenceAction &action);

    bool sentence_mode_enabled_ = false;
    OutputMode output_mode_ = OutputMode::English;
    std::string buffer_;
    std::size_t cursor_bytes_ = 0;
    struct Chunk {
        std::size_t start_bytes;
        std::size_t bytes;
        std::string original_pinyin;
    };
    std::vector<Chunk> chunks_;

    TranslationPhase phase_ = TranslationPhase::Idle;
    std::string translated_source_;
    std::string translation_text_;
    std::vector<CetEntry> vocabulary_;

    bool pending_auto_commit_ = false;
    std::uint64_t pending_request_id_ = 0;
    std::uint64_t next_request_id_ = 1;
    std::uint64_t revision_ = 0;
};

} // namespace arong_study
