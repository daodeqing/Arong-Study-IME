#pragma once

#include "../core/fuzzy_pinyin_options.h"
#include "word_lattice.h"

#include <sqlite3.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace quanpin
{

using Segments = std::vector<std::string>;
using QueryItem = std::pair<std::string, std::int64_t>;

struct KeyedQueryItem
{
    std::string key;
    std::string value;
    std::int64_t weight = 0;
};

enum class QuerySource
{
    Quanpin,
    Shuangpin,
};

struct QueryResultEntry
{
    Segments segments;
    std::string key;
    std::string table;
    std::vector<QueryItem> items;
};

struct QueryResult
{
    std::string pinyin;
    std::string mode;
    std::vector<QueryResultEntry> results;
};

Segments cut_pinyin_greedy(const std::string &pinyin, bool intact_only = false);
// include_correction_aliases gates the hand-mistake alias layer (transposition
// shapes, extra/missing letters) on the autocorrect switch; false keeps only the
// ü normalization (jv -> ju). It is deliberately required: every caller must
// decide whether its cut follows the switch (quanpin callers derive it with
// correction_aliases_enabled), otherwise its keys drift from the query's cut.
// Greedy mode ignores it.
std::vector<Segments> cut_pinyin_by_mode(const std::string &pinyin, const std::string &mode,
                                         bool include_correction_aliases);
Segments split_segments(const std::string &segmentation);
std::string join_segments(const Segments &segments, const std::string &delimiter = "'");
std::string build_table_name(const Segments &segments);
std::string segments_to_jianpin(const Segments &segments);
std::string get_default_db_path();
// Busy timeout for every read connection to the pinyin dictionary. Writes hold
// the lock only for a commit, so a 5-second timeout prevents transient SQLITE_BUSY
// failures during concurrent learning writes or antivirus scans.
constexpr int kDictionaryBusyTimeoutMs = 5000;

// Bounded LRU cache of prepared SQLite statements for a single sqlite3* connection.
// Prevents unbounded memory growth from dynamic IN-clause queries while finalizing
// evicted statements cleanly.
class StatementCache
{
  public:
    static constexpr std::size_t kDefaultCapacity = 128;

    explicit StatementCache(std::size_t max_entries = kDefaultCapacity) : max_entries_(max_entries)
    {
    }

    ~StatementCache()
    {
        clear();
    }

    StatementCache(const StatementCache &) = delete;
    StatementCache &operator=(const StatementCache &) = delete;

    sqlite3_stmt *get_or_prepare(sqlite3 *db, const std::string &sql)
    {
        if (db == nullptr || sql.empty())
        {
            return nullptr;
        }
        auto it = index_.find(sql);
        if (it != index_.end())
        {
            lru_.splice(lru_.begin(), lru_, it->second);
            sqlite3_stmt *stmt = it->second->second;
            sqlite3_reset(stmt);
            sqlite3_clear_bindings(stmt);
            return stmt;
        }
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
        {
            if (stmt != nullptr)
            {
                sqlite3_finalize(stmt);
            }
            return nullptr;
        }
        if (max_entries_ > 0 && lru_.size() >= max_entries_)
        {
            const auto &oldest = lru_.back();
            if (oldest.second != nullptr)
            {
                sqlite3_finalize(oldest.second);
            }
            index_.erase(oldest.first);
            lru_.pop_back();
        }
        lru_.emplace_front(sql, stmt);
        index_.emplace(lru_.front().first, lru_.begin());
        return stmt;
    }

    void clear()
    {
        for (auto &[sql, stmt] : lru_)
        {
            if (stmt != nullptr)
            {
                sqlite3_finalize(stmt);
            }
        }
        index_.clear();
        lru_.clear();
    }

    std::size_t size() const
    {
        return lru_.size();
    }

    std::size_t capacity() const
    {
        return max_entries_;
    }

  private:
    using Entry = std::pair<std::string, sqlite3_stmt *>;
    std::size_t max_entries_ = kDefaultCapacity;
    std::list<Entry> lru_;
    std::unordered_map<std::string, std::list<Entry>::iterator> index_;
};

void configure_dictionary_connection(sqlite3 *db);
void warm_up(sqlite3 *db, StatementCache &statement_cache);
std::vector<KeyedQueryItem> query_initial(sqlite3 *db, const std::string &prefix, int limit);
std::vector<KeyedQueryItem> query_initial(sqlite3 *db, StatementCache &statement_cache, const std::string &prefix,
                                          int limit);
QueryResult query_words(const std::string &pinyin, const std::string &db_path, const std::string &mode = "greedy",
                        int limit = 8);
QueryResult query_segments(const Segments &segments, const std::string &db_path, int limit = 8,
                           QuerySource source = QuerySource::Quanpin);
std::vector<QueryItem> query_words_flat(const std::string &pinyin, const std::string &db_path,
                                        const std::string &mode = "greedy", int limit = 8);
std::vector<QueryItem> query_segments_flat(const Segments &segments, const std::string &db_path, int limit = 8,
                                           QuerySource source = QuerySource::Quanpin);
std::vector<QueryItem> query_segments_flat(const Segments &segments, sqlite3 *db, StatementCache &statement_cache,
                                           int limit = 8, QuerySource source = QuerySource::Quanpin);
std::vector<KeyedQueryItem> query_segments_keyed_flat(const Segments &segments, const std::string &db_path,
                                                      int limit = 8, QuerySource source = QuerySource::Quanpin);
std::vector<KeyedQueryItem> query_segments_keyed_flat(const Segments &segments, sqlite3 *db,
                                                      StatementCache &statement_cache, int limit = 8,
                                                      QuerySource source = QuerySource::Quanpin);
std::vector<KeyedQueryItem> query_exact_segmentations_keyed_flat(const std::vector<Segments> &segmentations,
                                                                 sqlite3 *db, StatementCache &statement_cache,
                                                                 int limit = 128);

// 词格的跨度查询：只返回键与跨度完全相等的行，没有前缀区间与简拼降级——整句
// 联想出来的每个词，读音都必须精确对上用户敲的那段拼音。因此也不需要 QuerySource：
// 区分全拼/双拼的只有简拼那几级。
// 开着模糊音时同时收跨度的模糊变体：行的 key 是词库里的真实读音，每个与敲出读音不同的音节
// 在 penalty 上记一份 kFuzzyLatticePenaltyLog。整句的 canonical_pinyin 因此落在真实读音上，
// 选中后造词不会把错音写进词库。
WordLatticeLookup make_lattice_db_lookup(sqlite3 *db, StatementCache &statement_cache, int span_limit,
                                         metasequoia::FuzzyPinyinOptions fuzzy = {});

} // namespace quanpin
