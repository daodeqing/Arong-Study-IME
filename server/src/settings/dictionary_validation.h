#pragma once

#include "engine/quanpin/quanpin_query.h"

#include <cstddef>
#include <string>
#include <unordered_map>

namespace SettingsDictionary::Validation
{
inline constexpr int kDefaultPinyinImportWeight = 10000;

bool NormalizeFullPinyin(const std::string &input, quanpin::Segments &segments, std::string &normalized,
                         std::size_t expected_syllables = 0);
bool ShouldSkipImportLine(const std::string &line, bool &in_yaml_header);
bool ParseCodedImportLine(const std::string &line, std::string &word, std::string &code, int &weight,
                          std::string &message, int default_weight = kDefaultPinyinImportWeight);
} // namespace SettingsDictionary::Validation
