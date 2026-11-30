#include "pinyin_decoder.h"
#include "data_path.h"
#include "../googlepinyinime-rev/src/include/pinyinime.h"
#include "../googlepinyinime-rev/src/include/lpicache.h"
#include <cstdint>
#include <mutex>

namespace metasequoia
{
namespace
{
void append_utf8_code_point(std::string &out, std::uint32_t cp)
{
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
    {
        cp = 0xFFFDu;
    }
    if (cp <= 0x7Fu)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp <= 0x7FFu)
    {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else if (cp <= 0xFFFFu)
    {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else
    {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

std::string utf16_to_utf8_safe(const ime_pinyin::char16 *data, std::size_t length)
{
    std::string out;
    out.reserve(length * 3);
    for (std::size_t i = 0; i < length; ++i)
    {
        const std::uint32_t unit = static_cast<std::uint16_t>(data[i]);
        if (unit >= 0xD800u && unit <= 0xDBFFu)
        {
            if (i + 1 < length)
            {
                const std::uint32_t low = static_cast<std::uint16_t>(data[i + 1]);
                if (low >= 0xDC00u && low <= 0xDFFFu)
                {
                    const std::uint32_t cp = 0x10000u + ((unit - 0xD800u) << 10) + (low - 0xDC00u);
                    append_utf8_code_point(out, cp);
                    ++i;
                    continue;
                }
            }
            append_utf8_code_point(out, 0xFFFDu);
        }
        else if (unit >= 0xDC00u && unit <= 0xDFFFu)
        {
            append_utf8_code_point(out, 0xFFFDu);
        }
        else
        {
            append_utf8_code_point(out, unit);
        }
    }
    return out;
}

struct DecoderService
{
    std::mutex mutex;
    std::filesystem::path model;
    std::filesystem::path user_dictionary;
    bool ready = false;
    std::size_t clients = 0;
    ~DecoderService()
    {
        ime_pinyin::im_close_decoder();
    }
};

DecoderService &service()
{
    static DecoderService instance;
    return instance;
}

bool accept_constrained_char(std::size_t index, ime_pinyin::char16 hanzi, void *user)
{
    const auto &constraints = *static_cast<const std::vector<DecoderCharConstraint> *>(user);
    if (index >= constraints.size() || !constraints[index].accept)
        return true;
    return constraints[index].accept(utf16_to_utf8_safe(&hanzi, 1));
}
} // namespace

PinyinDecoder::PinyinDecoder(std::filesystem::path model, std::filesystem::path user_dictionary)
    : model_(std::move(model)), user_dictionary_(std::move(user_dictionary))
{
    auto &decoder = service();
    std::lock_guard lock(decoder.mutex);
    ++decoder.clients;
}

PinyinDecoder::~PinyinDecoder()
{
    auto &decoder = service();
    std::lock_guard lock(decoder.mutex);
    if (--decoder.clients == 0)
    {
        ime_pinyin::im_close_decoder();
        decoder.ready = false;
        decoder.model.clear();
        decoder.user_dictionary.clear();
    }
}

std::string PinyinDecoder::sentence(const std::string &pinyin,
                                    const std::vector<DecoderCharConstraint> &constraints) const
{
    if (pinyin.empty() || pinyin.size() > 128 || model_.empty() || user_dictionary_.empty())
        return {};
    auto &decoder = service();
    std::lock_guard lock(decoder.mutex);
    if (decoder.model != model_ || decoder.user_dictionary != user_dictionary_)
    {
        ime_pinyin::im_close_decoder();
        decoder.ready = false;
        // The upstream lemma cache is also global and contains model-specific IDs.
        auto &cache = ime_pinyin::LpiCache::get_instance();
        for (ime_pinyin::uint16 id = 0; id < ime_pinyin::kFullSplIdStart; ++id)
            cache.put_cache(id, nullptr, 0);
        decoder.model = model_;
        decoder.user_dictionary = user_dictionary_;
        decoder.ready =
            ime_pinyin::im_open_decoder(path_to_utf8(model_).c_str(), path_to_utf8(user_dictionary_).c_str());
        if (!decoder.ready)
            return {};
        ime_pinyin::im_set_max_lens(128, 64);
    }
    if (!decoder.ready)
        return {};
    std::vector<ime_pinyin::uint16> positions;
    positions.reserve(constraints.size());
    for (const auto &constraint : constraints)
    {
        if (constraint.pinyin_offset >= pinyin.size())
            return {};
        positions.push_back(static_cast<ime_pinyin::uint16>(constraint.pinyin_offset));
    }
    // 约束变化时解码器会整段重解，增量搜索只在前后都不带约束时继续生效。
    ime_pinyin::im_set_char_constraints(positions.data(), positions.size(), accept_constrained_char,
                                        const_cast<std::vector<DecoderCharConstraint> *>(&constraints));
    // 不先 im_reset_search：upstream 的 search 自己会与上一次的输入比公共前缀，从分歧处
    // 回退再往后解，连续打字时每键只多解一个字母。前缀为零时它走的就是整段重置。
    const auto count = ime_pinyin::im_search(pinyin.data(), pinyin.size());
    std::string result;
    for (std::size_t i = 0; i < count && result.empty(); ++i)
    {
        ime_pinyin::char16 buffer[256] = {};
        if (!ime_pinyin::im_get_candidate(i, buffer, 255))
            continue;
        std::size_t length = 0;
        while (length < 255 && buffer[length] != 0)
            ++length;
        // Truncation at the 255-unit buffer limit can leave a trailing lone high surrogate.
        if (length > 0 && buffer[length - 1] >= 0xD800 && buffer[length - 1] <= 0xDBFF)
            --length;
        if (length)
            result = utf16_to_utf8_safe(buffer, length);
    }
    // 回调的 user 指针指向调用方的 constraints，出了这个函数就悬空，不能留在解码器里。
    if (!constraints.empty())
        ime_pinyin::im_set_char_constraints(nullptr, 0, nullptr, nullptr);
    return result;
}
} // namespace metasequoia
