#include "global/globals.h"
#include "tests/includes/test_framework.h"

#include <atomic>
#include <string>
#include <thread>
#include <vector>

TEST_CASE(tsf_preedit_style_defaults_normalizes_and_is_thread_safe)
{
    const auto saved = GlobalSettings::getTsfPreeditStyleCode();

    GlobalSettings::setTsfPreeditStyle("raw");
    REQUIRE(GlobalSettings::getTsfPreeditStyleCode() == GlobalSettings::TsfPreeditStyleCode::Raw);
    REQUIRE_EQ(GlobalSettings::getTsfPreeditStyle(), std::string("raw"));
    REQUIRE_EQ(std::string(GlobalSettings::getTsfPreeditStyleView()), std::string("raw"));

    GlobalSettings::setTsfPreeditStyle("pinyin");
    REQUIRE(GlobalSettings::getTsfPreeditStyleCode() == GlobalSettings::TsfPreeditStyleCode::Pinyin);
    REQUIRE_EQ(GlobalSettings::getTsfPreeditStyle(), std::string("pinyin"));

    GlobalSettings::setTsfPreeditStyle("empty");
    REQUIRE(GlobalSettings::getTsfPreeditStyleCode() == GlobalSettings::TsfPreeditStyleCode::Empty);
    REQUIRE_EQ(GlobalSettings::getTsfPreeditStyle(), std::string("empty"));

    GlobalSettings::setTsfPreeditStyle("unknown-value");
    REQUIRE(GlobalSettings::getTsfPreeditStyleCode() == GlobalSettings::TsfPreeditStyleCode::Raw);
    REQUIRE_EQ(GlobalSettings::getTsfPreeditStyle(), std::string("raw"));

    std::atomic<bool> stop{false};
    std::atomic<bool> saw_invalid{false};

    std::thread writer([&] {
        constexpr GlobalSettings::TsfPreeditStyleCode kValues[] = {
            GlobalSettings::TsfPreeditStyleCode::Raw,
            GlobalSettings::TsfPreeditStyleCode::Pinyin,
            GlobalSettings::TsfPreeditStyleCode::Empty,
        };
        for (int i = 0; i < 4000; ++i)
        {
            GlobalSettings::setTsfPreeditStyle(kValues[i % 3]);
            GlobalSettings::setTsfPreeditStyle(i % 2 == 0 ? "pinyin" : "raw");
        }
        stop.store(true, std::memory_order_release);
    });

    std::vector<std::thread> readers;
    for (int t = 0; t < 3; ++t)
    {
        readers.emplace_back([&] {
            while (!stop.load(std::memory_order_acquire))
            {
                const std::string value = GlobalSettings::getTsfPreeditStyle();
                if (!GlobalSettings::isKnownTsfPreeditStyle(value))
                {
                    saw_invalid.store(true, std::memory_order_relaxed);
                }
            }
        });
    }

    writer.join();
    for (auto &reader : readers)
    {
        reader.join();
    }

    GlobalSettings::setTsfPreeditStyle(saved);
    REQUIRE(!saw_invalid.load(std::memory_order_relaxed));
}
