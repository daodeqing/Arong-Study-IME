#include "shuangpin_dictionary.h"
#include "../user_dictionary/user_dictionary_journal.h"
#include "../common/string_utils.h"
#include "../quanpin/quanpin_query.h"
#include "../quanpin/quanpin_utils.h"
#include "shuangpin_query.h"
#include "shuangpin_utils.h"
#include <algorithm>
#include <mutex>
#include <shared_mutex>
#include <sqlite3.h>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <cstdlib>
#include <climits>
#include <boost/algorithm/string.hpp>
#include <fmt/xchar.h>
#include <utf8/cpp17.h>

using namespace std;

namespace
{
std::string remove_delimiters(const std::string &segmented)
{
    std::string normalized = segmented;
    normalized.erase(std::remove(normalized.begin(), normalized.end(), '\''), normalized.end());
    return normalized;
}

std::string escape_sql_text(std::string text)
{
    size_t pos = 0;
    while ((pos = text.find('\'', pos)) != std::string::npos)
    {
        text.insert(pos, 1, '\'');
        pos += 2;
    }
    return text;
}

std::string column_text_or_empty(sqlite3_stmt *stmt, int col)
{
    const unsigned char *text = sqlite3_column_text(stmt, col);
    if (text == nullptr)
    {
        return {};
    }
    const int bytes = sqlite3_column_bytes(stmt, col);
    return bytes > 0 ? std::string(reinterpret_cast<const char *>(text), static_cast<std::size_t>(bytes))
                     : std::string{};
}

constexpr std::int64_t kManagedWeightCeiling = 100000000LL;

} // namespace

ShuangpinDictionary::ShuangpinDictionary(const ShuangpinProfile &profile, metasequoia::RuntimePaths paths)
    : profile_(profile), paths_(std::move(paths)),
      language_model_(&ngram::shared_language_model(paths_.resource(metasequoia::assets::language_model))),
      _kb_input_sequence(100), _cached_buffer(128, kCandidateCacheBudget),
      _cached_buffer_series(128, kCandidateCacheBudget)
{
    // 最多可以输出 64 个汉字，拼音最多可以接受 128 个字符

    quanpin_db_path_ = metasequoia::path_to_utf8(paths_.dictionary(metasequoia::assets::main_dictionary));
    // Open without SQLITE_OPEN_CREATE so a missing dictionary never creates an empty 0-byte file.
    int exit = sqlite3_open_v2(quanpin_db_path_.c_str(), &quanpin_db_, SQLITE_OPEN_READWRITE, nullptr);
    if (exit != SQLITE_OK)
    {
        if (quanpin_db_ != nullptr)
        {
            sqlite3_close(quanpin_db_);
            quanpin_db_ = nullptr;
        }
        exit = sqlite3_open_v2(quanpin_db_path_.c_str(), &quanpin_db_, SQLITE_OPEN_READONLY, nullptr);
    }
    if (exit != SQLITE_OK)
    {
        if (quanpin_db_ != nullptr)
        {
            sqlite3_close(quanpin_db_);
            quanpin_db_ = nullptr;
        }
        return;
    }

    // See QuanpinDictionary's constructor: a query must wait out a commit, not fail.
    sqlite3_busy_timeout(quanpin_db_, quanpin::kDictionaryBusyTimeoutMs);
    quanpin::warm_up(quanpin_db_, quanpin_statement_cache_);
    reset_cache_if_database_changed();
}

/**
 * @brief Generate candidate list when not in help mode
 *
 * @param pinyin_sequence
 * @param pinyin_segmentation
 * @return vector<ShuangpinDictionary::WordItem>
 */
vector<ShuangpinDictionary::WordItem> ShuangpinDictionary::generate( //
    const string &pinyin_sequence,                                   //
    const string &pinyin_segmentation,                               //
    const string &cache_key                                          //
)
{
    // std::shared_lock lock(mutex_);
    vector<ShuangpinDictionary::WordItem> candidate_list;
    if (pinyin_sequence.size() == 0)
    {
        return candidate_list;
    }
    vector<string> code_list;
    if (pinyin_sequence.size() == 1)
    {
        generate_for_single_char(candidate_list, pinyin_sequence);
    }
    else
    {
        const std::string effective_cache_key = cache_key.empty() ? pinyin_sequence : cache_key;
        // Check cache first
        if (_cached_buffer.find(effective_cache_key))
        {
            reset_cache_if_database_changed();
            if (const auto *cached = _cached_buffer.find(effective_cache_key))
            {
                return *cached;
            }
        }

        candidate_list = query_from_quanpin_database(pinyin_sequence, pinyin_segmentation);
        _cached_buffer.insert(effective_cache_key, candidate_list);
    }
    return candidate_list;
}

