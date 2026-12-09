#include "core/sentence_state.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <utility>

namespace arong_study {
namespace {

bool DecodeUtf8Codepoint(std::string_view text, std::size_t &index, std::uint32_t &codepoint) noexcept {
    if (index >= text.size()) {
        return false;
    }
    const unsigned char b0 = static_cast<unsigned char>(text[index]);
    if ((b0 & 0x80U) == 0U) {
        codepoint = b0;
        ++index;
        return true;
    }
    if ((b0 & 0xE0U) == 0xC0U && index + 1 < text.size()) {
        const unsigned char b1 = static_cast<unsigned char>(text[index + 1]);
        if ((b1 & 0xC0U) == 0x80U) {
            codepoint = ((b0 & 0x1FU) << 6U) | (b1 & 0x3FU);
            index += 2;
            return true;
        }
    }
    if ((b0 & 0xF0U) == 0xE0U && index + 2 < text.size()) {
        const unsigned char b1 = static_cast<unsigned char>(text[index + 1]);
        const unsigned char b2 = static_cast<unsigned char>(text[index + 2]);
        if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U) {
            codepoint = ((b0 & 0x0FU) << 12U) | ((b1 & 0x3FU) << 6U) | (b2 & 0x3FU);
            index += 3;
            return true;
        }
    }
    if ((b0 & 0xF8U) == 0xF0U && index + 3 < text.size()) {
        const unsigned char b1 = static_cast<unsigned char>(text[index + 1]);
        const unsigned char b2 = static_cast<unsigned char>(text[index + 2]);
        const unsigned char b3 = static_cast<unsigned char>(text[index + 3]);
        if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U && (b3 & 0xC0U) == 0x80U) {
            codepoint = ((b0 & 0x07U) << 18U) | ((b1 & 0x3FU) << 12U) | ((b2 & 0x3FU) << 6U) | (b3 & 0x3FU);
            index += 4;
            return true;
        }
    }
    codepoint = 0xFFFD;
    ++index;
    return true;
}

bool IsHanCodepoint(std::uint32_t cp) noexcept {
    return (cp >= 0x4E00U && cp <= 0x9FFFU) || (cp >= 0x3400U && cp <= 0x4DBFU) || (cp >= 0x20000U && cp <= 0x2A6DFU) ||
           (cp >= 0x2A700U && cp <= 0x2B73FU) || (cp >= 0x2B740U && cp <= 0x2B81FU) ||
           (cp >= 0x2B820U && cp <= 0x2CEAFU) || (cp >= 0xF900U && cp <= 0xFAFFU);
}

bool IsTranslationFailure(TranslationPhase phase) {
    return phase == TranslationPhase::Failed || phase == TranslationPhase::TimedOut ||
           phase == TranslationPhase::Offline || phase == TranslationPhase::Unconfigured;
}

void TrimUtf8SpacesInPlace(std::string_view &view) noexcept {
    constexpr std::string_view kFullwidthSpace("\xE3\x80\x80", 3);
    while (!view.empty()) {
        if (std::isspace(static_cast<unsigned char>(view.front()))) {
            view.remove_prefix(1);
        } else if (view.size() >= kFullwidthSpace.size() && view.substr(0, kFullwidthSpace.size()) == kFullwidthSpace) {
            view.remove_prefix(kFullwidthSpace.size());
        } else {
            break;
        }
    }
    while (!view.empty()) {
        if (std::isspace(static_cast<unsigned char>(view.back()))) {
            view.remove_suffix(1);
        } else if (view.size() >= kFullwidthSpace.size() &&
                   view.substr(view.size() - kFullwidthSpace.size()) == kFullwidthSpace) {
            view.remove_suffix(kFullwidthSpace.size());
        } else {
            break;
        }
    }
}

} // namespace

SentenceState::SentenceState(bool sentence_mode, bool default_english_output)
    : sentence_mode_enabled_(sentence_mode),
      output_mode_(default_english_output ? OutputMode::English : OutputMode::Chinese) {
    BumpRevision();
}

