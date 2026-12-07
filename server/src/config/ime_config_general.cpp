// 通用功能开关：诊断日志、中英混输、候选翻译与整句联想。
#include "config/ime_config_internal.h"
#include <atomic>
#include <string>

using namespace ime_config_detail;

bool GetConfiguredDiagnosticLogEnabled()
{
    return g_diagnostic_log_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredDiagnosticLogEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "diagnostic_log", enabled ? "true" : "false"))
        return false;
    g_diagnostic_log_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredTsfDiagnosticLogEnabled()
{
    return g_tsf_diagnostic_log_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredTsfDiagnosticLogEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "tsf_diagnostic_log", enabled ? "true" : "false"))
        return false;
    g_tsf_diagnostic_log_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredSentenceTranslationEnabled()
{
    return g_sentence_translation_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredSentenceTranslationEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "sentence_translation", enabled ? "true" : "false"))
        return false;
    g_sentence_translation_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredSentenceVocabularyEnabled()
{
    return g_sentence_vocabulary_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredSentenceVocabularyEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "sentence_vocabulary", enabled ? "true" : "false"))
        return false;
    g_sentence_vocabulary_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredEnglishCandidatesEnabled()
{
    return CurrentConfigSnapshot()->english_candidates_enabled;
}

bool SetConfiguredEnglishCandidatesEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "cn_en_mixed_input", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.english_candidates_enabled = enabled; });
    return true;
}

bool GetConfiguredCandidateTranslationsEnabled()
{
    return CurrentConfigSnapshot()->candidate_translations_enabled;
}

bool SetConfiguredCandidateTranslationsEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "candidate_translations", enabled ? "true" : "false"))
        return false;
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.candidate_translations_enabled = enabled; });
    return true;
}

bool GetConfiguredCandidateTranslationShowPos()
{
    return g_candidate_translation_show_pos.load(std::memory_order_relaxed);
}

bool SetConfiguredCandidateTranslationShowPos(bool show)
{
    if (!WriteConfiguredValue("general", "candidate_translation_show_pos", show ? "true" : "false"))
        return false;
    g_candidate_translation_show_pos.store(show, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredCandidateTranslationSingleSense()
{
    return g_candidate_translation_single_sense.load(std::memory_order_relaxed);
}

bool SetConfiguredCandidateTranslationSingleSense(bool single)
{
    if (!WriteConfiguredValue("general", "candidate_translation_single_sense", single ? "true" : "false"))
        return false;
    g_candidate_translation_single_sense.store(single, std::memory_order_relaxed);
    return true;
}

int GetConfiguredEnglishMixedInputMinChars()
{
    return CurrentConfigSnapshot()->english_mixed_input_min_chars;
}

bool SetConfiguredEnglishMixedInputMinChars(int min_chars)
{
    if (min_chars < kEnglishMixedInputMinCharsMin || min_chars > kEnglishMixedInputMinCharsMax)
        return false;
    if (!WriteConfiguredValue("general", "cn_en_mixed_input_min_chars", std::to_string(min_chars)))
        return false;
    UpdateConfigSnapshot([min_chars](ImeConfigSnapshot &s) { s.english_mixed_input_min_chars = min_chars; });
    return true;
}

int GetConfiguredEnglishMixedInputFirstPageCount()
{
    return CurrentConfigSnapshot()->english_mixed_input_first_page_count;
}

bool SetConfiguredEnglishMixedInputFirstPageCount(int count)
{
    if (count < kEnglishMixedInputFirstPageCountMin || count > kEnglishMixedInputFirstPageCountMax)
        return false;
    if (!WriteConfiguredValue("general", "cn_en_mixed_input_first_page_count", std::to_string(count)))
        return false;
    UpdateConfigSnapshot([count](ImeConfigSnapshot &s) { s.english_mixed_input_first_page_count = count; });
    return true;
}

bool GetConfiguredAssocSentenceWordLattice()
{
    return CurrentConfigSnapshot()->assoc_sentence_wordlattice;
}

bool SetConfiguredAssocSentenceWordLattice(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_wordlattice", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.assoc_sentence_wordlattice = enabled; });
    return true;
}

bool GetConfiguredAssocSentenceShowNextOnDuplicate()
{
    return CurrentConfigSnapshot()->assoc_sentence_show_next_on_duplicate;
}

bool SetConfiguredAssocSentenceShowNextOnDuplicate(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_show_next_on_duplicate", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.assoc_sentence_show_next_on_duplicate = enabled; });
    return true;
}

// 只影响候选窗展示，组页时读取，不需要重建引擎会话。
bool GetConfiguredAssocSentenceSourceBadge()
{
    return CurrentConfigSnapshot()->assoc_sentence_source_badge;
}

bool SetConfiguredAssocSentenceSourceBadge(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_source_badge", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.assoc_sentence_source_badge = enabled; });
    return true;
}

bool GetConfiguredLanguageBarEnabled()
{
    return CurrentConfigSnapshot()->language_bar_enabled;
}

bool SetConfiguredLanguageBarEnabled(bool enabled)
{
    if (!WriteConfiguredValue("language_bar", "enabled", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.language_bar_enabled = enabled; });
    return true;
}

bool GetConfiguredLanguageBarShowImeMode()
{
    return CurrentConfigSnapshot()->language_bar_show_ime_mode;
}

bool SetConfiguredLanguageBarShowImeMode(bool enabled)
{
    if (!WriteConfiguredValue("language_bar", "show_ime_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.language_bar_show_ime_mode = enabled; });
    return true;
}

bool GetConfiguredLanguageBarShowDoubleSingleByte()
{
    return CurrentConfigSnapshot()->language_bar_show_double_single_byte;
}

bool SetConfiguredLanguageBarShowDoubleSingleByte(bool enabled)
{
    if (!WriteConfiguredValue("language_bar", "show_double_single_byte", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.language_bar_show_double_single_byte = enabled; });
    return true;
}

bool GetConfiguredLanguageBarShowPunctuation()
{
    return CurrentConfigSnapshot()->language_bar_show_punctuation;
}

bool SetConfiguredLanguageBarShowPunctuation(bool enabled)
{
    if (!WriteConfiguredValue("language_bar", "show_punctuation", enabled ? "true" : "false"))
    {
        return false;
    }
    UpdateConfigSnapshot([enabled](ImeConfigSnapshot &s) { s.language_bar_show_punctuation = enabled; });
    return true;
}