/**
 * @brief 对于纯粹的拼音，除了完全匹配的汉字串，子串也要全部给出来，子串是为了给接下来可能会进行的造词使用的
 *
 * @param pinyin_sequence
 * @param pinyin_segmentation
 * @return vector<ShuangpinDictionary::WordItem>
 */
vector<ShuangpinDictionary::WordItem> ShuangpinDictionary::generateSeries( //
    const string &pinyin_sequence,                                         //
    const string &pinyin_segmentation,                                     //
    const string &cache_key                                                //
)
{
    vector<ShuangpinDictionary::WordItem> candidate_list;
    if (pinyin_sequence.size() == 0)
    {
        return candidate_list;
    }
    vector<string> code_list;
    if (pinyin_sequence.size() == 1)
    {
        generate_for_single_char(candidate_list, pinyin_sequence);
    }
    else
    {
        const std::string &effective_cache_key = cache_key.empty() ? pinyin_sequence : cache_key;
        // 先看一下缓存里有没有
        if (_cached_buffer_series.find(effective_cache_key))
        {
            reset_cache_if_database_changed();
            if (const auto *cached = _cached_buffer_series.find(effective_cache_key))
            {
                return *cached;
            }
        }

        // 查询当前的拼音严格对应的数据
        vector<ShuangpinDictionary::WordItem> cur_pinyin_cand =
            generate(pinyin_sequence, pinyin_segmentation, effective_cache_key);
        if (cur_pinyin_cand.size() > 0)
        {
            candidate_list.insert(candidate_list.end(), cur_pinyin_cand.begin(), cur_pinyin_cand.end());
        }

        // 查询当前的拼音子串对应的数据
        string pure_pinyin = pinyin_sequence;
        string seg_pinyin = pinyin_segmentation;
        while (true)
        {
            size_t pos = seg_pinyin.rfind('\'');
            if (pos != string::npos)
            {
                seg_pinyin = seg_pinyin.substr(0, pos);
                pure_pinyin = boost::algorithm::replace_all_copy(seg_pinyin, "'", "");
                vector<ShuangpinDictionary::WordItem> sub_pinyin_cand = generate(pure_pinyin, seg_pinyin);
                candidate_list.insert(candidate_list.end(), sub_pinyin_cand.begin(), sub_pinyin_cand.end());
            }
            else
            {
                break;
            }
        }

        if (sentence_association_.word_lattice)
        {
            const std::string quanpin_segmentation =
                ShuangpinUtil::convert_seg_shuangpin_to_seg_complete_pinyin(pinyin_segmentation, profile_);
            const auto quanpin_syllables = quanpin::split_segments(quanpin_segmentation);
            quanpin::WordLatticeOptions lattice_options;
            lattice_options.nbest = sentence_association_.show_next_on_duplicate ? 12 : 1;
            lattice_options.include_lattice_best = true;
            lattice_options.show_next_on_duplicate = sentence_association_.show_next_on_duplicate;
            lattice_options.language_model = language_model_;
            quanpin::merge_lattice_candidates(candidate_list, quanpin_syllables,
                                              lattice_lookup(lattice_options.span_limit), pinyin_sequence,
                                              lattice_options);
        }

        /* 缓存起来 */
        _cached_buffer_series.insert(effective_cache_key, candidate_list);
    }

    return candidate_list;
}

std::string VkCodeToChar(ImeKeyCode vk)
{
    if (vk >= 'A' && vk <= 'Z')
    {
        return std::string(1, char(vk + ('a' - 'A')));
    }
    if (vk >= '0' && vk <= '9')
    {
        return std::string(1, char(vk));
    }
    switch (vk)
    {
    case ImeKey::Space:
        return " ";
    case ImeKey::Tab:
        return "\t";
    case ImeKey::Return:
        return "\n";
    default:
        return "";
    }
}

std::string VkSequenceToString(const ImeKeyCode *vk_codes, size_t count)
{
    std::string result;
    for (size_t i = 0; i < count; ++i)
    {
        result += VkCodeToChar(vk_codes[i]);
    }
    return result;
}

void ShuangpinDictionary::generate_for_single_char(vector<ShuangpinDictionary::WordItem> &candidate_list, string code)
{
    constexpr int kInitialCandidateLimit = 24;
    candidate_list = query_initial_from_quanpin_database(code, kInitialCandidateLimit);
}

bool ShuangpinDictionary::expand_initial_candidates()
{
    return expand_initial_candidates(_pinyin_sequence, _cur_candidate_list);
}

bool ShuangpinDictionary::can_expand_initial_candidates(const std::string &code,
                                                        const std::vector<WordItem> &candidates)
{
    if (code.size() != 1)
    {
        return false;
    }
    // 与 generate_for_single_char 的截断条数一致：正好截满才可能还有，展开过之后数目就不再是 24。
    constexpr size_t kInitialCandidateLimit = 24;
    return static_cast<size_t>(std::count_if(candidates.begin(), candidates.end(), [&](const WordItem &item) {
               return item.source == CandidateSource::Database && item.pinyin == code;
           })) == kInitialCandidateLimit;
}