void SentenceState::BumpRevision() noexcept {
    // All input contexts share a translator.
    static std::atomic<std::uint64_t> next_revision{1};
    revision_ = next_revision.fetch_add(1, std::memory_order_relaxed);
}

void SentenceState::SetSentenceModeEnabled(bool enabled) {
    if (sentence_mode_enabled_ == enabled) {
        return;
    }
    sentence_mode_enabled_ = enabled;
    ClearPendingFlags();
}

void SentenceState::SetOutputMode(OutputMode mode) {
    output_mode_ = mode;
    ClearPendingFlags();
}

std::size_t SentenceState::CodepointLength() const noexcept {
    return CountUtf8Codepoints(buffer_);
}

std::size_t SentenceState::CountUtf8Codepoints(std::string_view text) noexcept {
    std::size_t count = 0;
    std::size_t idx = 0;
    std::uint32_t cp = 0;
    while (DecodeUtf8Codepoint(text, idx, cp)) {
        ++count;
    }
    return count;
}

std::size_t SentenceState::CountHanCodepoints(std::string_view text) noexcept {
    std::size_t count = 0;
    std::size_t idx = 0;
    std::uint32_t cp = 0;
    while (DecodeUtf8Codepoint(text, idx, cp)) {
        if (IsHanCodepoint(cp)) {
            ++count;
        }
    }
    return count;
}

bool SentenceState::ContainsHan(std::string_view text) noexcept {
    std::size_t idx = 0;
    std::uint32_t cp = 0;
    while (DecodeUtf8Codepoint(text, idx, cp)) {
        if (IsHanCodepoint(cp)) {
            return true;
        }
    }
    return false;
}

std::string SentenceState::NormalizeCacheKey(std::string_view text) {
    TrimUtf8SpacesInPlace(text);
    constexpr std::string_view kFullStopZh("\xE3\x80\x82", 3);
    while (!text.empty()) {
        if (text.size() >= kFullStopZh.size() && text.substr(text.size() - kFullStopZh.size()) == kFullStopZh) {
            text.remove_suffix(kFullStopZh.size());
        } else if (text.back() == '.') {
            text.remove_suffix(1);
        } else {
            break;
        }
        TrimUtf8SpacesInPlace(text);
    }
    return std::string(text);
}

bool SentenceState::IsValidEnglishTranslation(std::string_view text) noexcept {
    if (text.empty() || text.size() > kMaxTranslationBytes || ContainsHan(text)) {
        return false;
    }
    return std::any_of(text.begin(), text.end(),
                       [](unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); });
}

void SentenceState::ClearPendingFlags() noexcept {
    pending_auto_commit_ = false;
    pending_request_id_ = 0;
}

void SentenceState::ClearPreview() noexcept {
    phase_ = TranslationPhase::Idle;
    translated_source_.clear();
    translation_text_.clear();
    vocabulary_.clear();
    if (translated_source_.capacity() > 512) {
        std::string{}.swap(translated_source_);
    }
    if (translation_text_.capacity() > 512) {
        std::string{}.swap(translation_text_);
    }
    if (vocabulary_.capacity() > 8) {
        std::vector<CetEntry>{}.swap(vocabulary_);
    }
}

SentenceAction SentenceState::AddSelection(std::string_view text, std::string_view original_pinyin) {
    SentenceAction action;
    if (text.empty()) {
        return action;
    }
    if (!sentence_mode_enabled_) {
        action.commit_now = true;
        action.commit_text = std::string(text);
        action.clear_composition = true;
        return action;
    }

    const std::size_t new_len = CountUtf8Codepoints(buffer_) + CountUtf8Codepoints(text);
    if (new_len > kMaxSentenceCodepoints) {
        action.rejected = true;
        action.notice = "句子较长，请先提交或分句输入";
        return action;
    }

    if (pending_auto_commit_) {
        ClearPendingFlags();
        action.cancel_watchdog = true;
    }

    buffer_.append(text.data(), text.size());
    chunks_.push_back({text.size(), std::string(original_pinyin)});
    BumpRevision();
    ClearPreview();

    if (output_mode_ == OutputMode::English) {
        if (CountHanCodepoints(buffer_) >= kMinAutoPreviewHanChars) {
            phase_ = TranslationPhase::Pending;
            translated_source_ = buffer_;
            action.request_translation = true;
            action.request_immediate = false;
            action.translation_source = buffer_;
        } else {
            action.cancel_translation = true;
        }
    }
    return action;
}

