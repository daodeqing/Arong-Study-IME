#include "common/json.h"
#include "common/string_utils.h"
#include "contracts/assets/assets.h"
#include "core/data_path.h"
#include "core/input_session.h"
#include "core/runtime_paths.h"
#include "english/english_dictionary.h"
#include "quanpin/quanpin_dictionary.h"
#include "quanpin/quanpin_query.h"
#include "shuangpin/shuangpin_dictionary.h"
#include "shuangpin/shuangpin_profile.h"
#include "shuangpin/shuangpin_utils.h"
#include "test_directory_cleanup.h"
#include "user_dictionary/user_dictionary_journal.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{

void require(bool condition, const std::string &message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
}

void exec_sql(const std::filesystem::path &path, const char *sql)
{
    sqlite3 *db = nullptr;
    require(sqlite3_open_v2(metasequoia::path_to_utf8(path).c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                            nullptr) == SQLITE_OK,
            "Failed to open SQLite fixture");
    const int status = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
    sqlite3_close(db);
    require(status == SQLITE_OK, std::string("Fixture SQL failed: ") + sql);
}

std::int64_t query_int64(const std::filesystem::path &path, const char *sql)
{
    sqlite3 *db = nullptr;
    require(sqlite3_open_v2(metasequoia::path_to_utf8(path).c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK,
            "Failed to open SQLite fixture for read");
    sqlite3_stmt *stmt = nullptr;
    require(sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK, "Failed to prepare query_int64");
    require(sqlite3_step(stmt) == SQLITE_ROW, "query_int64 returned no row");
    const std::int64_t value = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return value;
}

void test_json_hardening()
{
    // Deep JSON nesting must fail with ParseError instead of stack overflow.
    {
        std::string deep_arr(100, '[');
        deep_arr.append(100, ']');
        bool threw = false;
        try
        {
            (void)metasequoia::json::parse(deep_arr);
        }
        catch (const metasequoia::json::ParseError &)
        {
            threw = true;
        }
        require(threw, "Deeply nested JSON array must throw ParseError");

        std::string deep_obj;
        for (int i = 0; i < 80; ++i)
        {
            deep_obj += "{\"a\":";
        }
        deep_obj += "1";
        deep_obj.append(80, '}');
        threw = false;
        try
        {
            (void)metasequoia::json::parse(deep_obj);
        }
        catch (const metasequoia::json::ParseError &)
        {
            threw = true;
        }
        require(threw, "Deeply nested JSON object must throw ParseError");

        std::string ok_arr(32, '[');
        ok_arr.append(32, ']');
        require(metasequoia::json::parse(ok_arr).is_array(), "Reasonable JSON nesting depth 32 should parse");

        for (const char *bad_num : {"1.2.3", "1e9999", "--1"})
        {
            threw = false;
            try
            {
                (void)metasequoia::json::parse(bad_num);
            }
            catch (const metasequoia::json::ParseError &)
            {
                threw = true;
            }
            require(threw, std::string("Malformed JSON number should throw ParseError: ") + bad_num);
        }
    }
}

void test_utf_and_text_utils()
{
    const std::string truncated_utf8 = "\xE4\xB8";
    const std::string invalid_utf8 = "\xFF\xFE\xC0\xAF\xE4\xBD\xA0";
    require(CommonUtils::get_first_han_char(truncated_utf8).empty(), "Truncated UTF-8 should not throw");
    require(CommonUtils::get_first_han_char(invalid_utf8) == "\xE4\xBD\xA0",
            "Invalid prefix bytes should still yield following valid Han char");
    require(CommonUtils::get_last_han_char(invalid_utf8) == "\xE4\xBD\xA0",
            "get_last_han_char failed on invalid UTF-8");
    require(CommonUtils::count_utf8_chars(truncated_utf8) == 2, "count_utf8_chars must not throw on truncated UTF-8");

    // P1-21: count_han_chars counts only Han code points, not ASCII.
    require(CommonUtils::count_han_chars("AI\xE5\x8A\xA9\xE6\x89\x8B"
                                         "123") == 2,
            "count_han_chars must count only Han code points");
    require(CommonUtils::count_han_chars("hello123") == 0, "ASCII string has 0 Han chars");
    require(CommonUtils::count_utf8_chars("AI\xE5\x8A\xA9\xE6\x89\x8B"
                                          "123") == 7,
            "count_utf8_chars mismatch");

    // P0-15 + P1-21 in ShuangpinUtil.
    require(ShuangpinUtil::count_utf8_chars(truncated_utf8) == 2, "ShuangpinUtil::count_utf8_chars must not throw");
    const std::string seg = ShuangpinUtil::pinyin_segmentation("ni'", GetXiaoheShuangpinProfile());
    require(!seg.empty() && seg.back() != '\'', "pinyin_segmentation must strip trailing apostrophe");

    // P0-15 + P2-6 in CommonUtils::string_to_wstring / wstring_to_string (including non-BMP & lone surrogates).
    (void)CommonUtils::string_to_wstring(truncated_utf8);
    (void)CommonUtils::string_to_wstring(invalid_utf8);
    const std::wstring lone_high(1, static_cast<wchar_t>(0xD83D));
    require(!CommonUtils::wstring_to_string(lone_high).empty(), "Lone high surrogate must not throw");
    const std::string emoji = "\xF0\x9F\x98\x80"; // U+1F600
    require(CommonUtils::wstring_to_string(CommonUtils::string_to_wstring(emoji)) == emoji,
            "Non-BMP UTF-8 <-> wstring round-trip failed");
}

void test_sqlite_hardening(const std::filesystem::path &root)
{
    const auto dir = root / "sqlite";
    std::filesystem::create_directories(dir);

    // 1. Non-existent msime.db must NOT create a 0-byte file on disk.
    {
        const auto missing_dir = dir / "missing";
        std::filesystem::create_directories(missing_dir);
        const metasequoia::RuntimePaths paths{missing_dir, missing_dir, missing_dir / "cache", missing_dir};
        QuanpinDictionary qp({}, paths);
        ShuangpinDictionary sp(GetXiaoheShuangpinProfile(), paths);
        require(!std::filesystem::exists(missing_dir / metasequoia::assets::main_dictionary),
                "Opening missing dictionary must not create 0-byte msime.db");
    }

    // 2. Empty SQLite DB (missing tables) must not crash ShuangpinDictionary/QuanpinDictionary.
    {
        const auto empty_dir = dir / "empty";
        std::filesystem::create_directories(empty_dir);
        exec_sql(empty_dir / metasequoia::assets::main_dictionary, "CREATE TABLE dummy(id INTEGER);");
        const metasequoia::RuntimePaths paths{empty_dir, empty_dir, empty_dir / "cache", empty_dir};
        QuanpinDictionary qp({}, paths);
        (void)qp.query("nihao");
        require(qp.create_word("nihao", "\xE4\xBD\xA0\xE5\xA5\xBD") == QuanpinDictionary::ERROR_CODE,
                "Quanpin create_word on missing table should return ERROR_CODE");
        ShuangpinDictionary sp(GetXiaoheShuangpinProfile(), paths);
        require(sp.create_word_from_quanpin("ni'hao", "\xE4\xBD\xA0\xE5\xA5\xBD") == ShuangpinDictionary::ERROR_CODE,
                "Shuangpin create_word on missing table should return ERROR_CODE");
        require(sp.update_weight_by_pinyin_and_word("ni'hao", "\xE4\xBD\xA0\xE5\xA5\xBD") ==
                    ShuangpinDictionary::ERROR_CODE,
                "Shuangpin update_weight on missing table should return ERROR_CODE");
    }

    // 3. SQL NULL cells in fixed_candidate_positions & user_dictionary_operations must not crash.
    {
        const auto null_dir = dir / "nulls";
        std::filesystem::create_directories(null_dir);
        const auto main_db = null_dir / metasequoia::assets::main_dictionary;
        const auto eng_db = null_dir / metasequoia::assets::english_dictionary;
        const auto user_db = null_dir / metasequoia::assets::user_journal;
        exec_sql(main_db, "CREATE TABLE tbl_1_n(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                          "INSERT INTO tbl_1_n VALUES(NULL,NULL,NULL,10),('ni','n','\xE4\xBD\xA0',100000000);");
        exec_sql(user_db,
                 "CREATE TABLE fixed_candidate_positions(context_key TEXT,entry_key TEXT,value TEXT,position INTEGER);"
                 "INSERT INTO fixed_candidate_positions VALUES('ni',NULL,NULL,1);"
                 "CREATE TABLE user_dictionary_operations("
                 "dictionary TEXT,key TEXT,value TEXT,operation TEXT,weight INTEGER,display TEXT,"
                 "user_inserted INTEGER DEFAULT 0,weight_edited INTEGER DEFAULT 0,updated_at INTEGER DEFAULT 0);"
                 "INSERT INTO user_dictionary_operations(dictionary,key,value,operation,weight,display) "
                 "VALUES('pinyin','ni',NULL,'upsert',5,NULL);");
        std::vector<WordItem> items{WordItem("ni", "\xE4\xBD\xA0", 100)};
        user_dictionary::apply_fixed_positions(metasequoia::path_to_utf8(user_db), "ni", items, false);
        require(items.size() == 1, "apply_fixed_positions should survive NULL cells");
        (void)user_dictionary::replay(metasequoia::path_to_utf8(user_db), metasequoia::path_to_utf8(main_db),
                                      metasequoia::path_to_utf8(eng_db));

        // 4. Weight ceiling clamping in QuanpinDictionary & ShuangpinDictionary.
        const metasequoia::RuntimePaths paths{null_dir, null_dir, null_dir / "cache", null_dir};
        QuanpinDictionary qp({}, paths);
        require(qp.update_weight_by_pinyin_and_word("ni", "\xE4\xBD\xA0") == QuanpinDictionary::OK,
                "Quanpin update_weight at ceiling failed");
        require(query_int64(main_db, "SELECT weight FROM tbl_1_n WHERE key='ni'") <= 100000000LL,
                "Quanpin weight exceeded kManagedWeightCeiling");

        ShuangpinDictionary sp(GetXiaoheShuangpinProfile(), paths);
        require(sp.update_weight_by_pinyin_and_word("ni", "\xE4\xBD\xA0") == ShuangpinDictionary::OK,
                "Shuangpin update_weight at ceiling failed");
        require(query_int64(main_db, "SELECT weight FROM tbl_1_n WHERE key='ni'") <= 100000000LL,
                "Shuangpin weight exceeded kManagedWeightCeiling");
    }

    // 6. EnglishDictionary on older DB without gloss tables keeps db_ alive for word queries.
    {
        const auto old_eng = dir / "old_english.db";
        exec_sql(old_eng, "CREATE TABLE english_words(word TEXT COLLATE BINARY NOT NULL,display TEXT NOT NULL,"
                          "weight INTEGER NOT NULL DEFAULT 0,PRIMARY KEY(word,display)) WITHOUT ROWID;"
                          "INSERT INTO english_words VALUES('hello','Hello',100);");
        EnglishDictionary dict(metasequoia::path_to_utf8(old_eng), false);
        require(dict.query_chinese_gloss("hello").empty(), "Missing gloss table should return empty gloss");
        const auto rows = dict.query_prefix("hel", 5);
        require(rows.size() == 1 && rows[0].word == "Hello",
                "Missing gloss tables must not break subsequent EnglishDictionary prefix queries");
    }

    // 7. English weight clamping at kManagedWeightCeiling.
    {
        const auto eng_db = dir / "clamp_english.db";
        const auto user_db = dir / "clamp_user.db";
        require(EnglishDictionary::ensure_schema(metasequoia::path_to_utf8(eng_db)), "ensure_schema failed");
        exec_sql(eng_db, "INSERT INTO english_words VALUES('alpha','Alpha',100000000),('alpha','alpha',99999999);");
        const std::vector<WordItem> ordered{
            WordItem("alpha", "Alpha", 100000000, CandidateSource::EnglishDictionary),
            WordItem("alpha", "alpha", 99999999, CandidateSource::EnglishDictionary),
        };
        require(user_dictionary::adjust_english_candidate_ranking(metasequoia::path_to_utf8(eng_db),
                                                                  metasequoia::path_to_utf8(user_db), "english:alpha",
                                                                  ordered, "alpha", "alpha", "pin", 1, 1, true),
                "adjust_english_candidate_ranking at ceiling failed");
        require(query_int64(eng_db, "SELECT weight FROM english_words WHERE word='alpha' AND display='alpha'") <=
                    100000000LL,
                "English weight exceeded kManagedWeightCeiling");
    }

    // 8. StatementCache LRU capacity cap.
    {
        const auto cache_db = dir / "stmt_cache.db";
        exec_sql(cache_db, "CREATE TABLE t(x INTEGER);");
        sqlite3 *db = nullptr;
        require(sqlite3_open_v2(metasequoia::path_to_utf8(cache_db).c_str(), &db, SQLITE_OPEN_READONLY, nullptr) ==
                    SQLITE_OK,
                "Failed to open stmt_cache.db");
        quanpin::StatementCache cache(4);
        for (int i = 0; i < 10; ++i)
        {
            sqlite3_stmt *stmt = cache.get_or_prepare(db, "SELECT " + std::to_string(i));
            require(stmt != nullptr, "StatementCache::get_or_prepare failed");
        }
        require(cache.size() == 4, "StatementCache exceeded configured LRU capacity");
        cache.clear();
        sqlite3_close(db);
    }
}

void test_input_session_mid_caret(const std::filesystem::path &root)
{
    const auto dir = root / "mid_caret";
    std::filesystem::create_directories(dir);
    const auto main_db = dir / metasequoia::assets::main_dictionary;
    const auto eng_db = dir / metasequoia::assets::english_dictionary;
    const auto user_db = dir / metasequoia::assets::user_journal;

    exec_sql(main_db,
             "CREATE TABLE tbl_1_n(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
             "INSERT INTO tbl_1_n VALUES('ni','n','\xE4\xBD\xA0',200);"
             "CREATE TABLE tbl_1_h(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
             "INSERT INTO tbl_1_h VALUES('hao','h','\xE5\xA5\xBD',200);"
             "CREATE TABLE tbl_2_n(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
             "INSERT INTO tbl_2_n "
             "VALUES('ni''hao','nh','\xE4\xBD\xA0\xE5\xA5\xBD',200),('ni''hao','nh','\xE6\x8B\x9F\xE5\xA5\xBD',100);"
             "CREATE TABLE tbl_2_s(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
             "INSERT INTO tbl_2_s VALUES('shi''jie','sj','\xE4\xB8\x96\xE7\x95\x8C',200);");
    require(EnglishDictionary::ensure_schema(metasequoia::path_to_utf8(eng_db)), "English schema init failed");
    exec_sql(eng_db, "INSERT INTO english_words VALUES('nihao','Nihao',500);");

    const metasequoia::RuntimePaths paths{dir, dir, dir / "cache", dir};

    // 1. Mid-caret pinning must record under prefix context ("ni'hao"), not full ("ni'hao'shi'jie").
    {
        metasequoia::InputSession session(SchemeType::Quanpin, 0, false, true, paths);
        session.enable_fixed_positions();
        for (char c : std::string("nihaoshijie"))
        {
            (void)session.handle_character(c);
        }
        session.set_caret(5);
        session.recompute_candidates();
        const auto &cands = session.candidates();
        auto it = std::find_if(cands.begin(), cands.end(),
                               [](const WordItem &item) { return item.word == "\xE6\x8B\x9F\xE5\xA5\xBD"; });
        require(it != cands.end(), "Prefix candidate '拟好' missing at mid-caret");
        const std::size_t idx = static_cast<std::size_t>(it - cands.begin());
        require(session.set_candidate_position(idx, 1).handled, "set_candidate_position failed mid-caret");
        require(user_dictionary::is_fixed(metasequoia::path_to_utf8(user_db), "ni'hao", "ni'hao",
                                          "\xE6\x8B\x9F\xE5\xA5\xBD"),
                "Mid-caret pin was not stored under prefix key 'ni'hao'");
        require(!user_dictionary::is_fixed(metasequoia::path_to_utf8(user_db), "ni'hao'shi'jie", "ni'hao",
                                           "\xE6\x8B\x9F\xE5\xA5\xBD"),
                "Mid-caret pin leaked onto full composition key");
    }

    // 2. Mid-caret commit of non-Database EnglishDictionary candidate must retain suffix "shijie".
    {
        metasequoia::InputSession session(SchemeType::Quanpin, 0, false, true, paths);
        metasequoia::EnglishInputOptions en;
        en.mixed_candidates = true;
        session.set_english_input_options(en);
        for (char c : std::string("nihaoshijie"))
        {
            (void)session.handle_character(c);
        }
        session.set_caret(5);
        session.recompute_candidates();
        const auto &cands = session.candidates();
        auto it = std::find_if(cands.begin(), cands.end(), [](const WordItem &item) {
            return item.source == CandidateSource::EnglishDictionary && item.word == "Nihao";
        });
        require(it != cands.end(), "EnglishDictionary prefix candidate 'Nihao' missing at mid-caret");
        const auto res = session.select_candidate(static_cast<std::size_t>(it - cands.begin()));
        require(res.handled && res.commit == "Nihao", "Mid-caret English commit returned wrong text");
        require(session.has_composition() && session.get_pinyin_sequence() == "shijie",
                "Mid-caret English commit dropped pending suffix 'shijie'");
    }
}

int run_all()
{
    const auto suffix = std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count());
    const auto root = std::filesystem::temp_directory_path() / ("metasequoia-engine-hardening-" + suffix);
    std::filesystem::create_directories(root);
    metasequoia::test::ScopedDataDirectoryCleanup cleanup(root);

    test_json_hardening();
    test_utf_and_text_utils();
    test_sqlite_hardening(root);
    test_input_session_mid_caret(root);

    std::printf("Engine hardening regression tests passed.\n");
    return 0;
}

} // namespace

int main()
{
    try
    {
        return run_all();
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
    catch (...)
    {
        std::fprintf(stderr, "FAIL: unexpected exception\n");
        return 1;
    }
}