bool ShuangpinDictionary::expand_initial_candidates(const std::string &code, std::vector<WordItem> &candidates,
                                                    const std::string &series_cache_key)
{
    if (!can_expand_initial_candidates(code, candidates))
    {
        return false;
    }

    const auto is_limited_initial = [&](const WordItem &item) {
        return item.source == CandidateSource::Database && item.pinyin == code;
    };
    const size_t limited_count =
        static_cast<size_t>(std::count_if(candidates.begin(), candidates.end(), is_limited_initial));

    auto expanded = query_initial_from_quanpin_database(code, INT_MAX);
    if (expanded.size() <= limited_count)
    {
        return false;
    }

    std::vector<WordItem> merged;
    merged.reserve(candidates.size() - limited_count + expanded.size());
    bool inserted = false;
    for (auto &item : candidates)
    {
        if (is_limited_initial(item))
        {
            if (!inserted)
            {
                merged.insert(merged.end(), expanded.begin(), expanded.end());
                inserted = true;
            }
            continue;
        }
        merged.push_back(std::move(item));
    }

    candidates = std::move(merged);
    if (!series_cache_key.empty())
    {
        _cached_buffer_series.insert(series_cache_key, candidates);
    }
    return true;
}

/**
 * @brief
 *
 * @param vk
 * @return int
 */
int ShuangpinDictionary::handleVkCode(ImeKeyCode vk, ImeModifierMask modifiers_down, ImeCharacter wch)
{
    if (vk != 0)
    { /* 0 是造词过程中的 dummy code */
        _kb_input_sequence.push_back(vk);
        if (vk >= 'A' && vk <= 'Z')
        {
            const char lowerAlpha = static_cast<char>(vk + ('a' - 'A'));
            _pinyin_sequence += lowerAlpha;

            // Prefer the real typed character from TSF side so CapsLock/Shift combinations are preserved.
            if (wch >= u'A' && wch <= u'Z')
            {
                _pinyin_sequence_with_cases += static_cast<char>(wch);
            }
            else if (wch >= u'a' && wch <= u'z')
            {
                _pinyin_sequence_with_cases += static_cast<char>(wch);
            }
            else if (modifiers_down >> 0 & 1u)
            {
                // Fallback for callers that don't provide wch.
                _pinyin_sequence_with_cases += static_cast<char>(vk);
            }
            else
            {
                _pinyin_sequence_with_cases += lowerAlpha;
            }
        }
        else if (ShuangpinProfileUsesSemicolonFinal(profile_) && vk == ImeKey::Semicolon && wch == u';' &&
                 _pinyin_sequence.size() % 2 == 1)
        {
            _pinyin_sequence += ';';
            _pinyin_sequence_with_cases += ';';
        }
        else if (vk == ImeKey::Space || (vk >= '0' && vk <= '9') || vk == ImeKey::Return || vk == ImeKey::Shift ||
                 vk == ImeKey::Escape)
        {
            if (vk == ImeKey::Return || vk == ImeKey::Shift || vk == ImeKey::Escape)
            { /* 空格键和数字键不要清理状态，因为可能会触发造词 */
                // Clear state
                reset_state();
            }
            return 0;
        }
        else if (vk == ImeKey::Tab)
        {
            return 0;
        }
        else if (vk == ImeKey::Backspace)
        {
            if (_pinyin_sequence.size() > 0)
            {
                _pinyin_sequence = _pinyin_sequence.substr(0, _pinyin_sequence.size() - 1);
                _pinyin_sequence_with_cases =
                    _pinyin_sequence_with_cases.substr(0, _pinyin_sequence_with_cases.size() - 1);
            }
        }
    }

    //
    // We do not handle other keys currently
    //

    /* Generate candidate list */
    _pure_pinyin_sequence = _pinyin_sequence;
    _is_full_help_mode = false;
    _help_mode_raw_pos = 0;
    _pinyin_segmentation = ShuangpinUtil::pinyin_segmentation(_pinyin_sequence, profile_);
    _cur_candidate_list = generateSeries(_pinyin_sequence, _pinyin_segmentation);

    return 0;
}

std::string ShuangpinDictionary::get_quanpin() const
{

    string quanpin_str = ShuangpinUtil::convert_seg_shuangpin_to_seg_complete_pinyin(_pinyin_segmentation, profile_);
    quanpin_str.erase(std::remove(quanpin_str.begin(), quanpin_str.end(), '\''), quanpin_str.end());
    return quanpin_str;
}

std::string ShuangpinDictionary::get_quanpin_seg() const
{
    string quanpin_str = ShuangpinUtil::convert_seg_shuangpin_to_seg_complete_pinyin(_pinyin_segmentation, profile_);
    return quanpin_str;
}