SentenceAction SentenceState::AppendPunctuation(std::string_view punctuation) {
    SentenceAction action;
    if (!sentence_mode_enabled_ || buffer_.empty() || punctuation.empty()) {
        return action;
    }
    if (CountUtf8Codepoints(buffer_) + CountUtf8Codepoints(punctuation) > kMaxSentenceCodepoints) {
        action.rejected = true;
        action.notice = "句子较长，请先提交或分句输入";
        return action;
    }
    if (pending_auto_commit_) {
        ClearPendingFlags();
        action.cancel_watchdog = true;
    }

    buffer_.append(punctuation.data(), punctuation.size());
    chunks_.push_back({punctuation.size(), {}});
    BumpRevision();
    ClearPreview();

    if (output_mode_ == OutputMode::English) {
        if (CountHanCodepoints(buffer_) >= kMinAutoPreviewHanChars) {
            phase_ = TranslationPhase::Pending;
            translated_source_ = buffer_;
            action.request_translation = true;
            action.request_immediate = false;
            action.translation_source = buffer_;
        } else {
            action.cancel_translation = true;
        }
    }
    return action;
}

SentenceAction SentenceState::BackspaceUndo() {
    SentenceAction action;
    if (buffer_.empty()) {
        return action;
    }
    if (pending_auto_commit_) {
        ClearPendingFlags();
        action.cancel_watchdog = true;
    }

    auto &last = chunks_.back();
    buffer_.resize(buffer_.size() - last.bytes);
    action.restore_pinyin = std::move(last.original_pinyin);
    chunks_.pop_back();

    BumpRevision();
    ClearPreview();
    if (buffer_.empty()) {
        action.cancel_translation = true;
        action.clear_composition = true;
    } else if (output_mode_ == OutputMode::English && CountHanCodepoints(buffer_) >= kMinAutoPreviewHanChars) {
        phase_ = TranslationPhase::Pending;
        translated_source_ = buffer_;
        action.request_translation = true;
        action.request_immediate = false;
        action.translation_source = buffer_;
    } else {
        action.cancel_translation = true;
    }
    return action;
}

SentenceAction SentenceState::HandleEnter(bool api_usable) {
    SentenceAction action;
    if (buffer_.empty()) {
        return action;
    }

    if (!sentence_mode_enabled_ || output_mode_ == OutputMode::Chinese) {
        action.commit_now = true;
        action.commit_text = buffer_;
        action.clear_composition = true;
        action.cancel_translation = true;
        action.cancel_watchdog = pending_auto_commit_;
        Reset();
        return action;
    }

    if (!api_usable) {
        phase_ = TranslationPhase::Unconfigured;
        translated_source_ = buffer_;
        ClearPendingFlags();
        action.cancel_watchdog = true;
        action.notice = "请先在设置应用（arong-study-app）中配置接口与模型；Ctrl+Enter 可提交中文";
        return action;
    }

    if (phase_ == TranslationPhase::Ready && translated_source_ == buffer_ && !translation_text_.empty()) {
        if (translation_text_.size() <= kMaxTranslationBytes) {
            action.commit_now = true;
            action.commit_text = translation_text_;
            action.clear_composition = true;
            action.cancel_watchdog = pending_auto_commit_;
            Reset();
            return action;
        }
        action.notice = "英文译文过长，请分句输入；Ctrl+Enter 可提交中文";
        return action;
    }

    // Flush debounce, bypass <2 Han gate, or retry failed request, and arm wait-and-auto-commit.
    const bool retry = IsTranslationFailure(phase_);
    if (retry || translated_source_ != buffer_ || phase_ == TranslationPhase::Idle) {
        BumpRevision();
        ClearPreview();
        phase_ = TranslationPhase::Pending;
        translated_source_ = buffer_;
    }

    pending_auto_commit_ = true;
    pending_request_id_ = next_request_id_++;
    action.request_translation = true;
    action.request_immediate = true;
    action.request_retry = retry;
    action.translation_source = buffer_;
    action.arm_watchdog = true;
    action.watchdog_request_id = pending_request_id_;
    return action;
}

