#pragma once

#include "engine/core/scheme_type.h"
#include "engine/core/word_item.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// 轻量中英混排候选的后台查询：按小写字母前缀查询 english.db 并混入常见开发缩写。
namespace MixedCandidates
{
struct Request
{
    // 带大小写的原始输入，也是回调认领结果用的键。
    std::string input;
    SchemeType scheme = SchemeType::Quanpin;
    bool english = false;
    std::size_t english_min_prefix = 2;
    // 首页英文数。只显示一个时沿用原来的五行查询，多于一个才按不同词取更多补全。
    std::size_t english_first_page_count = 1;
};

struct Result
{
    std::vector<WordItem> english;

    bool empty() const
    {
        return english.empty();
    }
};

using ApplyCallback = std::function<void(Result result, const std::string &input, uint64_t generation)>;

void Start(const std::string &english_db_path, ApplyCallback apply_callback);
void Stop();
void OnInputChanged(Request request);
void Clear();
bool IsCurrent(const std::string &input, uint64_t generation);
} // namespace MixedCandidates