vector<ShuangpinDictionary::WordItem> ShuangpinDictionary::generate_for_creating_word(const string code)
{
    return select_complete_data(quanpin_db_, build_quanpin_sql_for_creating_word(code));
}

int ShuangpinDictionary::create_word(string pinyin, string word)
{
    return create_word_from_quanpin(shuangpin::normalize_input_with_delimiters(pinyin, profile_), std::move(word));
}

int ShuangpinDictionary::create_word_from_quanpin(string pinyin, string word)
{
    const auto segments = quanpin::split_segments(pinyin);
    const size_t han_count = CommonUtils::count_han_chars(word);
    if (segments.empty() || segments.size() != han_count ||
        std::any_of(segments.begin(), segments.end(), [](const std::string &segment) {
            return segment.empty() || !quanpin::is_complete_pinyin_input(segment);
        }))
    {
        return ERROR_CODE;
    }

    pinyin = quanpin::join_segments(segments);
    const string jp = quanpin::segments_to_jianpin(segments);
    if (!do_validate(pinyin, jp, word))
    {
        return ERROR_CODE;
    }
    const std::string table = quanpin::build_table_name(segments);
    if (table.empty())
    {
        return ERROR_CODE;
    }
    if (check_quanpin_word_exists(table, pinyin, word))
    {
        return OK;
    }
    if (insert_quanpin_word_row(table, pinyin, jp, word) != OK)
    {
        return ERROR_CODE;
    }
    (void)user_dictionary::record_user_insert(metasequoia::path_to_utf8(paths_.user(metasequoia::assets::user_journal)),
                                              user_dictionary::DictionaryKind::Pinyin, pinyin, word, 10000);
    /* 插入新词之后要清理缓存 */
    reset_cache();
    return OK;
}

int ShuangpinDictionary::update_data(sqlite3 *target_db, const std::string &sql_str)
{
    if (target_db == nullptr || sql_str.empty())
    {
        return ERROR_CODE;
    }
    char *errmsg = nullptr;
    int exit = sqlite3_exec(target_db, sql_str.c_str(), nullptr, nullptr, &errmsg);
    if (exit != SQLITE_OK)
    {
        (void)0;
        sqlite3_free(errmsg);
        return ERROR_CODE;
    }
    return OK;
}

int ShuangpinDictionary::delete_data(sqlite3 *target_db, const std::string &sql_str)
{
    if (target_db == nullptr || sql_str.empty())
    {
        return ERROR_CODE;
    }
    char *errmsg = nullptr;
    int exit = sqlite3_exec(target_db, sql_str.c_str(), nullptr, nullptr, &errmsg);
    if (exit != SQLITE_OK)
    {
        (void)0;
        sqlite3_free(errmsg);
        return ERROR_CODE;
    }
    return OK;
}

int ShuangpinDictionary::update_weight_by_word(string word)
{
    return update_weight_by_pinyin_and_word(get_quanpin(), std::move(word));
}

int ShuangpinDictionary::update_weight_by_pinyin_and_word(string pinyin, string word)
{
    const auto direct_cuts = quanpin::cut_pinyin_by_mode(remove_delimiters(pinyin), "correction", true);
    // 只有“完整合法拼读”的直切才可信：correction 模式的 greedy 后备允许单声母
    // 等不完整段，会把双拼原始串（如 qbtmuo → q'b't'mu'o）切成恰好能拼回原串
    // 的碎片，导致归一化被跳过、置顶更新落在错误 key 上静默失败（0 行更新
    // 仍返回 OK）。完整拼读检查与 delete 路径的段数-字数比对语义一致。
    if (direct_cuts.empty() || !quanpin::has_only_complete_pinyin_segments(direct_cuts.front()) ||
        remove_delimiters(quanpin::join_segments(direct_cuts.front())) != remove_delimiters(pinyin))
    {
        pinyin = normalize_shuangpin_to_quanpin_input(pinyin);
    }
    const auto cuts = quanpin::cut_pinyin_by_mode(remove_delimiters(pinyin), "correction", true);
    if (cuts.empty())
        return ERROR_CODE;
    auto segments = cuts.front();
    const size_t han_count = CommonUtils::count_han_chars(word);
    if (segments.size() > han_count)
        segments.resize(han_count);
    const std::string normalized = quanpin::join_segments(segments);
    const std::string jp = quanpin::segments_to_jianpin(segments);
    if (!do_validate(normalized, jp, word))
    {
        return ERROR_CODE;
    }
    const std::string table = quanpin::build_table_name(segments);
    if (bump_quanpin_word_weight(table, normalized, word) != OK)
    {
        return ERROR_CODE;
    }
    (void)user_dictionary::record_pinyin_upsert_from_database(
        quanpin_db_path_, normalized, word, metasequoia::path_to_utf8(paths_.user(metasequoia::assets::user_journal)));
    reset_cache();
    return OK;
}