SentenceAction SentenceState::HandleCtrlEnter() {
    SentenceAction action;
    if (buffer_.empty()) {
        return action;
    }
    action.commit_now = true;
    action.commit_text = buffer_;
    action.clear_composition = true;
    action.cancel_translation = true;
    action.cancel_watchdog = pending_auto_commit_;
    Reset();
    return action;
}

SentenceAction SentenceState::ToggleShift() {
    SentenceAction action;
    output_mode_ = (output_mode_ == OutputMode::English) ? OutputMode::Chinese : OutputMode::English;
    if (output_mode_ == OutputMode::Chinese) {
        return DismissTranslation();
    }
    if (sentence_mode_enabled_ && !buffer_.empty() && CountHanCodepoints(buffer_) >= kMinAutoPreviewHanChars) {
        if (translated_source_ != buffer_ || phase_ == TranslationPhase::Idle || IsTranslationFailure(phase_)) {
            BumpRevision();
            ClearPreview();
            phase_ = TranslationPhase::Pending;
            translated_source_ = buffer_;
            action.request_translation = true;
            action.request_immediate = false;
            action.translation_source = buffer_;
        }
    }
    return action;
}

SentenceAction SentenceState::InvalidateTranslation(bool request_refresh) {
    SentenceAction action;
    if (buffer_.empty()) {
        return action;
    }
    action.cancel_watchdog = pending_auto_commit_;
    ClearPendingFlags();
    BumpRevision();
    ClearPreview();
    if (!request_refresh || !sentence_mode_enabled_ || output_mode_ != OutputMode::English ||
        CountHanCodepoints(buffer_) < kMinAutoPreviewHanChars) {
        action.cancel_translation = request_refresh;
        return action;
    }
    phase_ = TranslationPhase::Pending;
    translated_source_ = buffer_;
    action.request_translation = true;
    action.request_retry = true;
    action.translation_source = buffer_;
    return action;
}

SentenceAction SentenceState::ResumeAutoPreview() {
    SentenceAction action;
    if (!sentence_mode_enabled_ || output_mode_ != OutputMode::English || buffer_.empty() ||
        phase_ != TranslationPhase::Idle || CountHanCodepoints(buffer_) < kMinAutoPreviewHanChars) {
        return action;
    }
    BumpRevision();
    phase_ = TranslationPhase::Pending;
    translated_source_ = buffer_;
    action.request_translation = true;
    action.request_immediate = false;
    action.request_retry = false;
    action.translation_source = buffer_;
    return action;
}

SentenceAction SentenceState::CancelPending() {
    SentenceAction action;
    if (pending_auto_commit_) {
        ClearPendingFlags();
        action.cancel_watchdog = true;
    }
    return action;
}

SentenceAction SentenceState::DismissTranslation() {
    auto action = CancelPending();
    if (phase_ != TranslationPhase::Idle) {
        BumpRevision();
        ClearPreview();
        action.cancel_translation = true;
    }
    return action;
}

SentenceAction SentenceState::Reset() {
    SentenceAction action;
    const bool had_anything = !buffer_.empty() || pending_auto_commit_ || phase_ != TranslationPhase::Idle;
    action.cancel_watchdog = pending_auto_commit_;
    action.cancel_translation = had_anything;
    action.clear_composition = had_anything;

    buffer_.clear();
    chunks_.clear();
    if (buffer_.capacity() > 512) {
        std::string{}.swap(buffer_);
    }
    if (chunks_.capacity() > 16) {
        std::vector<Chunk>{}.swap(chunks_);
    }
    ClearPendingFlags();
    ClearPreview();
    BumpRevision();
    return action;
}

