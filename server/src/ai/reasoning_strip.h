#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace AiReasoning
{
// 推理模型（DeepSeek R 系、Qwen3、MiniMax M3 系等）会把思考过程混在 content 里返回。
// 与 metasequoia::voice::strip_reasoning 保持完全一致：剥掉成对的 <think>…</think>，
// 未闭合的 <think> 之后没有可靠边界，一律丢弃；同时清掉剥离后残留的前导空白。
// 放在独立纯标准库头文件里，使 Server、Settings、测试及 portable ASan/UBSan 都能直接复用。
inline std::string Strip(std::string_view text)
{
    std::string result(text);
    constexpr std::string_view open_tag = "<think>";
    constexpr std::string_view close_tag = "</think>";
    for (;;)
    {
        const std::size_t begin = result.find(open_tag);
        if (begin == std::string::npos)
            break;
        const std::size_t end = result.find(close_tag, begin);
        if (end == std::string::npos)
        {
            result.erase(begin, result.size() - begin);
            break;
        }
        result.erase(begin, end - begin + close_tag.size());
    }
    const std::size_t first = result.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
        return {};
    result.erase(0, first);
    return result;
}
} // namespace AiReasoning