int ShuangpinDictionary::delete_by_pinyin_and_word(string pinyin, string word)
{
    const auto direct_cuts = quanpin::cut_pinyin_by_mode(remove_delimiters(pinyin), "correction", true);
    const auto normalized_shuangpin = normalize_shuangpin_to_quanpin_input(pinyin);
    const auto shuangpin_cuts = quanpin::cut_pinyin_by_mode(normalized_shuangpin, "correction", true);
    const size_t han_count = CommonUtils::count_han_chars(word);
    const bool direct_key_matches_word = !direct_cuts.empty() && direct_cuts.front().size() == han_count;
    const bool shuangpin_key_matches_word = !shuangpin_cuts.empty() && shuangpin_cuts.front().size() == han_count;
    if ((!direct_key_matches_word && shuangpin_key_matches_word) ||
        (direct_cuts.empty() ||
         remove_delimiters(quanpin::join_segments(direct_cuts.front())) != remove_delimiters(pinyin)))
    {
        pinyin = normalized_shuangpin;
    }
    const auto cuts = quanpin::cut_pinyin_by_mode(remove_delimiters(pinyin), "correction", true);
    if (cuts.empty())
        return ERROR_CODE;
    const std::string normalized = quanpin::join_segments(cuts.front());
    if (!user_dictionary::delete_dictionary_candidate(
            quanpin_db_path_, metasequoia::path_to_utf8(paths_.user(metasequoia::assets::user_journal)),
            user_dictionary::DictionaryKind::Pinyin, normalized, word))
        return ERROR_CODE;
    reset_cache();
    return OK;
}

// generate_with_seg_pinyin

ShuangpinDictionary::~ShuangpinDictionary()
{
    quanpin_statement_cache_.clear();
    if (quanpin_db_ != nullptr)
    {
        sqlite3_close(quanpin_db_);
        quanpin_db_ = nullptr;
    }
}

vector<ShuangpinDictionary::WordItem> ShuangpinDictionary::query_from_quanpin_database(
    const std::string &pinyin_sequence, const std::string &pinyin_segmentation)
{
    if (quanpin_db_ == nullptr || pinyin_segmentation.empty())
    {
        return {};
    }

    const std::string quanpin_segmentation =
        ShuangpinUtil::convert_seg_shuangpin_to_seg_complete_pinyin(pinyin_segmentation, profile_);
    const auto segments = quanpin::split_segments(quanpin_segmentation);
    if (segments.empty())
    {
        return {};
    }

    std::vector<WordItem> candidate_list;
    try
    {
        const auto flat_items = quanpin::query_segments_keyed_flat(segments, quanpin_db_, quanpin_statement_cache_,
                                                                   INT_MAX, quanpin::QuerySource::Shuangpin);
        candidate_list.reserve(flat_items.size());
        for (const auto &item : flat_items)
        {
            candidate_list.emplace_back(pinyin_sequence, item.value, item.weight, CandidateSource::Database, item.key);
        }
    }
    catch (const std::exception &)
    {
        (void)0;
    }

    return candidate_list;
}

