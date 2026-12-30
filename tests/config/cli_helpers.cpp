// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

// Focused tests for src/config/cli_helpers.cpp's two untested parsing helpers:
// trimInPlace (whitespace trimming used throughout config parsing) and
// parseStatisticConfig (the --stats argument parser). parseStatisticConfig has
// many branches — the prefix forms, the legacy bare type name, and the
// comma-delimited key=value form — none of which had direct unit coverage.

#include "gtest/gtest.h"
#include "config/cli_helpers.h"

#include <optional>
#include <string>

namespace {

using CLIConfigHelpers::parseStatisticConfig;
using CLIConfigHelpers::trimInPlace;

TEST(TrimInPlace, EmptyAndAllWhitespaceBecomeEmpty) {
    std::string empty;
    trimInPlace(empty);
    EXPECT_EQ(empty, "");

    std::string spaces = "   \t  ";
    trimInPlace(spaces);
    EXPECT_EQ(spaces, "");
}

TEST(TrimInPlace, TrimsEndsButPreservesInternalWhitespace) {
    std::string leading = "   hello";
    trimInPlace(leading);
    EXPECT_EQ(leading, "hello");

    std::string trailing = "hello   ";
    trimInPlace(trailing);
    EXPECT_EQ(trailing, "hello");

    std::string both = "  hi  ";
    trimInPlace(both);
    EXPECT_EQ(both, "hi");

    std::string internal = "  a b\tc  ";
    trimInPlace(internal);
    EXPECT_EQ(internal, "a b\tc");
}

TEST(ParseStatisticConfig, TopMessagesValidDigits) {
    auto cfg = parseStatisticConfig("top_messages:5");
    ASSERT_TRUE(cfg.has_value());
    EXPECT_EQ(cfg->type, StatisticType::TOP_MESSAGES);
    EXPECT_EQ(cfg->params.at("top_n"), "5");
}

TEST(ParseStatisticConfig, TopMessagesNonDigitRejected) {
    EXPECT_FALSE(parseStatisticConfig("top_messages:abc").has_value());
}

TEST(ParseStatisticConfig, PrefixMatchIsCaseInsensitiveAndTrimsWhitespace) {
    auto upper = parseStatisticConfig("TOP_MESSAGES:42");
    ASSERT_TRUE(upper.has_value());
    EXPECT_EQ(upper->type, StatisticType::TOP_MESSAGES);
    EXPECT_EQ(upper->params.at("top_n"), "42");

    auto spaced = parseStatisticConfig("  top_messages:  7  ");
    ASSERT_TRUE(spaced.has_value());
    EXPECT_EQ(spaced->type, StatisticType::TOP_MESSAGES);
    EXPECT_EQ(spaced->params.at("top_n"), "7");
}

TEST(ParseStatisticConfig, PercentileStatsCapturesField) {
    auto cfg = parseStatisticConfig("percentile_stats:latency_ms");
    ASSERT_TRUE(cfg.has_value());
    EXPECT_EQ(cfg->type, StatisticType::PERCENTILE_STATS);
    EXPECT_EQ(cfg->params.at("field"), "latency_ms");
}

TEST(ParseStatisticConfig, PercentileStatsEmptyFieldRejected) {
    EXPECT_FALSE(parseStatisticConfig("percentile_stats:").has_value());
}

TEST(ParseStatisticConfig, MovingAverageFindGapsAndHistogramKeys) {
    auto mar = parseStatisticConfig("moving_average_rate:60");
    ASSERT_TRUE(mar.has_value());
    EXPECT_EQ(mar->type, StatisticType::MOVING_AVERAGE_RATE);
    EXPECT_EQ(mar->params.at("bucket"), "60");

    auto gaps = parseStatisticConfig("find_gaps:1000");
    ASSERT_TRUE(gaps.has_value());
    EXPECT_EQ(gaps->type, StatisticType::FIND_GAPS);
    EXPECT_EQ(gaps->params.at("threshold_ms"), "1000");

    auto hist = parseStatisticConfig("time_bucket_histogram:3600");
    ASSERT_TRUE(hist.has_value());
    EXPECT_EQ(hist->type, StatisticType::TIME_BUCKET_HISTOGRAM);
    EXPECT_EQ(hist->params.at("bucket"), "3600");
}

TEST(ParseStatisticConfig, NumericShorthandsTakeDigitsAndDurations) {
    for (const std::string prefix : {"top_messages:", "moving_average_rate:", "find_gaps:", "time_bucket_histogram:"}) {
        for (const std::string value : {"", "  ", "x", "-1", "1.5", "1.5h"}) {
            EXPECT_FALSE(parseStatisticConfig(prefix + value)) << prefix << value;
        }
    }
    EXPECT_FALSE(parseStatisticConfig("top_messages:60s"));
    EXPECT_EQ(parseStatisticConfig("moving_average_rate:5m").value().params.at("bucket"), "300");
    EXPECT_EQ(parseStatisticConfig("time_bucket_histogram: 1h ").value().params.at("bucket"), "3600");
    EXPECT_EQ(parseStatisticConfig("find_gaps:2s").value().params.at("threshold_ms"), "2000");
    EXPECT_FALSE(parseStatisticConfig("time_bucket_histogram:1500ms")); // A bucket has whole seconds.
    EXPECT_FALSE(parseStatisticConfig("find_gaps:1500us"));
}

TEST(ParseStatisticConfig, LegacyBareTypeNameResolves) {
    auto cfg = parseStatisticConfig("count_by_level");
    ASSERT_TRUE(cfg.has_value());
    EXPECT_EQ(cfg->type, StatisticType::LOG_LEVEL_COUNT);
    EXPECT_TRUE(cfg->params.empty());
}

TEST(ParseStatisticConfig, CommaDelimitedKeyValueForm) {
    for (const std::string words : {"type=top_messages,top_n=7", " Type = top_messages , TOP_N = 7 ,", "top_n=7,top_messages"}) {
        SCOPED_TRACE(words);
        auto cfg = parseStatisticConfig(words);
        ASSERT_TRUE(cfg.has_value());
        EXPECT_EQ(cfg->type, StatisticType::TOP_MESSAGES);
        EXPECT_EQ(cfg->params, (std::map<std::string, std::string>{{"top_n", "7"}}));
    }
    for (const std::string words : {"top_n=7", "type=nonsense,top_messages", "top_messages,nonsense", "top_messages,=7",
                                    "type=top_messages,type=find_gaps"}) {
        EXPECT_FALSE(parseStatisticConfig(words)) << words;
    }
}

TEST(ParseStatisticConfig, EmptyInputRejected) {
    EXPECT_FALSE(parseStatisticConfig("").has_value());
}

} // namespace
