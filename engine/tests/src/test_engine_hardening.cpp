#include "common/helpcode_utils.h"
#include "common/string_utils.h"
#include "contracts/assets/assets.h"
#include "core/data_path.h"
#include "core/input_session.h"
#include "core/pinyin_decoder.h"
#include "core/runtime_paths.h"
#include "core/sentence_association_options.h"
#include "english/english_dictionary.h"
#include "googlepinyinime-rev/src/include/pinyinime.h"
#include "neural/json.h"
#include "neural/neural_decoder.h"
#include "neural/rescore_worker.h"
#include "neural/sentence_model.h"
#include "ngram/octagram/octagram_gram.h"
#include "providers/wubi_candidate_provider.h"
#include "quanpin/quanpin_dictionary.h"
#include "quanpin/quanpin_query.h"
#include "shuangpin/shuangpin_dictionary.h"
#include "shuangpin/shuangpin_profile.h"
#include "shuangpin/shuangpin_utils.h"
#include "test_directory_cleanup.h"
#include "user_dictionary/user_dictionary_journal.h"

#include <sqlite3.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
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

void write_bytes(const std::filesystem::path &path, const std::vector<std::uint8_t> &bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    require(static_cast<bool>(out), "Unable to write test fixture: " + metasequoia::path_to_utf8(path));
    if (!bytes.empty())
    {
        out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    require(static_cast<bool>(out), "Failed writing test fixture bytes");
}

void append_u32_le(std::vector<std::uint8_t> &out, std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
}

void append_u64_le(std::vector<std::uint8_t> &out, std::uint64_t value)
{
    for (int shift = 0; shift < 64; shift += 8)
    {
        out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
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

void test_gram_db_hardening(const std::filesystem::path &root)
{
    const auto dir = root / "gram";
    std::filesystem::create_directories(dir);

    {
        gram::GramDb db;
        require(!db.open(dir / "missing.gram") && !db.valid(), "Missing .gram should fail cleanly");
    }

    auto expect_invalid_and_deletable = [&](const std::string &name, const std::vector<std::uint8_t> &data) {
        const auto file = dir / name;
        write_bytes(file, data);
        gram::GramDb db;
        require(!db.open(file), "Malformed .gram unexpectedly opened: " + name);
        require(!db.valid(), "Failed .gram left valid() true: " + name);
        // Must have released all handles/mappings so deletion works on Windows too.
        std::error_code ec;
        require(std::filesystem::remove(file, ec) && !ec,
                "Failed .gram leaked file handle / prevented deletion: " + name);
    };

    expect_invalid_and_deletable("empty.gram", {});
    expect_invalid_and_deletable("truncated.gram", std::vector<std::uint8_t>(20, 0));

    {
        std::vector<std::uint8_t> bad_magic(64, 0);
        const char *magic = "NotRimeGrammar";
        std::memcpy(bad_magic.data(), magic, 14);
        expect_invalid_and_deletable("bad_magic.gram", bad_magic);
    }

    auto make_gram = [](std::uint32_t array_size, std::int32_t offset, std::size_t extra_bytes) {
        std::vector<std::uint8_t> buf(44 + extra_bytes, 0);
        const char *magic = "Rime::Grammar/";
        std::memcpy(buf.data(), magic, 14);
        std::vector<std::uint8_t> u;
        append_u32_le(u, array_size);
        std::memcpy(buf.data() + 36, u.data(), 4);
        u.clear();
        append_u32_le(u, static_cast<std::uint32_t>(offset));
        std::memcpy(buf.data() + 40, u.data(), 4);
        return buf;
    };

    expect_invalid_and_deletable("neg_offset.gram", make_gram(1, -4, 16));
    // Oversized offset previously triggered unsigned underflow in view_bytes_ - (array - view_).
    expect_invalid_and_deletable("huge_offset.gram", make_gram(1, 0x7FFF0000, 16));
    expect_invalid_and_deletable("past_end_offset.gram", make_gram(1, 100, 16));
    expect_invalid_and_deletable("oversized_array.gram", make_gram(0x10000000u, 4, 16));

    // Valid minimal synthetic .gram file.
    {
        const auto valid_file = dir / "valid.gram";
        write_bytes(valid_file, make_gram(1, 4, 8));
        gram::GramDb db;
        require(db.open(valid_file) && db.valid(), "Valid minimal .gram should open");
        const gram::GrammarConfig cfg;
        const double score = db.query("\xE4\xBD\xA0", "\xE5\xA5\xBD", false, cfg);
        require(score == cfg.non_collocation_penalty, "Minimal zero-trie .gram should return non_collocation_penalty");
        db.close();
        require(!db.valid(), "close() should clear valid()");
        std::error_code ec;
        require(std::filesystem::remove(valid_file, ec) && !ec, "Closed .gram should be deletable");
    }
}

struct TensorSpec
{
    std::string name;
    std::string dtype;
    std::vector<std::size_t> shape;
    std::vector<std::uint8_t> raw;
};

std::vector<std::uint8_t> pack_floats(const std::vector<float> &values)
{
    std::vector<std::uint8_t> bytes(values.size() * 4);
    if (!values.empty())
    {
        std::memcpy(bytes.data(), values.data(), bytes.size());
    }
    return bytes;
}

std::vector<std::uint8_t> pack_i8(const std::vector<std::int8_t> &values)
{
    std::vector<std::uint8_t> bytes(values.size());
    if (!values.empty())
    {
        std::memcpy(bytes.data(), values.data(), bytes.size());
    }
    return bytes;
}

std::vector<std::uint8_t> build_safetensors(const std::string &config_json, const std::string &vocab_json,
                                            const std::vector<TensorSpec> &tensors)
{
    auto escape = [](const std::string &s) {
        std::string out;
        for (char c : s)
        {
            if (c == '"' || c == '\\')
            {
                out.push_back('\\');
            }
            out.push_back(c);
        }
        return out;
    };

    std::string header =
        "{\"__metadata__\":{\"config\":\"" + escape(config_json) + "\",\"vocab\":\"" + escape(vocab_json) + "\"}";
    std::vector<std::uint8_t> data;
    for (const auto &t : tensors)
    {
        const std::size_t off0 = data.size();
        data.insert(data.end(), t.raw.begin(), t.raw.end());
        const std::size_t off1 = data.size();
        header += ",\"" + t.name + "\":{\"dtype\":\"" + t.dtype + "\",\"shape\":[";
        for (std::size_t i = 0; i < t.shape.size(); ++i)
        {
            if (i > 0)
            {
                header += ",";
            }
            header += std::to_string(t.shape[i]);
        }
        header += "],\"data_offsets\":[" + std::to_string(off0) + "," + std::to_string(off1) + "]}";
    }
    header += "}";

    std::vector<std::uint8_t> out;
    append_u64_le(out, static_cast<std::uint64_t>(header.size()));
    out.insert(out.end(), header.begin(), header.end());
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

std::vector<TensorSpec> make_tiny_model_tensors(bool quantized, std::size_t vocab = 4, std::size_t n_embd = 2,
                                                std::size_t context = 8)
{
    std::vector<TensorSpec> tensors;
    auto add_f32 = [&](const std::string &name, std::vector<std::size_t> shape, float value) {
        std::size_t count = 1;
        for (std::size_t d : shape)
        {
            count *= d;
        }
        std::vector<float> vals(count, value);
        for (std::size_t i = 0; i < count; ++i)
        {
            vals[i] = value + 0.05f * static_cast<float>((i % 5));
        }
        tensors.push_back({name, "F32", std::move(shape), pack_floats(vals)});
    };
    auto add_mat = [&](const std::string &name, std::size_t rows, std::size_t cols) {
        if (!quantized)
        {
            add_f32(name, {rows, cols}, 0.1f);
            return;
        }
        std::vector<std::int8_t> q(rows * cols, 2);
        for (std::size_t i = 0; i < q.size(); ++i)
        {
            q[i] = static_cast<std::int8_t>((i % 7) - 3);
        }
        std::vector<float> scales(rows, 0.05f);
        tensors.push_back({name, "I8", {rows, cols}, pack_i8(q)});
        tensors.push_back({name + ".scale", "F32", {rows}, pack_floats(scales)});
    };

    add_mat("tok.weight", vocab, n_embd);
    add_f32("pos.weight", {context, n_embd}, 0.01f);
    add_f32("blocks.0.ln1.weight", {n_embd}, 1.0f);
    add_f32("blocks.0.ln1.bias", {n_embd}, 0.0f);
    add_mat("blocks.0.qkv.weight", 3 * n_embd, n_embd);
    add_f32("blocks.0.qkv.bias", {3 * n_embd}, 0.0f);
    add_mat("blocks.0.proj.weight", n_embd, n_embd);
    add_f32("blocks.0.proj.bias", {n_embd}, 0.0f);
    add_f32("blocks.0.ln2.weight", {n_embd}, 1.0f);
    add_f32("blocks.0.ln2.bias", {n_embd}, 0.0f);
    add_mat("blocks.0.fc.weight", 4 * n_embd, n_embd);
    add_f32("blocks.0.fc.bias", {4 * n_embd}, 0.0f);
    add_mat("blocks.0.out.weight", n_embd, 4 * n_embd);
    add_f32("blocks.0.out.bias", {n_embd}, 0.0f);
    add_f32("ln_f.weight", {n_embd}, 1.0f);
    add_f32("ln_f.bias", {n_embd}, 0.0f);
    return tensors;
}

void test_json_and_neural_hardening()
{
    // Deep JSON nesting must fail with ParseError instead of stack overflow.
    {
        std::string deep_arr(100, '[');
        deep_arr.append(100, ']');
        bool threw = false;
        try
        {
            (void)neural::json::parse(deep_arr);
        }
        catch (const neural::json::ParseError &)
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
            (void)neural::json::parse(deep_obj);
        }
        catch (const neural::json::ParseError &)
        {
            threw = true;
        }
        require(threw, "Deeply nested JSON object must throw ParseError");

        std::string ok_arr(32, '[');
        ok_arr.append(32, ']');
        require(neural::json::parse(ok_arr).is_array(), "Reasonable JSON nesting depth 32 should parse");

        for (const char *bad_num : {"1.2.3", "1e9999", "--1"})
        {
            threw = false;
            try
            {
                (void)neural::json::parse(bad_num);
            }
            catch (const neural::json::ParseError &)
            {
                threw = true;
            }
            require(threw, std::string("Malformed JSON number should throw ParseError: ") + bad_num);
        }
    }

    const std::string cfg = "{\"vocab\":4,\"n_layer\":1,\"n_head\":1,\"n_embd\":2,\"context\":8}";
    const std::string vocab = "[\"<pad>\",\"<unk>\",\"<bos>\",\"\xE4\xBD\xA0\"]";

    // Valid F32 and I8 synthetic models must load and score consistently in CI without external model files.
    std::shared_ptr<const neural::SentenceModel> f32_model =
        neural::SentenceModel::load(build_safetensors(cfg, vocab, make_tiny_model_tensors(false)));
    require(f32_model != nullptr, "Valid synthetic F32 safetensors model failed to load");
    std::shared_ptr<const neural::SentenceModel> i8_model =
        neural::SentenceModel::load(build_safetensors(cfg, vocab, make_tiny_model_tensors(true)));
    require(i8_model != nullptr, "Valid synthetic I8 safetensors model failed to load");

    for (const auto &model : {f32_model, i8_model})
    {
        const std::vector<double> scores =
            model->score_sentences("\xE4\xBD\xA0", {"\xE4\xBD\xA0", "\xE4\xBD\xA0\xE4\xBD\xA0"});
        require(scores.size() == 2 && std::isfinite(scores[0]) && std::isfinite(scores[1]) && scores[0] < 0.0 &&
                    scores[1] < 0.0,
                "Synthetic SentenceModel::score_sentences returned invalid scores");
        const std::vector<float> dist = model->next_log_probabilities("\xE4\xBD\xA0");
        require(dist.size() == 4, "next_log_probabilities should match vocab size");
        const auto tok = model->token(U'\u4F60');
        require(tok.has_value() && *tok == 3u, "Synthetic model vocab token lookup failed");
        require(std::fabs(scores[0] - static_cast<double>(dist[*tok])) < 1e-3,
                "score_sentences must match next_log_probabilities on synthetic model");
    }

    // Concurrent score_sentences calls on the same model must remain race-free.
    {
        std::atomic<bool> ok{true};
        auto worker_fn = [&](const std::string &ctx) {
            for (int i = 0; i < 16; ++i)
            {
                const auto s = i8_model->score_sentences(ctx, {"\xE4\xBD\xA0", "\xE4\xBD\xA0\xE4\xBD\xA0"});
                if (s.size() != 2 || !std::isfinite(s[0]) || !std::isfinite(s[1]))
                {
                    ok.store(false);
                }
            }
        };
        std::thread t1(worker_fn, "\xE4\xBD\xA0");
        std::thread t2(worker_fn, "");
        t1.join();
        t2.join();
        require(ok.load(), "Concurrent score_sentences failed");
    }

    // RescoreWorker::clear() must invalidate in-flight jobs via generation counter.
    {
        neural::RescoreWorker &worker = neural::RescoreWorker::instance();
        worker.clear();
        std::mutex mu;
        std::condition_variable cv;
        int callbacks = 0;
        bool release_blocker = false;
        worker.set_ready_callback([&] {
            std::unique_lock<std::mutex> lock(mu);
            ++callbacks;
            cv.notify_all();
            if (callbacks == 1)
            {
                cv.wait(lock, [&] { return release_blocker; });
            }
        });
        const std::vector<std::string> batch1 = {"\xE4\xBD\xA0", "\xE4\xBD\xA0\xE4\xBD\xA0"};
        const std::vector<double> scores1 = {-1.0, -1.0};
        require(!worker.order_for(f32_model, "", batch1, scores1, {}).has_value(), "First rescore must return nullopt");
        {
            std::unique_lock<std::mutex> lock(mu);
            require(cv.wait_for(lock, std::chrono::seconds(10), [&] { return callbacks >= 1; }),
                    "RescoreWorker blocker job did not invoke ready callback");
        }
        // Clear while callback is still holding slot; done_ must become empty and stale completion must not reappear.
        worker.clear();
        {
            std::lock_guard<std::mutex> lock(mu);
            release_blocker = true;
            cv.notify_all();
        }
        // Enqueue a fresh shared_ptr-owned batch after clear and confirm it succeeds.
        const std::vector<std::string> batch2 = {"\xE4\xBD\xA0\xE4\xBD\xA0", "\xE4\xBD\xA0"};
        require(!worker.order_for(f32_model, "\xE4\xBD\xA0", batch2, scores1, {}).has_value(),
                "Fresh batch after clear should enqueue");
        {
            std::unique_lock<std::mutex> lock(mu);
            require(cv.wait_for(lock, std::chrono::seconds(10), [&] { return callbacks >= 2; }),
                    "Fresh batch after clear did not finish");
        }
        require(worker.order_for(f32_model, "\xE4\xBD\xA0", batch2, scores1, {}).has_value(),
                "Completed batch after clear should be cached");
        worker.set_ready_callback(nullptr);
        worker.clear();
    }

    // Malformed .safetensors rejection vectors.
    require(neural::SentenceModel::load({}) == nullptr, "Empty safetensors must fail");
    require(neural::SentenceModel::load({1, 2, 3}) == nullptr, "Short safetensors must fail");

    // header_len wrap-around (UINT64_MAX - 3).
    {
        std::vector<std::uint8_t> wrap;
        append_u64_le(wrap, (std::numeric_limits<std::uint64_t>::max)() - 3u);
        wrap.resize(64, ' ');
        require(neural::SentenceModel::load(wrap) == nullptr, "header_len wrap-around must fail");
    }

    // vocab <= kBos (vocab == 1).
    {
        auto tensors = make_tiny_model_tensors(false, 1, 2, 8);
        const std::string bad_cfg = "{\"vocab\":1,\"n_layer\":1,\"n_head\":1,\"n_embd\":2,\"context\":8}";
        const std::string bad_vocab = "[\"<pad>\"]";
        require(neural::SentenceModel::load(build_safetensors(bad_cfg, bad_vocab, tensors)) == nullptr,
                "vocab <= kBos must be rejected");
    }

    // Wrong ln1.bias length.
    {
        auto tensors = make_tiny_model_tensors(false);
        for (auto &t : tensors)
        {
            if (t.name == "blocks.0.ln1.bias")
            {
                t.shape = {1};
                t.raw = pack_floats({0.0f});
            }
        }
        require(neural::SentenceModel::load(build_safetensors(cfg, vocab, tensors)) == nullptr,
                "Mismatched ln1.bias shape must be rejected");
    }

    // Transposed out.weight shape [4*n_embd, n_embd] instead of [n_embd, 4*n_embd].
    {
        auto tensors = make_tiny_model_tensors(false);
        for (auto &t : tensors)
        {
            if (t.name == "blocks.0.out.weight")
            {
                t.shape = {8, 2};
            }
        }
        require(neural::SentenceModel::load(build_safetensors(cfg, vocab, tensors)) == nullptr,
                "Transposed out.weight shape must be rejected");
    }

    // Quantized I8 matrix with mismatched scale length.
    {
        auto tensors = make_tiny_model_tensors(true);
        for (auto &t : tensors)
        {
            if (t.name == "blocks.0.qkv.weight.scale")
            {
                t.shape = {1};
                t.raw = pack_floats({0.1f});
            }
        }
        require(neural::SentenceModel::load(build_safetensors(cfg, vocab, tensors)) == nullptr,
                "Mismatched I8 scale vector length must be rejected");
    }

    // Overflowing shape product.
    {
        auto tensors = make_tiny_model_tensors(false);
        tensors[0].shape = {1000000000ull, 1000000000ull, 1000000000ull};
        require(neural::SentenceModel::load(build_safetensors(cfg, vocab, tensors)) == nullptr,
                "Overflowing tensor shape product must be rejected");
    }

    // Deeply nested JSON inside safetensors header.
    {
        std::string deep(100, '{');
        deep.append(100, '}');
        std::vector<std::uint8_t> bytes;
        append_u64_le(bytes, static_cast<std::uint64_t>(deep.size()));
        bytes.insert(bytes.end(), deep.begin(), deep.end());
        require(neural::SentenceModel::load(bytes) == nullptr, "Deeply nested safetensors header must be rejected");
    }
}

void test_utf_and_text_utils(const std::filesystem::path &root)
{
    const std::string truncated_utf8 = "\xE4\xB8";
    const std::string invalid_utf8 = "\xFF\xFE\xC0\xAF\xE4\xBD\xA0";
    require(HelpcodeUtils::get_first_han_char(truncated_utf8).empty(), "Truncated UTF-8 should not throw");
    require(HelpcodeUtils::get_first_han_char(invalid_utf8) == "\xE4\xBD\xA0",
            "Invalid prefix bytes should still yield following valid Han char");
    require(HelpcodeUtils::get_last_han_char(invalid_utf8) == "\xE4\xBD\xA0",
            "get_last_han_char failed on invalid UTF-8");
    require(HelpcodeUtils::count_utf8_chars(truncated_utf8) == 2, "count_utf8_chars must not throw on truncated UTF-8");

    // P1-21: count_han_chars counts only Han code points, not ASCII.
    require(HelpcodeUtils::count_han_chars("AI\xE5\x8A\xA9\xE6\x89\x8B"
                                           "123") == 2,
            "count_han_chars must count only Han code points");
    require(HelpcodeUtils::count_han_chars("hello123") == 0, "ASCII string has 0 Han chars");
    require(HelpcodeUtils::count_utf8_chars("AI\xE5\x8A\xA9\xE6\x89\x8B"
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

    // P0-12: UserDict repeated open/query/reopen/close across 2 threads.
#ifdef METASEQUOIA_TEST_PINYIN_MODEL
    const std::filesystem::path model_path = metasequoia::path_from_utf8(METASEQUOIA_TEST_PINYIN_MODEL);
    if (std::filesystem::exists(model_path))
    {
        const auto user_dict_dir = root / "userdict";
        std::filesystem::create_directories(user_dict_dir);
        std::atomic<bool> ok{true};
        auto loop = [&](int tid) {
            for (int i = 0; i < 5; ++i)
            {
                metasequoia::PinyinDecoder decoder(model_path, user_dict_dir / ("ud_" + std::to_string(tid) + ".dat"));
                const std::string sentence = decoder.sentence("ni'hao");
                if (sentence.empty())
                {
                    ok.store(false);
                }
            }
        };
        std::thread t1(loop, 1);
        std::thread t2(loop, 2);
        t1.join();
        t2.join();
        require(ok.load(), "Repeated concurrent PinyinDecoder/UserDict open/query/close failed");
    }
#else
    (void)root;
#endif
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
                          "INSERT INTO tbl_1_n VALUES(NULL,NULL,NULL,10),('ni','n','\xE4\xBD\xA0',100000000);"
                          "CREATE TABLE wubi86(key TEXT,value TEXT,weight INTEGER);"
                          "INSERT INTO wubi86 VALUES('a','\xE5\xB7\xA5',100),('a','\xE6\x88\x88',50);");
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

        // 5. WubiCandidateProvider::reset_cache() keeps connection working and sees updated weights.
        WubiCandidateProvider wubi(metasequoia::path_to_utf8(main_db), paths);
        QueryRequest req;
        req.valid = true;
        req.scheme = SchemeType::Wubi;
        req.normalized_input = "a";
        const auto before = wubi.query(req);
        require(before.size() == 2 && before[0].word == "\xE5\xB7\xA5", "Wubi initial query failed");
        exec_sql(main_db, "UPDATE wubi86 SET weight=500 WHERE value='\xE6\x88\x88';");
        wubi.reset_cache();
        const auto after = wubi.query(req);
        require(after.size() == 2 && after[0].word == "\xE6\x88\x88",
                "Wubi reset_cache() did not reflect updated weight");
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
        metasequoia::InputSession session(SchemeType::Quanpin, 0, false, true, true, paths);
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
        metasequoia::InputSession session(SchemeType::Quanpin, 0, false, true, true, paths);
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

    test_gram_db_hardening(root);
    test_json_and_neural_hardening();
    test_utf_and_text_utils(root);
    test_sqlite_hardening(root);
    test_input_session_mid_caret(root);

    neural::RescoreWorker::instance().shutdown();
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