std::optional<WordItem> ShuangpinDictionary::find_candidate(const std::string &key, const std::string &value)
{
    const std::string table = quanpin::build_table_name(quanpin::split_segments(key));
    if (!quanpin_db_ || table.empty())
        return std::nullopt;
    sqlite3_stmt *stmt = nullptr;
    const std::string sql = "SELECT weight FROM \"" + table + "\" WHERE key=?1 AND value=?2 LIMIT 1";
    if (sqlite3_prepare_v2(quanpin_db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
        return std::nullopt;
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> guard(stmt, sqlite3_finalize);
    if (sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_step(stmt) != SQLITE_ROW)
        return std::nullopt;
    return WordItem(key, value, sqlite3_column_int64(stmt, 0), CandidateSource::Database, key);
}

vector<ShuangpinDictionary::WordItem> ShuangpinDictionary::query_initial_from_quanpin_database(const std::string &code,
                                                                                               int limit)
{
    if (quanpin_db_ == nullptr || code.size() != 1 || code.front() < 'a' || code.front() > 'z')
    {
        return {};
    }

    const std::string initial = ShuangpinUtil::convert_seg_shuangpin_to_seg_complete_pinyin(code, profile_);
    const auto rows = quanpin::query_initial(quanpin_db_, initial, limit);

    vector<WordItem> candidate_list;
    candidate_list.reserve(rows.size());
    for (const auto &item : rows)
    {
        candidate_list.emplace_back(code, item.value, item.weight, CandidateSource::Database, item.key);
    }
    return candidate_list;
}

vector<ShuangpinDictionary::WordItem> ShuangpinDictionary::select_complete_data(sqlite3 *target_db,
                                                                                const std::string &sql_str)
{
    vector<ShuangpinDictionary::WordItem> candidateList;
    if (target_db == nullptr || sql_str.empty())
    {
        return candidateList;
    }
    sqlite3_stmt *stmt = nullptr;
    int exit = sqlite3_prepare_v2(target_db, sql_str.c_str(), -1, &stmt, 0);
    if (exit != SQLITE_OK)
    {
        if (stmt != nullptr)
        {
            sqlite3_finalize(stmt);
        }
        return candidateList;
    }
    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        const std::string key = column_text_or_empty(stmt, 0);
        const std::string value = column_text_or_empty(stmt, 2);
        candidateList.emplace_back(key, value, sqlite3_column_int64(stmt, 3), CandidateSource::Database, key);
    }
    sqlite3_finalize(stmt);
    return candidateList;
}

int ShuangpinDictionary::check_data(sqlite3 *target_db, const std::string &sql_str)
{
    if (target_db == nullptr || sql_str.empty())
    {
        return false;
    }
    sqlite3_stmt *stmt = nullptr;
    int exit = sqlite3_prepare_v2(target_db, sql_str.c_str(), -1, &stmt, 0);
    if (exit != SQLITE_OK)
    {
        if (stmt != nullptr)
        {
            sqlite3_finalize(stmt);
        }
        return false;
    }
    bool exists = false;
    exit = sqlite3_step(stmt);
    if (exit == SQLITE_ROW)
    {
        exists = true;
    }
    sqlite3_finalize(stmt);
    return exists;
}

int ShuangpinDictionary::insert_data(sqlite3 *target_db, const std::string &sql_str)
{
    if (target_db == nullptr || sql_str.empty())
    {
        return ERROR_CODE;
    }
    char *errmsg = nullptr;
    int exit = sqlite3_exec(target_db, sql_str.c_str(), nullptr, nullptr, &errmsg);
    if (exit != SQLITE_OK)
    {
        (void)0;
        sqlite3_free(errmsg);
        return ERROR_CODE;
    }
    return OK;
}

bool ShuangpinDictionary::check_quanpin_word_exists(const std::string &table, const std::string &key,
                                                    const std::string &value)
{
    if (quanpin_db_ == nullptr || table.empty())
    {
        return false;
    }
    const std::string sql = "SELECT 1 FROM \"" + table + "\" WHERE key = ?1 AND value = ?2 LIMIT 1";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(quanpin_db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
    {
        if (stmt != nullptr)
        {
            sqlite3_finalize(stmt);
        }
        return false;
    }
    const bool exists = sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
                        sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
                        sqlite3_step(stmt) == SQLITE_ROW;
    sqlite3_finalize(stmt);
    return exists;
}

int ShuangpinDictionary::insert_quanpin_word_row(const std::string &table, const std::string &key,
                                                 const std::string &jp, const std::string &value)
{
    if (quanpin_db_ == nullptr || table.empty())
    {
        return ERROR_CODE;
    }
    const std::string sql = "INSERT INTO \"" + table + "\" (key, jp, value, weight) VALUES (?1, ?2, ?3, ?4)";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(quanpin_db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
    {
        if (stmt != nullptr)
        {
            sqlite3_finalize(stmt);
        }
        return ERROR_CODE;
    }
    const bool ok = sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
                    sqlite3_bind_text(stmt, 2, jp.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
                    sqlite3_bind_text(stmt, 3, value.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
                    sqlite3_bind_int64(stmt, 4, 10000) == SQLITE_OK && sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok ? OK : ERROR_CODE;
}

int ShuangpinDictionary::bump_quanpin_word_weight(const std::string &table, const std::string &key,
                                                  const std::string &value)
{
    if (quanpin_db_ == nullptr || table.empty())
    {
        return ERROR_CODE;
    }
    const std::string max_sql = "SELECT MAX(weight) FROM \"" + table + "\" WHERE key = ?1";
    sqlite3_stmt *max_stmt = nullptr;
    if (sqlite3_prepare_v2(quanpin_db_, max_sql.c_str(), -1, &max_stmt, nullptr) != SQLITE_OK)
    {
        if (max_stmt != nullptr)
        {
            sqlite3_finalize(max_stmt);
        }
        return ERROR_CODE;
    }
    std::int64_t new_weight = 1;
    bool queried = false;
    if (sqlite3_bind_text(max_stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_step(max_stmt) == SQLITE_ROW)
    {
        queried = true;
        if (sqlite3_column_type(max_stmt, 0) != SQLITE_NULL)
        {
            const std::int64_t max_weight = sqlite3_column_int64(max_stmt, 0);
            if (max_weight >= kManagedWeightCeiling)
            {
                new_weight = kManagedWeightCeiling;
            }
            else if (max_weight < 0)
            {
                new_weight = 1;
            }
            else
            {
                new_weight = max_weight + 1;
            }
        }
    }
    sqlite3_finalize(max_stmt);
    if (!queried)
    {
        return ERROR_CODE;
    }

    const std::string update_sql = "UPDATE \"" + table + "\" SET weight = ?1 WHERE key = ?2 AND value = ?3";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(quanpin_db_, update_sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
    {
        if (stmt != nullptr)
        {
            sqlite3_finalize(stmt);
        }
        return ERROR_CODE;
    }
    const bool ok = sqlite3_bind_int64(stmt, 1, new_weight) == SQLITE_OK &&
                    sqlite3_bind_text(stmt, 2, key.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
                    sqlite3_bind_text(stmt, 3, value.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK &&
                    sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok ? OK : ERROR_CODE;
}

std::string ShuangpinDictionary::normalize_shuangpin_to_quanpin_segmentation(const std::string &pinyin) const
{
    if (pinyin.empty())
    {
        return {};
    }

    return shuangpin::normalize_input_with_delimiters(pinyin, profile_);
}

std::string ShuangpinDictionary::normalize_shuangpin_to_quanpin_input(const std::string &pinyin) const
{
    return remove_delimiters(normalize_shuangpin_to_quanpin_segmentation(pinyin));
}

std::string ShuangpinDictionary::build_quanpin_sql_for_creating_word(const std::string &pinyin) const
{
    const std::string normalized = normalize_shuangpin_to_quanpin_input(pinyin);
    const auto cuts = quanpin::cut_pinyin_by_mode(normalized, "correction", true);
    if (cuts.empty())
    {
        return "";
    }

    std::string sql;
    for (size_t i = 1; i <= cuts.front().size(); ++i)
    {
        std::vector<std::string> partial(cuts.front().begin(), cuts.front().begin() + i);
        const std::string key = quanpin::join_segments(partial);
        const std::string table = quanpin::build_table_name(partial);
        const std::string each =
            fmt::format("select * from(select * from {} where key = '{}' order by weight desc)", table, key);
        sql = sql.empty() ? each : each + " union all " + sql;
    }
    return sql;
}

std::string ShuangpinDictionary::build_quanpin_sql_for_checking_word(const std::string &key,
                                                                     const std::string &value) const
{
    const auto cuts = quanpin::cut_pinyin_by_mode(key, "correction", true);
    if (cuts.empty())
    {
        return "";
    }
    const std::string table = quanpin::build_table_name(cuts.front());
    return fmt::format("select 1 from {} where key = '{}' and value = '{}';", table, escape_sql_text(key),
                       escape_sql_text(value));
}

std::string ShuangpinDictionary::build_quanpin_sql_for_inserting_word(const std::string &key, const std::string &jp,
                                                                      const std::string &value) const
{
    const auto cuts = quanpin::cut_pinyin_by_mode(key, "correction", true);
    if (cuts.empty())
    {
        return "";
    }
    const std::string table = quanpin::build_table_name(cuts.front());
    return fmt::format("insert into {} (key, jp, value, weight) values ('{}', '{}', '{}', '{}');", table,
                       escape_sql_text(key), escape_sql_text(jp), escape_sql_text(value), 10000);
}

std::string ShuangpinDictionary::build_quanpin_sql_for_updating_word(const std::string &word) const
{
    return build_quanpin_sql_for_updating_word(get_quanpin(), word);
}

std::string ShuangpinDictionary::build_quanpin_sql_for_updating_word(std::string pinyin, const std::string &word) const
{
    // 调用方约定传入 canonical 全拼（update_weight 已归一化；get_quanpin 本身就
    // 是全拼）。这里不能再过 normalize_shuangpin_to_quanpin_input：双拼 profile
    // 会把它当作双拼码重切，qin'tian'shuo 被搧成 qi'n'ti'an'sang'shuo，UPDATE
    // 永远落在错误 key 上静默失败（0 行更新仍返回 OK）。
    const auto cuts = quanpin::cut_pinyin_by_mode(remove_delimiters(pinyin), "correction", true);
    if (cuts.empty())
    {
        return "";
    }

    size_t han_cnt = CommonUtils::count_han_chars(word);
    auto segments = cuts.front();
    if (segments.size() > han_cnt)
    {
        segments.resize(han_cnt);
    }

    pinyin = quanpin::join_segments(segments);
    const std::string jp = quanpin::segments_to_jianpin(segments);
    if (!do_validate(pinyin, jp, word))
    {
        return "";
    }

    const std::string table = quanpin::build_table_name(segments);
    return fmt::format("update {0} set weight = ( select MAX(weight) + 1 from {0} AS sub where sub.key = '{1}') "
                       "where key = '{1}' and value = '{2}';",
                       table, escape_sql_text(pinyin), escape_sql_text(word));
}

std::string ShuangpinDictionary::build_quanpin_sql_for_deleting_canonical_word(const std::string &canonical_pinyin,
                                                                               const std::string &word) const
{
    const auto cuts = quanpin::cut_pinyin_by_mode(canonical_pinyin, "correction", true);
    if (cuts.empty())
    {
        return "";
    }

    const std::string normalized = quanpin::join_segments(cuts.front());
    const std::string jp = quanpin::segments_to_jianpin(cuts.front());
    if (!do_validate(normalized, jp, word))
    {
        return "";
    }

    return fmt::format("delete from {} where key = '{}' and value = '{}';", quanpin::build_table_name(cuts.front()),
                       escape_sql_text(normalized), escape_sql_text(word));
}

bool ShuangpinDictionary::do_validate(string key, string jp, string value) const
{
    const std::string pure_key = remove_delimiters(key);
    if (pure_key.empty())
    {
        return false;
    }

    const size_t han_count = CommonUtils::count_han_chars(value);
    if (jp.size() != han_count)
    {
        return false;
    }

    const auto cuts = quanpin::cut_pinyin_by_mode(pure_key, "correction", true);
    if (!cuts.empty())
    {
        return cuts.front().size() == han_count;
    }

    return pure_key.size() % 2 == 0 && pure_key.size() == han_count * 2;
}

void ShuangpinDictionary::reset_state()
{
    _is_full_help_mode = false;
    _help_mode_raw_pos = 0;
    _kb_input_sequence.clear();
    _pinyin_sequence = "";
    _pinyin_sequence_with_cases = "";
    _pure_pinyin_sequence = "";
    _pinyin_segmentation = "";
    _help_codes_sequence.fill(0);
    _cur_candidate_list.clear();
    _cur_page_candidate_list.clear();
}

void ShuangpinDictionary::reset_cache()
{
    _cached_buffer.clear();
    _cached_buffer_series.clear();
}

void ShuangpinDictionary::set_fuzzy_pinyin(metasequoia::FuzzyPinyinOptions options)
{
    if (fuzzy_pinyin_.rules == options.rules)
    {
        return;
    }
    fuzzy_pinyin_ = options;
    reset_cache();
}

quanpin::WordLatticeLookup ShuangpinDictionary::lattice_lookup(int limit)
{
    return quanpin::make_lattice_db_lookup(quanpin_db_, quanpin_statement_cache_, limit, fuzzy_pinyin_);
}

void ShuangpinDictionary::reset_sentence_cache()
{
    _cached_buffer_series.clear();
}

void ShuangpinDictionary::set_sentence_association(const SentenceAssociationOptions &options)
{
    if (sentence_association_ == options)
    {
        return;
    }
    sentence_association_ = options;
    reset_cache();
}

void ShuangpinDictionary::reset_cache_if_database_changed()
{
    if (quanpin_db_ == nullptr)
    {
        return;
    }
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(quanpin_db_, "PRAGMA data_version", -1, &statement, nullptr) != SQLITE_OK)
    {
        return;
    }
    if (sqlite3_step(statement) != SQLITE_ROW)
    {
        sqlite3_finalize(statement);
        return;
    }
    const sqlite3_int64 current_version = sqlite3_column_int64(statement, 0);
    sqlite3_finalize(statement);
    if (data_version_ >= 0 && current_version != data_version_)
    {
        reset_cache();
    }
    data_version_ = current_version;
}

bool ShuangpinDictionary::is_all_complete_pinyin()
{
    bool res = ShuangpinUtil::is_all_complete_pinyin(_pinyin_sequence, _pinyin_segmentation);
    return res;
}

bool ShuangpinDictionary::is_all_complete_pure_pinyin()
{
    bool res = ShuangpinUtil::is_all_complete_pinyin( //
        _pure_pinyin_sequence,                        //
        ShuangpinUtil::pinyin_segmentation(_pure_pinyin_sequence, profile_));
    return res;
}

std::string ShuangpinDictionary::get_pinyin_segmentation_with_cases()
{
    string res;
    int index = 0;

    if (_pinyin_segmentation.empty() || _pinyin_sequence_with_cases.empty())
        return res;

    string extracted_pinyin = "";
    for (size_t i = 0; i < _pinyin_segmentation.size(); ++i)
    {
        if (_pinyin_segmentation[i] == '\'')
        {
            continue;
        }
        else
        {
            extracted_pinyin += _pinyin_segmentation[i];
        }
    }

    if (extracted_pinyin != boost::algorithm::to_lower_copy(_pinyin_sequence_with_cases))
    {
        return res;
    }

    for (size_t i = 0; i < _pinyin_segmentation.size(); ++i)
    {
        if (_pinyin_segmentation[i] == '\'')
        {
            res += _pinyin_segmentation[i];
            continue;
        }
        else
        {
            if (_pinyin_segmentation[i] == _pinyin_sequence_with_cases[index])
            {
                res += _pinyin_segmentation[i];
            }
            else if (_pinyin_segmentation[i] == _pinyin_sequence_with_cases[index] + ('a' - 'A'))
            {
                res += _pinyin_sequence_with_cases[index];
            }
        }
        index += 1;
    }

    return res;
}
