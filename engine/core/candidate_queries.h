#pragma once
#include "input_session_types.h"
#include "runtime_paths.h"
#include "../english/english_dictionary.h"
#include <memory>

namespace metasequoia
{
// Owns English dictionary and mixed-English candidate merging; has no keyboard or composition mutation API.
class CandidateQueries
{
  public:
    explicit CandidateQueries(RuntimePaths paths) : paths_(std::move(paths))
    {
    }
    std::vector<WordItem> mixed(std::vector<WordItem> candidates, const std::string &prefix, SchemeType scheme,
                                EnglishInputOptions english_options, bool dedicated_english);
    EnglishDictionary &english_dictionary();

  private:
    RuntimePaths paths_;
    std::unique_ptr<EnglishDictionary> english_dictionary_;
};
} // namespace metasequoia
