#pragma once

#include "engine/core/input_session.h"
#include "engine/shuangpin/shuangpin_profile.h"
#include <Windows.h>
#include <optional>
#include <string>
#include <vector>

class IInputSession
{
  public:
    using WordItem = DictionaryUlPb::WordItem;

    using SelectionTransition = metasequoia::InputSession::SelectionTransition;
    using CreatingWordProgress = metasequoia::InputSession::CreatingWordProgress;
    using ShuangpinPreeditForms = metasequoia::InputSession::ShuangpinPreeditForms;

    virtual ~IInputSession() = default;

    virtual void handle_key(UINT vk, UINT modifiers_down, WCHAR wch) = 0;
    virtual void recompute_candidates() = 0;
    virtual SchemeType current_scheme_type() const = 0;
    virtual void switch_scheme(SchemeType scheme_type) = 0;

    virtual void reset_state() = 0;
    virtual void reset_cache() = 0;

    virtual const std::vector<WordItem> &get_candidates() const = 0;
    // 只判断还能不能展开首字母候选，不改候选；候选窗据此决定满页末页的下一页箭头。
    virtual bool can_expand_initial_candidates() const = 0;
    virtual bool expand_initial_candidates() = 0;
    virtual std::optional<WordItem> find_candidate(const std::string &, const std::string &)
    {
        return std::nullopt;
    }

    virtual const std::string &get_pinyin_sequence() const = 0;
    virtual const std::string &get_pinyin_sequence_with_cases() const = 0;
    virtual const std::string &get_pure_pinyin_sequence() const = 0;
    virtual const std::string &get_pinyin_segmentation() const = 0;
    virtual std::string get_pinyin_segmentation_with_cases() const = 0;
    // 双拼的原串切分与转换后的全拼切分，语义见 engine 同名方法。默认（非双拼会话）为空。
    virtual ShuangpinPreeditForms get_shuangpin_preedit_forms() const
    {
        return {};
    }
    // Raw offsets where one input unit starts, for segment deletion.
    virtual std::vector<std::size_t> segment_raw_boundaries() const = 0;
    virtual std::string get_quanpin() const = 0;
    virtual bool is_all_complete_pure_pinyin() const = 0;
    // 整串能否读成拼音（允许简拼声母和打到一半的音节），语义见 engine 同名方法。
    virtual bool reads_as_pinyin() const = 0;

    virtual void set_pinyin_sequence(const std::string &pinyin_sequence) = 0;
    virtual void set_pinyin_sequence_with_cases(const std::string &pinyin_sequence) = 0;

    // R2 光标前缀重算：把组合态光标喂给会话，nullopt = 串尾（整串解码，默认）。
    virtual void set_caret(std::optional<std::size_t> caret) = 0;
    // 当前解码消费的 raw 长度：光标 floor 到最后一个完整单元边界。
    virtual std::size_t prefix_end() const = 0;
    // raw[prefix_end, size)：本次解码未消费的原始后缀，前缀覆盖整串时为空。
    virtual std::string pending_suffix() const = 0;

    virtual int store_user_phrase(std::string pinyin, std::string word) = 0;
    virtual int store_user_phrase_from_canonical_pinyin(std::string pinyin, std::string word) = 0;
    virtual int remove_candidate(std::string pinyin, std::string word, SchemeType scheme) = 0;
    virtual SelectionTransition advance_composition_after_selection(
        const std::string &selected_pinyin, const std::string &selected_word,
        const std::string &selected_canonical_pinyin, SchemeType selected_scheme = SchemeType::Quanpin) = 0;
    virtual CreatingWordProgress update_creating_word_progress(
        const std::string &current_pinyin, const std::string &current_word, const std::string &selected_word,
        const SelectionTransition &selection_transition) const = 0;
};