SentenceAction SentenceState::OnTranslationResult(std::uint64_t revision, std::string_view source,
                                                  TranslationPhase phase, std::string translation,
                                                  std::vector<CetEntry> vocabulary) {
    SentenceAction action;
    if (revision != revision_ || source != buffer_ || buffer_.empty()) {
        return action;
    }

    translated_source_ = std::string(source);
    phase_ = phase;
    translation_text_ = std::move(translation);
    vocabulary_ = std::move(vocabulary);

    if (!pending_auto_commit_) {
        return action;
    }

    if (phase_ == TranslationPhase::Ready && !translation_text_.empty() &&
        translation_text_.size() <= kMaxTranslationBytes) {
        action.commit_now = true;
        action.commit_text = translation_text_;
        action.clear_composition = true;
        action.cancel_watchdog = true;
        Reset();
        return action;
    }

    if (IsTranslationFailure(phase_)) {
        ClearPendingFlags();
        action.cancel_watchdog = true;
    }
    return action;
}

SentenceAction SentenceState::OnWatchdogTimeout(std::uint64_t request_id) {
    SentenceAction action;
    if (!pending_auto_commit_ || request_id != pending_request_id_) {
        return action;
    }
    ClearPendingFlags();
    BumpRevision();
    ClearPreview();
    phase_ = TranslationPhase::TimedOut;
    action.cancel_translation = true;
    return action;
}

std::string SentenceState::StatusLine(bool api_usable) const {
    if (!sentence_mode_enabled_ || output_mode_ == OutputMode::Chinese) {
        return "中文输出：Enter 或 Ctrl+Enter 提交；Shift 切换英文";
    }
    if (!api_usable) {
        return "请在设置应用（arong-study-app）中配置接口与模型；Ctrl+Enter 可提交中文";
    }
    if (pending_auto_commit_) {
        return "正在翻译，完成后自动上屏；继续编辑可撤销，Ctrl+Enter 提交中文";
    }
    switch (phase_) {
    case TranslationPhase::Pending:
        return "正在预览整句；空格继续选词，Enter 确认英文";
    case TranslationPhase::Ready:
        return translation_text_.size() <= kMaxTranslationBytes ? "Enter 确认英文；Ctrl+Enter 提交中文；Shift 切换输出"
                                                                : "英文译文过长，请分句输入；Ctrl+Enter 可提交中文";
    case TranslationPhase::Failed:
        return "翻译失败：Enter 重试，Ctrl+Enter 提交中文";
    case TranslationPhase::TimedOut:
        return "翻译超时：Enter 重试，Ctrl+Enter 提交中文";
    case TranslationPhase::Offline:
        return "离线 · Enter 重试，Ctrl+Enter 提交中文";
    case TranslationPhase::Unconfigured:
        return "请在设置应用（arong-study-app）中配置接口与模型；Ctrl+Enter 可提交中文";
    case TranslationPhase::Idle:
    default:
        if (!buffer_.empty() && CountHanCodepoints(buffer_) < kMinAutoPreviewHanChars) {
            return "继续选词满 2 字自动预览；Enter 立即翻译，Ctrl+Enter 提交中文";
        }
        return "空格选中文；Enter 翻译整句，Ctrl+Enter 提交中文";
    }
}

std::string SentenceState::BarLabel(bool im_active) const {
    if (!im_active) {
        return "en";
    }
    if (!sentence_mode_enabled_) {
        return output_mode_ == OutputMode::Chinese ? "cn" : "en";
    }
    if (output_mode_ == OutputMode::Chinese) {
        return "cn";
    }
    if (pending_auto_commit_ || phase_ == TranslationPhase::Pending) {
        return "译…";
    }
    if (phase_ == TranslationPhase::Offline) {
        return "离线";
    }
    return "EN译";
}

std::string SentenceState::TranslationStateString() const {
    if (pending_auto_commit_) {
        return "pending";
    }
    switch (phase_) {
    case TranslationPhase::Pending:
        return "pending";
    case TranslationPhase::Ready:
        return "ready";
    case TranslationPhase::TimedOut:
        return "timeout";
    case TranslationPhase::Offline:
        return "offline";
    case TranslationPhase::Failed:
    case TranslationPhase::Unconfigured:
        return "failed";
    case TranslationPhase::Idle:
    default:
        return "idle";
    }
}

} // namespace arong_study
