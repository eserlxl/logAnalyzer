// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "count_allocations.h"
#include "stats/core.h"
#include "stats/helpers.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <barrier>
#include <cfloat>
#include <thread>
#include <vector>
#include <chrono>
#include <clocale>
#include <cstdlib>
#include <ctime>
#include <format>
#include <limits>
#include <locale>
#include <string_view>

using namespace std::chrono_literals;
using json = nlohmann::json;

class StatisticsTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto now = std::chrono::system_clock::now();
        entries = std::vector<LogEntry>{
            {0, "main.cpp", 1, now, LogLevel::INFO, "Application starting", {}, {}, {}, {{"session", "A"}}, {}},
            {0, "main.cpp", 2, now + 1s, LogLevel::INFO, "Application starting", {}, {}, {}, {{"session", "B"}}, {}},
            {0, "worker.cpp", 3, now + 2s, LogLevel::DEBUG, "Processing data", {}, {}, {}, {{"session", "A"}}, {}},
            {0, "worker.cpp", 4, now + 3s, LogLevel::WARNING, "High load detected", {}, {}, {}, {{"session", "A"}}, {}},
            {0, "network.cpp", 5, now + 4s, LogLevel::ERROR, "Connection failed", {}, {}, {}, {{"session", "B"}}, {}},
            {0, "network.cpp", 6, now + 5s, LogLevel::ERROR, "Connection failed", {}, {}, {}, {{"session", "C"}}, {}},
            {0, "main.cpp", 7, now + 6s, LogLevel::INFO, "Application shutdown", {}, {}, {}, {{"session", "A"}}, {}},
        };
    }

    std::vector<LogEntry> entries;
};

TEST_F(StatisticsTest, LogLevelCountCollector) {
    LogLevelCountCollector collector;
    for (const auto& entry : entries) {
        collector.collect(entry);
    }
    json report = collector.generateReport();

    ASSERT_EQ(report["name"], "log_level_count");
    ASSERT_EQ(report["total_entries"], 7);
    ASSERT_TRUE(report.contains("counts"));
    EXPECT_EQ(report["counts"]["INFO"], 3);
    EXPECT_EQ(report["counts"]["DEBUG"], 1);
    EXPECT_EQ(report["counts"]["WARNING"], 1);
    EXPECT_EQ(report["counts"]["ERROR"], 2);
}

TEST_F(StatisticsTest, FieldValueCountCollectorForLevel) {
    FieldValueCountCollector collector("level");
    for (const auto& entry : entries) {
        collector.collect(entry);
    }
    json report = collector.generateReport();

    ASSERT_EQ(report["name"], "field_value_count_level");
    ASSERT_EQ(report["target_field"], "level");
    ASSERT_EQ(report["total_unique_values"], 4);
    ASSERT_TRUE(report.contains("counts"));
    EXPECT_EQ(report["counts"]["INFO"], 3);
    EXPECT_EQ(report["counts"]["DEBUG"], 1);
    EXPECT_EQ(report["counts"]["WARNING"], 1);
    EXPECT_EQ(report["counts"]["ERROR"], 2);
}

TEST_F(StatisticsTest, FieldValueCountCollectorForTimestamp) {
    FieldValueCountCollector collector("timestamp");
    for (const auto& entry : entries) collector.collect(entry);
    const auto report = collector.generateReport();
    EXPECT_EQ(report["total_unique_values"], entries.size());
    EXPECT_EQ(report["counts"][Utils::formatTimestamp(*entries.front().timestamp)], 1);
}

TEST_F(StatisticsTest, FieldValueCountCollectorForCustomField) {
    FieldValueCountCollector collector("customFields", "session");
    for (const auto& entry : entries) {
        collector.collect(entry);
    }
    json report = collector.generateReport();
    
    ASSERT_EQ(report["name"], "field_value_count_customFields_session");
    ASSERT_EQ(report["target_field"], "customFields");
    ASSERT_EQ(report["custom_field_key"], "session");
    ASSERT_EQ(report["total_unique_values"], 3);
    ASSERT_TRUE(report.contains("counts"));
    EXPECT_EQ(report["counts"]["A"], 4);
    EXPECT_EQ(report["counts"]["B"], 2);
    EXPECT_EQ(report["counts"]["C"], 1);
}

TEST_F(StatisticsTest, FieldCountsIncludeEmptyValuesAndSkipMissingFields) {
    FieldValueCountCollector counts("customFields", "user");
    TopNFieldValuesCollector top(1, "customFields", "user");
    FieldValueCountCollector hosts("host");
    LogEntry empty, named, missing;
    empty.customFields["user"] = "";
    empty.host = "";
    named.customFields["user"] = "alex";
    for (const auto& entry : {empty, named, missing, empty}) {
        counts.collect(entry);
        top.collect(entry);
        hosts.collect(entry);
    }

    const auto report = counts.generateReport();
    EXPECT_EQ(report["total_unique_values"], 2u);
    EXPECT_EQ(report["counts"], (json{{"", 2}, {"alex", 1}}));
    EXPECT_EQ(top.generateReport()["values"], (json{{{"value", ""}, {"count", 2}}}));
    EXPECT_EQ(hosts.generateReport()["counts"], (json{{"", 2}}));
}

TEST_F(StatisticsTest, RepairedLabelsAreGroupedBeforeRanking) {
    UniqueMessagesCollector messages;
    TopMessagesCollector topMessages(1);
    FieldValueCountCollector fields("customFields", "user");
    TopNFieldValuesCollector topFields(1, "customFields", "user");
    for (const auto* label : {"\xFF", "\xFE", "\uFFFD", "\uFFFD", "\uFFFD", "a", "a", "a", "a"}) {
        LogEntry entry;
        entry.message = label;
        entry.customFields["user"] = label;
        messages.collect(entry);
        topMessages.collect(entry);
        fields.collect(entry);
        topFields.collect(entry);
        EXPECT_EQ(entry.message, label);
        EXPECT_EQ(entry.customFields.at("user"), label);
    }

    const json counts = {{"\uFFFD", 5}, {"a", 4}};
    EXPECT_EQ(messages.generateReport().at("counts"), counts);
    EXPECT_EQ(fields.generateReport().at("counts"), counts);
    EXPECT_EQ(fields.generateReport().at("total_unique_values"), 2);
    EXPECT_EQ(topMessages.generateReport().at("messages"), (json{{{"message", "\uFFFD"}, {"count", 5}}}));
    EXPECT_EQ(topFields.generateReport().at("values"), (json{{{"value", "\uFFFD"}, {"count", 5}}}));
    EXPECT_EQ(topFields.generateReport().at("custom_field_key"), "user");
    EXPECT_FALSE(TopNFieldValuesCollector(1, "message").generateReport().contains("custom_field_key"));
}

TEST_F(StatisticsTest, MessageLabelsKeepEscapesAndReplaceIncompleteSequences) {
    UniqueMessagesCollector collector;
    LogEntry entry;
    entry.message = "a\n\"\\\xE2\x82!é\xF0\x90";
    collector.collect(entry);
    EXPECT_EQ(collector.generateReport().at("counts"), (json{{"a\n\"\\\uFFFD!é\uFFFD", 1}}));
}

TEST_F(StatisticsTest, FieldValueCountCollectorSupportsSourceAliases) {
    FieldValueCountCollector collector("source_file");
    for (const auto& entry : entries) {
        collector.collect(entry);
    }
    json report = collector.generateReport();

    ASSERT_EQ(report["name"], "field_value_count_sourceFile");
    ASSERT_EQ(report["target_field"], "sourceFile");
    ASSERT_EQ(report["total_unique_values"], 3);
    EXPECT_EQ(report["counts"]["main.cpp"], 3);
    EXPECT_EQ(report["counts"]["worker.cpp"], 2);
    EXPECT_EQ(report["counts"]["network.cpp"], 2);
}

TEST_F(StatisticsTest, TopNFieldValuesCollectorSupportsThreadIdAlias) {
    entries[0].threadId = "t1";
    entries[1].threadId = "t2";
    entries[2].threadId = "t1";
    entries[3].threadId = "t3";
    entries[4].threadId = "t2";
    entries[5].threadId = "t2";
    entries[6].threadId = "t1";

    TopNFieldValuesCollector collector(2, "thread_id");
    for (const auto& entry : entries) {
        collector.collect(entry);
    }
    const json report = collector.generateReport();
    ASSERT_EQ(report.at("target_field"), "threadId");
    EXPECT_EQ(report.at("values"), (json{{{"value", "t1"}, {"count", 3}}, {{"value", "t2"}, {"count", 3}}}));
}

TEST_F(StatisticsTest, TopNFieldValuesCollectorForMessage) {
    TopNFieldValuesCollector collector(2, "message");
    for (const auto& entry : entries) {
        collector.collect(entry);
    }
    json report = collector.generateReport();

    ASSERT_EQ(report["name"], "top_n_field_values_message");
    ASSERT_EQ(report["top_n"], 2);
    ASSERT_EQ(report["target_field"], "message");
    ASSERT_TRUE(report.contains("values"));
    
    json values = report["values"];
    ASSERT_EQ(values.size(), 2);

    bool foundAppStarting = false;
    bool foundConnFailed = false;
    for (const auto& item : values) {
        if (item["value"] == "Application starting") {
            EXPECT_EQ(item["count"], 2);
            foundAppStarting = true;
        } else if (item["value"] == "Connection failed") {
            EXPECT_EQ(item["count"], 2);
            foundConnFailed = true;
        }
    }
    EXPECT_TRUE(foundAppStarting);
    EXPECT_TRUE(foundConnFailed);
}

TEST_F(StatisticsTest, TopFieldValuesAndMessagesBreakTiesByText) {
    for (const int limit : {5, 25, 30}) {
        SCOPED_TRACE(limit);
        TopNFieldValuesCollector fields(limit, "message");
        TopMessagesCollector messages(limit);
        LogEntry entry;
        for (int i = 24; i >= 0; --i) {
            entry.message = std::format("v{:02}", i);
            fields.collect(entry);
            messages.collect(entry);
        }

        const auto values = fields.generateReport().at("values");
        const auto rows = messages.generateReport().at("messages");
        ASSERT_EQ(values.size(), std::min(limit, 25));
        ASSERT_EQ(rows.size(), values.size());
        for (size_t i = 0; i < values.size(); ++i) {
            const auto text = std::format("v{:02}", i);
            EXPECT_EQ(values[i], (json{{"value", text}, {"count", 1}}));
            EXPECT_EQ(rows[i], (json{{"message", text}, {"count", 1}}));
        }
    }
}

TEST_F(StatisticsTest, TopFieldValuesAvoidCopyingExcludedValues) {
    TopNFieldValuesCollector collector(1, "customFields", "user");
    constexpr size_t longValueSize = 256 * 1024;
    LogEntry entry;
    entry.customFields["user"].assign(longValueSize, 'a');
    collector.collect(entry);
    entry.customFields["user"] = "zoe";
    collector.collect(entry);
    collector.collect(entry);

    largestAllocation = 0;
    const auto report = collector.generateReport();
    const auto largest = largestAllocation;
    EXPECT_LT(largest, longValueSize);
    EXPECT_EQ(report.at("values"), (json{{{"value", "zoe"}, {"count", 2}}}));
}

TEST_F(StatisticsTest, NonPositiveTopCountsDefaultToTen) {
    for (const int topN : {0, -1}) {
        SCOPED_TRACE(topN);
        TopMessagesCollector messages(topN);
        TopNFieldValuesCollector fields(topN, "message");
        TopNFieldValuesCollector customFields(topN, "customFields", "value");
        for (int i = 0; i < 12; ++i) {
            LogEntry entry;
            entry.message = std::to_string(i);
            entry.customFields["value"] = entry.message;
            messages.collect(entry);
            fields.collect(entry);
            customFields.collect(entry);
        }

        const json messageReport = messages.generateReport();
        EXPECT_EQ(messageReport["top_n"], 10);
        EXPECT_EQ(messageReport["messages"].size(), 10u);

        for (const auto* collector : {&fields, &customFields}) {
            const json report = collector->generateReport();
            EXPECT_EQ(report["top_n"], 10);
            EXPECT_EQ(report["values"].size(), 10u);
        }
    }
}

TEST_F(StatisticsTest, CreateCollectorFactory) {
    // Test creating a LogLevelCountCollector
    StatisticConfig logLevelConfig;
    logLevelConfig.type = StatisticType::LOG_LEVEL_COUNT;
    auto logLevelCollector = Statistics::createCollector(logLevelConfig);
    ASSERT_NE(logLevelCollector, nullptr);
    EXPECT_EQ(logLevelCollector->getName(), "log_level_count");

    // Test creating a FieldValueCountCollector for a custom field
    StatisticConfig fieldValueConfig;
    fieldValueConfig.type = StatisticType::FIELD_VALUE_COUNT;
    fieldValueConfig.params["target_field"] = "customFields";
    fieldValueConfig.params["custom_field_key"] = "session";
    auto fieldValueCollector = Statistics::createCollector(fieldValueConfig);
    ASSERT_NE(fieldValueCollector, nullptr);
    EXPECT_EQ(fieldValueCollector->getName(), "field_value_count_customFields_session");

    // Test creating a TopNFieldValuesCollector
    StatisticConfig topNConfig;
    topNConfig.type = StatisticType::TOP_N_FIELD_VALUES;
    topNConfig.params["target_field"] = "message";
    topNConfig.params["top_n"] = "5";
    auto topNCollector = Statistics::createCollector(topNConfig);
    ASSERT_NE(topNCollector, nullptr);
    EXPECT_EQ(topNCollector->getName(), "top_n_field_values_message");
    EXPECT_EQ(topNCollector->generateReport()["top_n"], 5);

    StatisticConfig aliasConfig;
    aliasConfig.type = StatisticType::FIELD_VALUE_COUNT;
    aliasConfig.params["target_field"] = "SOURCE_FILE";
    auto aliasCollector = Statistics::createCollector(aliasConfig);
    ASSERT_NE(aliasCollector, nullptr);
    EXPECT_EQ(aliasCollector->getName(), "field_value_count_sourceFile");

    // Test creating a collector with missing required params
    StatisticConfig invalidConfig;
    invalidConfig.type = StatisticType::FIELD_VALUE_COUNT; // Missing target_field
    auto invalidCollector = Statistics::createCollector(invalidConfig);
    ASSERT_EQ(invalidCollector, nullptr);
}

TEST_F(StatisticsTest, CreateCollectorFactoryRejectsMalformedTopNForTopNFieldValues) {
    StatisticConfig invalidConfig;
    invalidConfig.type = StatisticType::TOP_N_FIELD_VALUES;
    invalidConfig.params["target_field"] = "message";
    invalidConfig.params["top_n"] = "5abc";
    auto invalidCollector = Statistics::createCollector(invalidConfig);
    ASSERT_EQ(invalidCollector, nullptr);
    invalidConfig.params["top_n"] = "0";
    EXPECT_EQ(Statistics::createCollector(invalidConfig), nullptr);
}

TEST_F(StatisticsTest, CreateCollectorFactoryRejectsWhitespaceOnlyCustomFieldKey) {
    StatisticConfig invalidConfig;
    invalidConfig.type = StatisticType::FIELD_VALUE_COUNT;
    invalidConfig.params["target_field"] = "custom_fields";
    invalidConfig.params["custom_field_key"] = "   ";
    auto invalidCollector = Statistics::createCollector(invalidConfig);
    ASSERT_EQ(invalidCollector, nullptr);
}

TEST_F(StatisticsTest, TimeBucketHistogramCollector) {
    // 6 entries spanning 3 one-minute buckets: t, t+61s, t+61s, t+122s, t+122s, t+122s
    auto base = std::chrono::system_clock::now();
    // Align base to a minute boundary to avoid bucket edge ambiguity
    auto epoch_s = std::chrono::duration_cast<std::chrono::seconds>(base.time_since_epoch()).count();
    long long aligned = (epoch_s / 60) * 60;
    auto t0 = std::chrono::system_clock::time_point(std::chrono::seconds(aligned));

    std::vector<LogEntry> histEntries = {
        {0, "", 1, t0,             LogLevel::INFO, "a", {}, {}, {}, {}, {}},
        {0, "", 2, t0 + 61s,       LogLevel::INFO, "b", {}, {}, {}, {}, {}},
        {0, "", 3, t0 + 61s,       LogLevel::INFO, "c", {}, {}, {}, {}, {}},
        {0, "", 4, t0 + 122s,      LogLevel::INFO, "d", {}, {}, {}, {}, {}},
        {0, "", 5, t0 + 122s,      LogLevel::INFO, "e", {}, {}, {}, {}, {}},
        {0, "", 6, t0 + 122s,      LogLevel::INFO, "f", {}, {}, {}, {}, {}},
    };
    // Entry without timestamp — must be silently skipped
    LogEntry noTs{0, "", 7, std::nullopt, LogLevel::DEBUG, "no-ts", {}, {}, {}, {}, {}};

    TimeBucketHistogramCollector collector(60);
    for (const auto& e : histEntries) collector.collect(e);
    collector.collect(noTs);

    json report = collector.generateReport();
    ASSERT_EQ(report["name"], "time_bucket_histogram");
    ASSERT_EQ(report["bucket_seconds"], 60);
    ASSERT_EQ(report["buckets"].size(), 3u);

    // Buckets must be sorted ascending
    long long prev = -1;
    for (const auto& b : report["buckets"]) {
        long long start = b["start_time"].get<long long>();
        ASSERT_GT(start, prev);
        prev = start;
    }

    // Counts: bucket0=1, bucket1=2, bucket2=3
    ASSERT_EQ(report["buckets"][0]["count"], 1);
    ASSERT_EQ(report["buckets"][1]["count"], 2);
    ASSERT_EQ(report["buckets"][2]["count"], 3);
}

TEST_F(StatisticsTest, TimeBucketHistogramRoundTrip) {
    ASSERT_EQ(Utils::statisticTypeToString(StatisticType::TIME_BUCKET_HISTOGRAM), "TIME_BUCKET_HISTOGRAM");
    auto opt = Utils::stringToStatisticType("TIME_BUCKET_HISTOGRAM");
    ASSERT_TRUE(opt.has_value());
    ASSERT_EQ(*opt, StatisticType::TIME_BUCKET_HISTOGRAM);
}

TEST_F(StatisticsTest, CreateCollectorFactoryDefaultsMalformedTopNForTopMessages) {
    StatisticConfig config;
    config.type = StatisticType::TOP_MESSAGES;
    config.params["top_n"] = "7abc";
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    for (const auto& entry : entries) {
        collector->collect(entry);
    }
    const json report = collector->generateReport();
    ASSERT_EQ(report["name"], "top_messages");
    ASSERT_EQ(report["top_n"], 10);
}

TEST_F(StatisticsTest, CreateCollectorFactoryTopMessagesWithValidTopN) {
    StatisticConfig config;
    config.type = StatisticType::TOP_MESSAGES;
    config.params["top_n"] = "3";
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    auto makeMsg = [](const std::string& msg) {
        LogEntry e; e.message = msg; return e;
    };
    for (int i = 0; i < 5; ++i) collector->collect(makeMsg("A"));
    for (int i = 0; i < 4; ++i) collector->collect(makeMsg("B"));
    for (int i = 0; i < 3; ++i) collector->collect(makeMsg("C"));
    for (int i = 0; i < 2; ++i) collector->collect(makeMsg("D"));
    const json report = collector->generateReport();
    ASSERT_EQ(report["top_n"], 3);
    ASSERT_EQ(report["messages"].size(), 3u);
}

TEST_F(StatisticsTest, CreateCollectorFactoryUnknownTypeReturnsNull) {
    StatisticConfig config;
    config.type = StatisticType::UNKNOWN;
    auto collector = Statistics::createCollector(config);
    ASSERT_EQ(collector, nullptr);
}

TEST_F(StatisticsTest, TopMessagesCollectorDefaultTopN) {
    StatisticConfig config;
    config.type = StatisticType::TOP_MESSAGES;
    // No top_n param — factory should default to 10
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    for (int i = 0; i < 12; ++i) {
        LogEntry e;
        e.message = "msg" + std::to_string(i);
        collector->collect(e);
    }
    const json report = collector->generateReport();
    ASSERT_EQ(report["top_n"], 10);
    ASSERT_EQ(report["messages"].size(), 10u);
}

TEST_F(StatisticsTest, CreateCollectorFactoryTimeBucketHistogramDefault) {
    StatisticConfig config;
    config.type = StatisticType::TIME_BUCKET_HISTOGRAM;
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    ASSERT_EQ(collector->getName(), "time_bucket_histogram");
    const json report = collector->generateReport();
    ASSERT_EQ(report.at("bucket_seconds"), 60);
    ASSERT_TRUE(report.at("buckets").is_array());
    ASSERT_TRUE(report.at("buckets").empty());
}

TEST_F(StatisticsTest, CreateCollectorFactoryTimeBucketHistogramBucketParam) {
    StatisticConfig config;
    config.type = StatisticType::TIME_BUCKET_HISTOGRAM;
    config.params["bucket"] = "30";
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    ASSERT_EQ(collector->getName(), "time_bucket_histogram");

    LogEntry e;
    auto tp = std::chrono::system_clock::from_time_t(1000);
    e.timestamp = tp;
    e.message = "test";
    collector->collect(e);

    const json report = collector->generateReport();
    ASSERT_EQ(report["bucket_seconds"], 30);
    ASSERT_EQ(report["buckets"].size(), 1u);
}

TEST_F(StatisticsTest, CreateCollectorFactoryTimeBucketHistogramInvalidBucketFallsBackToDefault) {
    StatisticConfig config;
    config.type = StatisticType::TIME_BUCKET_HISTOGRAM;
    config.params["bucket"] = "0";
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    const json report = collector->generateReport();
    ASSERT_EQ(report["bucket_seconds"], 60);
}

TEST_F(StatisticsTest, PercentileStatsCollectorBasic) {
    PercentileStatsCollector collector("latency_ms");
    // Collect 5 numeric values: 10, 20, 30, 40, 50
    for (double v : {10.0, 20.0, 30.0, 40.0, 50.0}) {
        LogEntry e;
        e.message = "test";
        e.customFields["latency_ms"] = std::to_string(v);
        collector.collect(e);
    }
    const json report = collector.generateReport();
    ASSERT_EQ(report["name"], "percentile_stats");
    ASSERT_EQ(report["field"], "latency_ms");
    ASSERT_EQ(report["count"], 5u);
    // p50 of [10,20,30,40,50] = 30
    ASSERT_DOUBLE_EQ(report["p50"].get<double>(), 30.0);
    // p95: idx=3.8 → 40 + 0.8*(50-40) = 48.0
    ASSERT_DOUBLE_EQ(report["p95"].get<double>(), 48.0);
    // p99: idx=3.96 → 40 + 0.96*(50-40) = 49.6
    ASSERT_DOUBLE_EQ(report["p99"].get<double>(), 49.6);
}

TEST_F(StatisticsTest, PercentileStatsCollectorKeepsLargeAndSmallValuesFinite) {
    const auto report = [](const char* first, const char* second) {
        PercentileStatsCollector collector("v", {25.0, 50.0});
        for (const auto* text : {first, second}) {
            LogEntry entry;
            entry.customFields["v"] = text;
            collector.collect(entry);
        }
        return collector.generateReport();
    };
    const auto opposite = report("-1e308", "1e308");
    EXPECT_DOUBLE_EQ(opposite["mean"].get<double>(), 0.0);
    EXPECT_DOUBLE_EQ(opposite["p25"].get<double>(), -5e307);
    EXPECT_DOUBLE_EQ(opposite["p50"].get<double>(), 0.0);
#if LDBL_MAX_EXP > DBL_MAX_EXP
    EXPECT_DOUBLE_EQ(opposite["stddev"].get<double>(), 1e308);
    EXPECT_DOUBLE_EQ(report("1e308", "1.6e308")["mean"].get<double>(), 1.3e308);
    EXPECT_DOUBLE_EQ(report("1e-200", "3e-200")["stddev"].get<double>(), 1e-200);
#endif
}

TEST_F(StatisticsTest, PercentileStatsCollectorReadsPrefixedCustomFields) {
    PercentileStatsCollector duration("custom.ms"), host("custom.host");
    LogEntry entry;
    entry.host = "7";
    entry.customFields = {{"ms", "10"}};
    for (const char* prefixed : {"", "30"}) {
        if (*prefixed) entry.customFields["custom.ms"] = prefixed; // An exact name comes first, as in exports.
        duration.collect(entry);
        host.collect(entry);
    }
    const json report = duration.generateReport();
    EXPECT_EQ(report["count"], 2);
    EXPECT_EQ(report["min"], 10);
    EXPECT_EQ(report["max"], 30);
    EXPECT_EQ(host.generateReport()["count"], 0);
}

TEST_F(StatisticsTest, PercentilesMatchSortedSamplesAcrossReports) {
    const std::vector<double> percentiles{99, 12.5, 100, 50, 0.1, 80, 12.5};
    PercentileStatsCollector collector("sample", percentiles);
    std::vector<double> samples;
    LogEntry entry;
    for (int i = 1; i <= 257; ++i) {
        const int value = (i * 43) % 101 - 50;
        entry.customFields["sample"] = std::to_string(value);
        collector.collect(entry);
        samples.push_back(value);
        if (i != 38 && i != 101 && i != 257) continue;

        SCOPED_TRACE(i);
        const auto report = collector.generateReport();
        auto sorted = samples;
        std::ranges::sort(sorted);
        EXPECT_EQ(report.at("count"), sorted.size());
        EXPECT_EQ(report.at("min"), sorted.front());
        EXPECT_EQ(report.at("max"), sorted.back());
        for (const double p : percentiles) {
            SCOPED_TRACE(p);
            const double rank = p / 100.0 * (sorted.size() - 1);
            const auto lo = static_cast<size_t>(rank);
            const auto hi = std::min(lo + 1, sorted.size() - 1);
            const double expected = sorted[lo] + (rank - lo) * (sorted[hi] - sorted[lo]);
            EXPECT_DOUBLE_EQ(report.at(stats::detail::percentileKey(p)).get<double>(), expected);
        }
        EXPECT_EQ(collector.generateReport(), report);
    }
}

TEST_F(StatisticsTest, PercentileStatsCollectorSkipsNonNumericAndAbsent) {
    PercentileStatsCollector collector("latency_ms");
    LogEntry good;
    good.message = "ok";
    good.customFields["latency_ms"] = "100";
    collector.collect(good);

    LogEntry bad;
    bad.message = "bad";
    bad.customFields["latency_ms"] = "not_a_number";
    collector.collect(bad);

    LogEntry absent;
    absent.message = "absent";
    collector.collect(absent);

    const json report = collector.generateReport();
    ASSERT_EQ(report["count"], 1u);
    ASSERT_DOUBLE_EQ(report["p50"].get<double>(), 100.0);
}

TEST_F(StatisticsTest, PercentileStatsCollectorAcceptsUnitsAndRejectsInvalidNumbers) {
    PercentileStatsCollector collector("value");
    LogEntry entry;
    for (const auto& [text, expected] : {
             std::pair{" \t12ms\r\n", 12.0}, {"1.5s", 1.5}, {"85%", 85.0}, {"-2e2", -200.0},
             {"42ms.", 42.0}, {"85%.", 85.0}, {"5MB/s.", 5.0}, {"42.", 42.0}, {"+12", 12.0}, {"+85%", 85.0}, {"12 ms", 12.0}, {"12µs", 12.0}, {"2x", 2.0},
             {"5MB/s", 5.0}, {"1.5 KiB/s", 1.5}, {"20req/s", 20.0}, {"5x/s", 5.0},
             {"9 MB / s", 9.0}, {"5xfer/s", 5.0}, {"5/s", 5.0}, {"12 / min", 12.0}}) {
        SCOPED_TRACE(text);
        entry.customFields["value"] = text;
        collector.collect(entry);
        const json report = collector.generateReport();
        ASSERT_EQ(report["count"], 1u);
        EXPECT_DOUBLE_EQ(report["p50"].get<double>(), expected);
        collector.reset();
    }

    for (const char* text : {"192.168.1.1", "10:00:00", "nan", "inf", "-inf", "1e999",
                             "5/8", "5/", "5//s", "5MB/", "5MB//s", "5MB/s/s", "5MB/2", "5%/s", "5M B/s", "0xFF/s",
                             "12ms2", "12ms..", "10.0.0.1.", "12%%", "12ms%", "12 34", "0xFF", "0x10", "-0XFF", "+-5", "++5", "+", " \t "}) {
        SCOPED_TRACE(text);
        entry.customFields["value"] = text;
        collector.collect(entry);
        const json report = collector.generateReport();
        EXPECT_EQ(report.at("count"), 0u);
        EXPECT_TRUE(report.at("p50").is_null());
        collector.reset();
    }
}

TEST_F(StatisticsTest, PercentileStatsCollectorEmptyReturnsNullPercentiles) {
    PercentileStatsCollector collector("latency_ms");
    const json report = collector.generateReport();
    ASSERT_EQ(report.at("count"), 0u);
    ASSERT_TRUE(report.at("p50").is_null());
    ASSERT_TRUE(report.at("p95").is_null());
    ASSERT_TRUE(report.at("p99").is_null());
}

TEST_F(StatisticsTest, PercentileStatsRoundTrip) {
    ASSERT_EQ(Utils::statisticTypeToString(StatisticType::PERCENTILE_STATS), "PERCENTILE_STATS");
    auto opt = Utils::stringToStatisticType("PERCENTILE_STATS");
    ASSERT_TRUE(opt.has_value());
    ASSERT_EQ(*opt, StatisticType::PERCENTILE_STATS);
}

TEST_F(StatisticsTest, CreateCollectorFactoryPercentileStats) {
    StatisticConfig config;
    config.type = StatisticType::PERCENTILE_STATS;
    config.params["field"] = "latency_ms";
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    ASSERT_EQ(collector->getName(), "percentile_stats");
}

TEST_F(StatisticsTest, CreateCollectorFactoryPercentileStatsMissingField) {
    StatisticConfig config;
    config.type = StatisticType::PERCENTILE_STATS;
    auto collector = Statistics::createCollector(config);
    ASSERT_EQ(collector, nullptr);
}

TEST_F(StatisticsTest, ParsePercentileList) {
    std::vector<double> out;
    ASSERT_TRUE(stats::detail::parsePercentileList("50,90,99.9", out));
    ASSERT_EQ(out.size(), 3u);
    EXPECT_DOUBLE_EQ(out[0], 50.0);
    EXPECT_DOUBLE_EQ(out[1], 90.0);
    EXPECT_DOUBLE_EQ(out[2], 99.9);

    ASSERT_TRUE(stats::detail::parsePercentileList("50;90", out));
    ASSERT_EQ(out.size(), 2u);
    EXPECT_DOUBLE_EQ(out[0], 50.0);
    EXPECT_DOUBLE_EQ(out[1], 90.0);

    ASSERT_TRUE(stats::detail::parsePercentileList("  50 , 90 ", out));  // trimmed
    ASSERT_EQ(out.size(), 2u);

    ASSERT_TRUE(stats::detail::parsePercentileList("\v+50;\n90,\f99.5\r\n", out));
    EXPECT_EQ(out, (std::vector<double>{50, 90, 99.5}));

    ASSERT_TRUE(stats::detail::parsePercentileList("100", out));  // boundary accepted
    ASSERT_EQ(out.size(), 1u);
    EXPECT_DOUBLE_EQ(out[0], 100.0);

    for (const char* bad : {"0", "-5", "150", "abc", "", "50,", "99.9ms", "nan", "inf", "1e999",
                            "50;\r\n;90", "5\n0;90", "50;\nabc", "50;101\r\n"}) {
        EXPECT_FALSE(stats::detail::parsePercentileList(bad, out))
            << "'" << bad << "' should be rejected";
    }
}

TEST_F(StatisticsTest, CreateCollectorFactoryPercentileStatsCustomPercentiles) {
    StatisticConfig config;
    config.type = StatisticType::PERCENTILE_STATS;
    config.params["field"] = "latency_ms";
    config.params["percentiles"] = "50;90";
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    for (const char* v : {"10.0", "20.0"}) {
        LogEntry e;
        e.message = "test";
        e.customFields["latency_ms"] = v;
        collector->collect(e);
    }
    const json report = collector->generateReport();
    EXPECT_TRUE(report.contains("p50"));
    EXPECT_TRUE(report.contains("p90"));
    EXPECT_FALSE(report.contains("p95"));
    EXPECT_FALSE(report.contains("p99"));
}

TEST_F(StatisticsTest, CreateCollectorFactoryPercentileStatsMalformedPercentilesUsesDefault) {
    StatisticConfig config;
    config.type = StatisticType::PERCENTILE_STATS;
    config.params["field"] = "latency_ms";
    config.params["percentiles"] = "bad";
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    LogEntry e;
    e.message = "test";
    e.customFields["latency_ms"] = "10.0";
    collector->collect(e);
    const json report = collector->generateReport();
    EXPECT_TRUE(report.contains("p50"));
    EXPECT_TRUE(report.contains("p95"));
    EXPECT_TRUE(report.contains("p99"));
}

TEST_F(StatisticsTest, PercentileStatsCollectorSingleValue) {
    PercentileStatsCollector collector("latency_ms");
    LogEntry e;
    e.message = "test";
    e.customFields["latency_ms"] = "42.0";
    collector.collect(e);
    const json report = collector.generateReport();
    ASSERT_EQ(report["count"], 1u);
    ASSERT_DOUBLE_EQ(report["p50"].get<double>(), 42.0);
    ASSERT_DOUBLE_EQ(report["p95"].get<double>(), 42.0);
    ASSERT_DOUBLE_EQ(report["p99"].get<double>(), 42.0);
}

TEST_F(StatisticsTest, PercentileStatsCollectorTwoValues) {
    PercentileStatsCollector collector("latency_ms");
    for (const char* v : {"10.0", "20.0"}) {
        LogEntry e;
        e.message = "test";
        e.customFields["latency_ms"] = v;
        collector.collect(e);
    }
    const json report = collector.generateReport();
    ASSERT_EQ(report["count"], 2u);
    // p50: idx=0.5*1=0.5, lo=0, frac=0.5 → 10+0.5*10=15
    ASSERT_DOUBLE_EQ(report["p50"].get<double>(), 15.0);
    // p99: idx=0.99*1=0.99, lo=0, frac=0.99 → 10+0.99*10=19.9
    ASSERT_DOUBLE_EQ(report["p99"].get<double>(), 19.9);
}

TEST_F(StatisticsTest, PercentileStatsCollectorCustomPercentiles) {
    PercentileStatsCollector collector("latency_ms", {50.0, 90.0, 99.9});
    for (const char* v : {"10.0", "20.0"}) {
        LogEntry e;
        e.message = "test";
        e.customFields["latency_ms"] = v;
        collector.collect(e);
    }
    const json report = collector.generateReport();
    ASSERT_EQ(report["count"], 2u);
    // Only the requested percentile keys are present.
    EXPECT_TRUE(report.contains("p50"));
    EXPECT_TRUE(report.contains("p90"));
    EXPECT_TRUE(report.contains("p99.9"));
    EXPECT_FALSE(report.contains("p95"));
    EXPECT_FALSE(report.contains("p99"));
    // Linear interpolation over [10, 20]: p50→15, p90→19, p99.9→19.99.
    EXPECT_NEAR(report["p50"].get<double>(), 15.0, 1e-9);
    EXPECT_NEAR(report["p90"].get<double>(), 19.0, 1e-9);
    EXPECT_NEAR(report["p99.9"].get<double>(), 19.99, 1e-9);
}

TEST_F(StatisticsTest, NearbyPercentilesHaveDistinctReportKeys) {
    PercentileStatsCollector collector("id", {50, 99.9, 99.9999, 99.99991});
    const auto empty = collector.generateReport();
    EXPECT_TRUE(empty.contains("p99.9999") && empty.at("p99.9999").is_null());
    EXPECT_TRUE(empty.contains("p99.99991") && empty.at("p99.99991").is_null());

    LogEntry entry;
    for (const auto id : {0, 100}) {
        entry.id = id;
        collector.collect(entry);
    }
    const auto report = collector.generateReport();
    EXPECT_DOUBLE_EQ(report.at("p50").get<double>(), 50.0);
    EXPECT_DOUBLE_EQ(report.at("p99.9").get<double>(), 99.9);
    EXPECT_DOUBLE_EQ(report.at("p99.9999").get<double>(), 99.9999);
    EXPECT_DOUBLE_EQ(report.at("p99.99991").get<double>(), 99.99991);
}

TEST_F(StatisticsTest, PercentileListAndReportKeysIgnoreDecimalCommaLocale) {
    struct RestoreLocale {
        std::locale cpp;
        std::string c = std::setlocale(LC_ALL, nullptr);
        ~RestoreLocale() {
            std::locale::global(cpp);
            std::setlocale(LC_ALL, c.c_str());
        }
    } restore;
    try {
        std::locale::global(std::locale("tr_TR.UTF-8"));
    } catch (const std::runtime_error&) {
        GTEST_SKIP() << "tr_TR.UTF-8 is unavailable";
    }

    std::vector<double> percentiles;
    EXPECT_TRUE(stats::detail::parsePercentileList("+50;99.9", percentiles));
    EXPECT_EQ(percentiles, (std::vector<double>{50, 99.9}));
    PercentileStatsCollector collector("id", {50, 99.9});
    const auto report = collector.generateReport();
    EXPECT_TRUE(report.contains("p50"));
    EXPECT_TRUE(report.contains("p99.9"));
}

namespace {
const PercentileStatsCollector startupDefault("id"), startupEmpty("id", {}), startupCustom("id", {75});
}

TEST_F(StatisticsTest, PercentilesBeforeMain) {
    LogEntry entry;
    entry.id = 48;
    for (auto collector : {startupDefault, startupEmpty}) {
        collector.collect(entry);
        const auto report = collector.generateReport();
        for (const auto* key : {"p50", "p95", "p99"}) EXPECT_EQ(report.at(key), 48);
    }
    auto custom = startupCustom;
    custom.collect(entry);
    const auto report = custom.generateReport();
    EXPECT_EQ(report.at("p75"), 48);
    EXPECT_FALSE(report.contains("p50"));
}

TEST_F(StatisticsTest, PercentileStatsCollectorEmptyCustomFallsBackToDefault) {
    PercentileStatsCollector collector("latency_ms", {});
    LogEntry e;
    e.message = "test";
    e.customFields["latency_ms"] = "42.0";
    collector.collect(e);
    const json report = collector.generateReport();
    EXPECT_TRUE(report.contains("p50"));
    EXPECT_TRUE(report.contains("p95"));
    EXPECT_TRUE(report.contains("p99"));
}

TEST_F(StatisticsTest, PercentileStatsCollectorDropsOutOfRangePercentiles) {
    PercentileStatsCollector collector("latency_ms", {0, 101, -5, 25, 100});
    const json report = collector.generateReport();
    EXPECT_FALSE(report.contains("p0"));
    EXPECT_FALSE(report.contains("p101"));
    EXPECT_FALSE(report.contains("p-5"));
    EXPECT_FALSE(report.contains("p50"));
    EXPECT_TRUE(report.contains("p25"));
    EXPECT_TRUE(report.contains("p100"));

    PercentileStatsCollector invalidOnly("latency_ms", {0, 101, -5});
    const json defaultReport = invalidOnly.generateReport();
    EXPECT_TRUE(defaultReport.contains("p50"));
    EXPECT_TRUE(defaultReport.contains("p95"));
    EXPECT_TRUE(defaultReport.contains("p99"));
}

TEST_F(StatisticsTest, PercentileStatsCollectorReportsMinMaxMean) {
    PercentileStatsCollector collector("latency_ms");
    for (const char* v : {"10.0", "20.0", "30.0"}) {
        LogEntry e;
        e.message = "test";
        e.customFields["latency_ms"] = v;
        collector.collect(e);
    }
    const json report = collector.generateReport();
    ASSERT_EQ(report["count"], 3u);
    EXPECT_DOUBLE_EQ(report["min"].get<double>(), 10.0);
    EXPECT_DOUBLE_EQ(report["max"].get<double>(), 30.0);
    EXPECT_DOUBLE_EQ(report["mean"].get<double>(), 20.0);
}

TEST_F(StatisticsTest, PercentileStatsCollectorEmptyReportsNullMinMaxMean) {
    PercentileStatsCollector collector("latency_ms");
    const json report = collector.generateReport();
    ASSERT_EQ(report.at("count"), 0u);
    EXPECT_TRUE(report.at("min").is_null());
    EXPECT_TRUE(report.at("max").is_null());
    EXPECT_TRUE(report.at("mean").is_null());
    EXPECT_TRUE(report.at("stddev").is_null());
}

TEST_F(StatisticsTest, PercentileStatsCollectorReportsStdDev) {
    PercentileStatsCollector collector("latency_ms");
    for (const char* v : {"10.0", "20.0", "30.0"}) {
        LogEntry e;
        e.message = "test";
        e.customFields["latency_ms"] = v;
        collector.collect(e);
    }
    const json report = collector.generateReport();
    ASSERT_EQ(report["count"], 3u);
    EXPECT_DOUBLE_EQ(report["mean"].get<double>(), 20.0);
    // Population stddev of {10,20,30}: sqrt(((10)^2+0+(10)^2)/3) = sqrt(200/3).
    EXPECT_NEAR(report["stddev"].get<double>(), 8.16496580927726, 1e-9);
}

TEST_F(StatisticsTest, PercentileStatsCollectorStdDevZeroForIdenticalValues) {
    PercentileStatsCollector collector("latency_ms");
    for (int i = 0; i < 4; ++i) {
        LogEntry e;
        e.message = "test";
        e.customFields["latency_ms"] = "42.0";
        collector.collect(e);
    }
    const json report = collector.generateReport();
    EXPECT_DOUBLE_EQ(report["stddev"].get<double>(), 0.0);
}

TEST_F(StatisticsTest, PercentileStatsCollectorReset) {
    PercentileStatsCollector collector("latency_ms");
    LogEntry e1;
    e1.message = "first";
    e1.customFields["latency_ms"] = "100.0";
    collector.collect(e1);
    collector.reset();

    LogEntry e2;
    e2.message = "second";
    e2.customFields["latency_ms"] = "7.0";
    collector.collect(e2);

    const json report = collector.generateReport();
    ASSERT_EQ(report["count"], 1u);
    ASSERT_DOUBLE_EQ(report["p50"].get<double>(), 7.0);
}

TEST_F(StatisticsTest, MovingAverageRateCollectorBasic) {
    // 6 entries across 3 buckets (2 per bucket) with bucket=10s
    MovingAverageRateCollector collector(10);
    auto base = std::chrono::system_clock::from_time_t(1000);
    for (int b = 0; b < 3; ++b) {
        LogEntry e1, e2;
        e1.message = "a"; e1.timestamp = base + std::chrono::seconds(b * 10);
        e2.message = "b"; e2.timestamp = base + std::chrono::seconds(b * 10 + 4);
        collector.collect(e1);
        collector.collect(e2);
    }
    const json report = collector.generateReport();
    ASSERT_EQ(report["name"], "moving_average_rate");
    ASSERT_EQ(report["bucket_seconds"], 10);
    ASSERT_EQ(report["bucket_count"], 3);
    ASSERT_EQ(report["total_entries"], 6);
    ASSERT_DOUBLE_EQ(report["mean_per_bucket"].get<double>(), 2.0);
    ASSERT_EQ(report["min_per_bucket"], 2);
    ASSERT_EQ(report["max_per_bucket"], 2);
}

TEST_F(StatisticsTest, MovingAverageIncludesQuietMinutesUntilLateEntriesFillThem) {
    MovingAverageRateCollector collector(60);
    const auto base = std::chrono::system_clock::time_point{} + 10h;
    LogEntry entry;
    for (const auto offset : {180s, 0s}) {
        entry.timestamp = base + offset;
        collector.collect(entry);
    }
    const auto sparse = collector.generateReport();
    EXPECT_EQ(sparse.at("bucket_count"), 4);
    EXPECT_EQ(sparse.at("total_entries"), 2);
    EXPECT_EQ(sparse.at("mean_per_bucket"), 0.5);
    EXPECT_EQ(sparse.at("min_per_bucket"), 0);
    EXPECT_EQ(sparse.at("max_per_bucket"), 1);

    for (const auto offset : {179s, 61s, 60s}) {
        entry.timestamp = base + offset;
        collector.collect(entry);
    }
    const auto filled = collector.generateReport();
    EXPECT_EQ(filled.at("bucket_count"), 4);
    EXPECT_EQ(filled.at("mean_per_bucket"), 1.25);
    EXPECT_EQ(filled.at("min_per_bucket"), 1);
    EXPECT_EQ(filled.at("max_per_bucket"), 2);
}

TEST_F(StatisticsTest, MovingAverageCountsWideSparseSpansAcrossTheEpoch) {
    MovingAverageRateCollector collector(1);
    LogEntry entry;
    for (const auto offset : {-2000000000s, 2000000000s}) {
        entry.timestamp = std::chrono::system_clock::time_point{} + offset;
        collector.collect(entry);
    }
    const auto report = collector.generateReport();
    EXPECT_EQ(report.at("bucket_count"), 4000000001LL);
    EXPECT_DOUBLE_EQ(report.at("mean_per_bucket").get<double>(), 2.0 / 4000000001.0);
    EXPECT_EQ(report.at("min_per_bucket"), 0);
    EXPECT_EQ(report.at("max_per_bucket"), 1);
}

TEST_F(StatisticsTest, TimeBucketsAlignAcrossTheEpoch) {
    TimeBucketHistogramCollector histogram(60);
    MovingAverageRateCollector rate(60);
    const std::chrono::milliseconds offsets[]{-60s, -1s, -1ms, 0s, 59s, 60s};
    for (const auto offset : offsets) {
        LogEntry entry;
        entry.timestamp = std::chrono::system_clock::time_point{} + offset;
        histogram.collect(entry);
        rate.collect(entry);
    }

    const json histogramReport = histogram.generateReport();
    const json expectedBuckets = {
        {{"start_time", -60}, {"count", 3}},
        {{"start_time", 0}, {"count", 2}},
        {{"start_time", 60}, {"count", 1}},
    };
    EXPECT_EQ(histogramReport["buckets"], expectedBuckets);

    const json rateReport = rate.generateReport();
    EXPECT_EQ(rateReport["bucket_count"], 3);
    EXPECT_DOUBLE_EQ(rateReport["mean_per_bucket"].get<double>(), 2.0);
    EXPECT_EQ(rateReport["min_per_bucket"], 1);
    EXPECT_EQ(rateReport["max_per_bucket"], 3);
}

TEST_F(StatisticsTest, MovingAverageRateCollectorSkipsNoTimestamp) {
    MovingAverageRateCollector collector(60);
    LogEntry e;
    e.message = "no timestamp";
    collector.collect(e);
    const json report = collector.generateReport();
    ASSERT_EQ(report.at("bucket_count"), 0);
    ASSERT_EQ(report.at("total_entries"), 0);
    ASSERT_TRUE(report.at("mean_per_bucket").is_null());
    EXPECT_TRUE(report.at("min_per_bucket").is_null());
    EXPECT_TRUE(report.at("max_per_bucket").is_null());
}

TEST_F(StatisticsTest, MovingAverageRateCollectorMinMax) {
    // bucket 0: 3 entries, bucket 1: 1 entry
    MovingAverageRateCollector collector(10);
    auto base = std::chrono::system_clock::from_time_t(2000);
    for (int i = 0; i < 3; ++i) {
        LogEntry e; e.message = "x"; e.timestamp = base;
        collector.collect(e);
    }
    LogEntry e2; e2.message = "y"; e2.timestamp = base + std::chrono::seconds(10);
    collector.collect(e2);
    const json report = collector.generateReport();
    ASSERT_EQ(report["min_per_bucket"], 1);
    ASSERT_EQ(report["max_per_bucket"], 3);
    ASSERT_DOUBLE_EQ(report["mean_per_bucket"].get<double>(), 2.0);
}

TEST_F(StatisticsTest, MovingAverageRateRoundTrip) {
    ASSERT_EQ(Utils::statisticTypeToString(StatisticType::MOVING_AVERAGE_RATE), "MOVING_AVERAGE_RATE");
    auto opt = Utils::stringToStatisticType("MOVING_AVERAGE_RATE");
    ASSERT_TRUE(opt.has_value());
    ASSERT_EQ(*opt, StatisticType::MOVING_AVERAGE_RATE);
}

TEST_F(StatisticsTest, CreateCollectorFactoryMovingAverageRateDefault) {
    StatisticConfig config;
    config.type = StatisticType::MOVING_AVERAGE_RATE;
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    ASSERT_EQ(collector->getName(), "moving_average_rate");
}

TEST_F(StatisticsTest, CreateCollectorFactoryMovingAverageRateBucketParam) {
    StatisticConfig config;
    config.type = StatisticType::MOVING_AVERAGE_RATE;
    config.params["bucket"] = "30";
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    const json report = collector->generateReport();
    ASSERT_EQ(report["bucket_seconds"], 30);
}

TEST_F(StatisticsTest, MovingAverageRateCollectorReset) {
    MovingAverageRateCollector collector(10);
    auto base = std::chrono::system_clock::from_time_t(5000);
    LogEntry e1; e1.message = "pre"; e1.timestamp = base;
    collector.collect(e1);
    collector.reset();

    LogEntry e2; e2.message = "post"; e2.timestamp = base + std::chrono::seconds(10);
    collector.collect(e2);

    const json report = collector.generateReport();
    ASSERT_EQ(report["bucket_count"], 1);
    ASSERT_EQ(report["total_entries"], 1);
    ASSERT_DOUBLE_EQ(report["mean_per_bucket"].get<double>(), 1.0);
}

TEST_F(StatisticsTest, EntryRateAndGapsSpanThreeCenturies) {
    using namespace std::chrono;
    EntryRateCollector rate;
    GapDetectorCollector gaps;
    for (const auto date : {sys_days{year{2200}/January/1}, sys_days{year{1900}/January/1}}) {
        LogEntry entry;
        entry.timestamp = date;
        rate.collect(entry);
        gaps.collect(entry);
    }

    const auto rateReport = rate.generateReport();
    EXPECT_EQ(rateReport["duration_sec"], 9467107200LL);
    EXPECT_DOUBLE_EQ(rateReport["average_rate_per_sec"].get<double>(), 2.0 / 9467107200.0);
    const bool hadZone = std::getenv("TZ") != nullptr;
    const std::string previous = hadZone ? std::getenv("TZ") : "";
    setenv("TZ", "UTC0", 1);
    tzset();
    const auto gapReport = gaps.generateReport();
    if (hadZone) setenv("TZ", previous.c_str(), 1);
    else unsetenv("TZ");
    tzset();

    ASSERT_EQ(gapReport["gap_count"], 1);
    ASSERT_EQ(gapReport["gaps"].size(), 1u);
    EXPECT_EQ(gapReport["gaps"][0]["duration_ms"], 9467107200000LL);
    EXPECT_EQ(gapReport["gaps"][0]["start"], "1900-01-01 00:00:00");
    EXPECT_EQ(gapReport["gaps"][0]["end"], "2200-01-01 00:00:00");
}

TEST_F(StatisticsTest, EntryRateUsesTheFullSpanAcrossASecondBoundary) {
    EntryRateCollector collector;
    LogEntry entry;
    entry.timestamp = std::chrono::system_clock::time_point{} - 1ms;
    collector.collect(entry);
    collector.collect(entry);
    EXPECT_EQ(collector.generateReport().at("average_rate_per_sec"), 2);

    collector.reset();
    collector.collect(entry);
    *entry.timestamp += 2500us;
    collector.collect(entry);
    const auto report = collector.generateReport();
    EXPECT_EQ(report.at("duration_sec"), 0);
    EXPECT_DOUBLE_EQ(report.at("average_rate_per_sec").get<double>(), 800.0);
}

TEST_F(StatisticsTest, GapThresholdUsesClockPrecision) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    const auto start = std::chrono::system_clock::time_point{} + 999750us;
    const std::chrono::nanoseconds spans[]{2ms - 1ns, 2ms, 2ms + 1ns, 2500us};
    for (const auto span : spans) {
        SCOPED_TRACE(span.count());
        GapDetectorCollector gaps(2);
        GapDetectorCollector large(std::numeric_limits<long long>::max());
        for (const auto time : {start, start + span}) {
            LogEntry entry;
            entry.timestamp = time;
            gaps.collect(entry);
            large.collect(entry);
        }
        EXPECT_EQ(large.generateReport().at("gap_count"), 0);
        const auto report = gaps.generateReport();
        if (span <= 2ms) {
            EXPECT_EQ(report.at("gap_count"), 0);
            EXPECT_TRUE(report.at("gaps").empty());
        } else {
            ASSERT_EQ(report.at("gap_count"), 1);
            EXPECT_DOUBLE_EQ(report.at("gaps").at(0).at("duration_ms").get<double>(), span.count() / 1e6);
        }
    }
}

TEST_F(StatisticsTest, OrderedGapsAvoidTimestampCopyAndLateEntriesSplitGaps) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    GapDetectorCollector collector(1000);
    const auto base = std::chrono::system_clock::time_point{};
    LogEntry entry;
    entry.timestamp = base;
    constexpr size_t repeats = 4096;
    for (size_t i = 0; i < repeats; ++i) collector.collect(entry);
    entry.timestamp = base + 6s;
    collector.collect(entry);

    largestAllocation = 0;
    const auto ordered = collector.generateReport();
    const auto largest = largestAllocation;
    EXPECT_LT(largest, repeats * sizeof(base));
    ASSERT_EQ(ordered.at("gap_count"), 1);
    EXPECT_EQ(ordered.at("gaps").at(0).at("duration_ms"), 6000);

    entry.timestamp = base + 2s;
    collector.collect(entry);
    const auto split = collector.generateReport();
    EXPECT_EQ(split.at("gap_count"), 2);
    EXPECT_EQ(split.at("gaps"), (json{
        {{"start", "1970-01-01 00:00:00"}, {"end", "1970-01-01 00:00:02"}, {"duration_ms", 2000}},
        {{"start", "1970-01-01 00:00:02"}, {"end", "1970-01-01 00:00:06"}, {"duration_ms", 4000}}
    }));
    EXPECT_EQ(collector.generateReport(), split);
}

TEST_F(StatisticsTest, GapDetectorCollectorDetectsGap) {
    GapDetectorCollector collector(100);
    auto base = std::chrono::system_clock::from_time_t(10000);
    LogEntry e0, e1, e2;
    e0.message = "a"; e0.timestamp = base;
    e1.message = "b"; e1.timestamp = base + std::chrono::milliseconds(50);
    e2.message = "c"; e2.timestamp = base + std::chrono::milliseconds(300);
    collector.collect(e0);
    collector.collect(e1);
    collector.collect(e2);
    const json report = collector.generateReport();
    ASSERT_EQ(report["gap_count"], 1);
    ASSERT_EQ(report["gaps"].size(), 1u);
    ASSERT_EQ(report["gaps"][0]["duration_ms"], 250);
}

TEST_F(StatisticsTest, GapDetectorCollectorSkipsBelowThreshold) {
    GapDetectorCollector collector(100);
    auto base = std::chrono::system_clock::from_time_t(20000);
    LogEntry e0, e1, e2;
    e0.message = "a"; e0.timestamp = base;
    e1.message = "b"; e1.timestamp = base + std::chrono::milliseconds(50);
    e2.message = "c"; e2.timestamp = base + std::chrono::milliseconds(80);
    collector.collect(e0);
    collector.collect(e1);
    collector.collect(e2);
    const json report = collector.generateReport();
    ASSERT_EQ(report.at("gap_count"), 0);
    ASSERT_TRUE(report.at("gaps").is_array());
    ASSERT_TRUE(report.at("gaps").empty());
}

TEST_F(StatisticsTest, GapDetectorCollectorSkipsNoTimestamp) {
    GapDetectorCollector collector(100);
    LogEntry e;
    e.message = "no ts";
    collector.collect(e);
    collector.collect(entries.front());
    const json report = collector.generateReport();
    ASSERT_EQ(report.at("gap_count"), 0);
    ASSERT_TRUE(report.at("gaps").is_array());
    ASSERT_TRUE(report.at("gaps").empty());
}

TEST_F(StatisticsTest, GapDetectorCollectorEmpty) {
    GapDetectorCollector collector(100);
    const json report = collector.generateReport();
    ASSERT_EQ(report.at("name"), "gap_detector");
    ASSERT_EQ(report.at("gap_count"), 0);
    ASSERT_TRUE(report.at("gaps").is_array());
    ASSERT_TRUE(report.at("gaps").empty());
}

TEST_F(StatisticsTest, TimeBucketHistogramCollectorReset) {
    TimeBucketHistogramCollector collector(10);
    auto base = std::chrono::system_clock::from_time_t(10000);
    LogEntry e0; e0.message = "pre"; e0.timestamp = base;
    collector.collect(e0);
    collector.reset();

    LogEntry e1; e1.message = "post"; e1.timestamp = base + std::chrono::seconds(20);
    collector.collect(e1);
    const json report = collector.generateReport();
    ASSERT_EQ(report["buckets"].size(), 1u); // only post-reset bucket
}

TEST_F(StatisticsTest, GapDetectorCollectorReset) {
    GapDetectorCollector collector(100);
    auto base = std::chrono::system_clock::from_time_t(30000);
    LogEntry e0, e1;
    e0.message = "pre0"; e0.timestamp = base;
    e1.message = "pre1"; e1.timestamp = base + std::chrono::milliseconds(500);
    collector.collect(e0);
    collector.collect(e1);
    collector.reset();

    auto base2 = std::chrono::system_clock::from_time_t(40000);
    LogEntry e2, e3;
    e2.message = "post0"; e2.timestamp = base2;
    e3.message = "post1"; e3.timestamp = base2 + std::chrono::milliseconds(50);
    collector.collect(e2);
    collector.collect(e3);
    const json report = collector.generateReport();
    ASSERT_EQ(report["gap_count"], 0);
}

TEST_F(StatisticsTest, GapDetectorRoundTrip) {
    ASSERT_EQ(Utils::statisticTypeToString(StatisticType::FIND_GAPS), "FIND_GAPS");
    auto opt = Utils::stringToStatisticType("FIND_GAPS");
    ASSERT_TRUE(opt.has_value());
    ASSERT_EQ(*opt, StatisticType::FIND_GAPS);
}

TEST_F(StatisticsTest, CreateCollectorFactoryGapDetectorThresholdParam) {
    StatisticConfig config;
    config.type = StatisticType::FIND_GAPS;
    EXPECT_EQ(Statistics::createCollector(config)->generateReport()["threshold_ms"], 1000); // the documented default
    // The second threshold, 35 days, does not fit into an int.
    for (const long long threshold : {200LL, 3'000'000'000LL}) {
        config.params["threshold_ms"] = std::to_string(threshold);
        auto collector = Statistics::createCollector(config);
        ASSERT_NE(collector, nullptr);
        ASSERT_EQ(collector->getName(), "gap_detector");
        const json report = collector->generateReport();
        ASSERT_EQ(report["threshold_ms"], threshold);
    }
}

TEST_F(StatisticsTest, EntryRateCollectorBasic) {
    EntryRateCollector collector;
    auto base = std::chrono::system_clock::from_time_t(50000);
    for (int i = 0; i < 4; ++i) {
        LogEntry e;
        e.message = "x";
        e.timestamp = base + std::chrono::seconds(i == 3 ? 4 : i);
        collector.collect(e);
    }
    const json report = collector.generateReport();
    ASSERT_EQ(report["total_entries"], 4);
    ASSERT_EQ(report["duration_sec"], 4);
    ASSERT_NEAR(report["average_rate_per_sec"].get<double>(), 1.0, 0.01);
}

TEST_F(StatisticsTest, EntryRateStartsWithTheSecondTimestamp) {
    EntryRateCollector collector;
    LogEntry e;
    e.message = "only";
    e.timestamp = std::chrono::system_clock::from_time_t(60000);
    collector.collect(e);
    const json report = collector.generateReport();
    ASSERT_EQ(report["total_entries"], 1);
    ASSERT_EQ(report["duration_sec"], 0);
    ASSERT_EQ(report["average_rate_per_sec"], 0);

    e.timestamp = *e.timestamp + 4s;
    collector.collect(e);
    const auto pair = collector.generateReport();
    EXPECT_EQ(pair.at("duration_sec"), 4);
    EXPECT_EQ(pair.at("average_rate_per_sec"), 0.5);
}

TEST_F(StatisticsTest, EntryRateCollectorReportsUnsortedEntriesConcurrently) {
    using namespace std::chrono_literals;
    const auto base = std::chrono::system_clock::from_time_t(50000);
    EntryRateCollector sorted;
    EntryRateCollector unsorted;
    LogEntry entry;
    for (const auto offset : {0ms, 1000ms, 4000ms, 6500ms}) {
        entry.timestamp = base + offset;
        sorted.collect(entry);
    }
    for (const auto offset : {4000ms, 6500ms, 0ms, 1000ms}) {
        entry.timestamp = base + offset;
        unsorted.collect(entry);
    }

    const auto expected = sorted.generateReport();
    EXPECT_EQ(expected["total_entries"], 4);
    EXPECT_EQ(expected["duration_sec"], 6);
    EXPECT_DOUBLE_EQ(expected["average_rate_per_sec"].get<double>(), 4.0 / 6.5);

    std::barrier start(2);
    std::jthread reader([&] {
        start.arrive_and_wait();
        EXPECT_EQ(unsorted.generateReport(), expected);
    });
    start.arrive_and_wait();
    EXPECT_EQ(unsorted.generateReport(), expected);
}

TEST_F(StatisticsTest, EntryRateCollectorReset) {
    EntryRateCollector collector;
    auto base = std::chrono::system_clock::from_time_t(70000);
    for (int i = 0; i < 3; ++i) {
        LogEntry e; e.message = "pre"; e.timestamp = base + std::chrono::seconds(i);
        collector.collect(e);
    }
    collector.reset();
    auto base2 = std::chrono::system_clock::from_time_t(80000);
    for (int i = 0; i < 2; ++i) {
        LogEntry e; e.message = "post"; e.timestamp = base2 + std::chrono::seconds(i);
        collector.collect(e);
    }
    const json report = collector.generateReport();
    ASSERT_EQ(report["total_entries"], 2);
}

TEST_F(StatisticsTest, EntryRateRoundTrip) {
    ASSERT_EQ(Utils::statisticTypeToString(StatisticType::ENTRY_RATE), "ENTRY_RATE");
    auto opt = Utils::stringToStatisticType("ENTRY_RATE");
    ASSERT_TRUE(opt.has_value());
    ASSERT_EQ(*opt, StatisticType::ENTRY_RATE);
}

TEST_F(StatisticsTest, CreateCollectorFactoryEntryRate) {
    StatisticConfig config;
    config.type = StatisticType::ENTRY_RATE;
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    ASSERT_EQ(collector->getName(), "entry_rate");
}

TEST_F(StatisticsTest, CreateCollectorFactoryUniqueMessages) {
    StatisticConfig config;
    config.type = StatisticType::UNIQUE_MESSAGES;
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    ASSERT_EQ(collector->getName(), "unique_messages");
}

TEST_F(StatisticsTest, UniqueMessagesCollectorBasic) {
    UniqueMessagesCollector collector;
    auto makeMsg = [](const std::string& msg) {
        LogEntry e; e.message = msg; return e;
    };
    collector.collect(makeMsg("alpha"));
    collector.collect(makeMsg("beta"));
    collector.collect(makeMsg("alpha"));
    collector.collect(makeMsg("gamma"));
    collector.collect(makeMsg("beta"));
    const json report = collector.generateReport();
    ASSERT_EQ(report.at("total_unique_messages"), 3);
    EXPECT_EQ(report.at("counts"), (json{{"alpha", 2}, {"beta", 2}, {"gamma", 1}}));
}

TEST_F(StatisticsTest, UniqueMessagesCollectorReset) {
    UniqueMessagesCollector collector;
    auto makeMsg = [](const std::string& msg) {
        LogEntry e; e.message = msg; return e;
    };
    collector.collect(makeMsg("x"));
    collector.collect(makeMsg("y"));
    collector.reset();
    collector.collect(makeMsg("z"));
    const json report = collector.generateReport();
    ASSERT_EQ(report["total_unique_messages"], 1);
}

TEST_F(StatisticsTest, TopMessagesCollectorBasic) {
    TopMessagesCollector collector(5);
    auto makeMsg = [](const std::string& msg) {
        LogEntry e; e.message = msg; return e;
    };
    for (int i = 0; i < 3; ++i) collector.collect(makeMsg("A"));
    for (int i = 0; i < 2; ++i) collector.collect(makeMsg("B"));
    const json report = collector.generateReport();
    EXPECT_EQ(report.at("messages"), (json{{{"message", "A"}, {"count", 3}}, {{"message", "B"}, {"count", 2}}}));
}

TEST_F(StatisticsTest, TopMessagesBreakTiesByTextWithoutCopyingExcludedMessages) {
    TopMessagesCollector collector(10);
    EXPECT_TRUE(collector.generateReport().at("messages").empty());
    constexpr size_t longMessageSize = 256 * 1024;
    LogEntry entry;
    entry.message.assign(longMessageSize, 'z');
    collector.collect(entry);
    json expected = json::array();
    for (int i = 1; i < 20000; ++i) {
        entry.message = "message-" + std::to_string(10000 + i);
        collector.collect(entry);
        if (i <= 10) expected.push_back({{"message", entry.message}, {"count", 1}});
        if ((i + 1) % 1000 != 0) continue;

        SCOPED_TRACE(i);
        largestAllocation = 0;
        const auto report = collector.generateReport();
        const auto largest = largestAllocation;
        EXPECT_LT(largest, longMessageSize);
        ASSERT_EQ(report.at("messages"), expected);
    }
    EXPECT_EQ(collector.generateReport().at("messages"), expected);

    collector.collect(entry);
    const auto updated = collector.generateReport();
    EXPECT_EQ(updated.at("messages").at(0), (json{{"message", "message-29999"}, {"count", 2}}));
    EXPECT_EQ(updated.at("messages").at(9), expected.at(8));
}

TEST_F(StatisticsTest, TopMessagesCollectorRespectN) {
    TopMessagesCollector collector(2);
    auto makeMsg = [](const std::string& msg) {
        LogEntry e; e.message = msg; return e;
    };
    for (int i = 0; i < 3; ++i) collector.collect(makeMsg("A"));
    for (int i = 0; i < 2; ++i) collector.collect(makeMsg("B"));
    collector.collect(makeMsg("C"));
    const json report = collector.generateReport();
    ASSERT_EQ(report["messages"].size(), 2u);
}

TEST_F(StatisticsTest, TopMessagesCollectorReset) {
    TopMessagesCollector collector(5);
    auto makeMsg = [](const std::string& msg) {
        LogEntry e; e.message = msg; return e;
    };
    collector.collect(makeMsg("A"));
    collector.collect(makeMsg("A"));
    collector.reset();
    collector.collect(makeMsg("B"));
    const json report = collector.generateReport();
    ASSERT_EQ(report["messages"].size(), 1u);
    ASSERT_EQ(report["messages"][0]["message"], "B");
}

TEST_F(StatisticsTest, LogLevelCountCollectorReset) {
    LogLevelCountCollector collector;
    LogEntry e1, e2;
    e1.level = LogLevel::INFO; e1.message = "i";
    e2.level = LogLevel::ERROR; e2.message = "e";
    collector.collect(e1);
    collector.collect(e2);
    collector.reset();
    LogEntry e3;
    e3.level = LogLevel::WARNING; e3.message = "w";
    collector.collect(e3);
    const json report = collector.generateReport();
    ASSERT_EQ(report["counts"].size(), 1u);
    ASSERT_EQ(report["counts"]["WARNING"], 1);
}

TEST_F(StatisticsTest, FieldValueCountCollectorReset) {
    FieldValueCountCollector collector("level");
    LogEntry e1, e2, e3;
    e1.level = LogLevel::INFO; e2.level = LogLevel::ERROR; e3.level = LogLevel::DEBUG;
    collector.collect(e1);
    collector.collect(e2);
    collector.collect(e3);
    collector.reset();
    LogEntry e4;
    e4.level = LogLevel::WARNING;
    collector.collect(e4);
    const json report = collector.generateReport();
    ASSERT_EQ(report["total_unique_values"], 1);
    ASSERT_EQ(report["counts"]["WARNING"], 1);
}

TEST_F(StatisticsTest, TopNFieldValuesCollectorReset) {
    TopNFieldValuesCollector collector(5, "message");
    auto makeMsg = [](const std::string& msg) {
        LogEntry e; e.message = msg; return e;
    };
    for (int i = 0; i < 3; ++i) collector.collect(makeMsg("A"));
    for (int i = 0; i < 2; ++i) collector.collect(makeMsg("B"));
    collector.reset();
    collector.collect(makeMsg("C"));
    const json report = collector.generateReport();
    ASSERT_EQ(report["values"].size(), 1u);
    ASSERT_EQ(report["values"][0]["value"], "C");
}

TEST_F(StatisticsTest, EntryRateCollectorSkipsNoTimestamp) {
    EntryRateCollector collector;
    LogEntry e1, e2, e3;
    e1.message = "no ts 1";
    e2.message = "no ts 2";
    e3.message = "no ts 3";
    collector.collect(e1);
    collector.collect(e2);
    collector.collect(e3);
    const json report = collector.generateReport();
    ASSERT_EQ(report["total_entries"], 0);
    ASSERT_EQ(report["duration_sec"], 0);
    ASSERT_EQ(report["average_rate_per_sec"], 0);
}

TEST_F(StatisticsTest, GapDetectorCollectorKeepsEqualNeighborsOnce) {
    GapDetectorCollector collector(1000);
    LogEntry entry;
    entry.timestamp = std::chrono::system_clock::time_point{};
    collector.collect(entry);
    *entry.timestamp += 2s;
    collector.collect(entry);
    const auto before = allocations;
    for (int i = 0; i < 1000; ++i) collector.collect(entry);
    EXPECT_EQ(allocations, before);
    EXPECT_EQ(collector.generateReport().at("gap_count"), 1);
}

TEST_F(StatisticsTest, GapDetectorCollectorOutOfOrderEntries) {
    GapDetectorCollector collector(100);
    auto base = std::chrono::system_clock::from_time_t(90000);
    LogEntry e0, e1, e2;
    e0.message = "late";  e0.timestamp = base + std::chrono::milliseconds(300);
    e1.message = "first"; e1.timestamp = base;
    e2.message = "mid";   e2.timestamp = base + std::chrono::milliseconds(50);
    // Collected out of order — after sort: [0, 50, 300]; gap 50→300 = 250ms > 100ms threshold
    collector.collect(e0);
    collector.collect(e1);
    collector.collect(e2);
    const json report = collector.generateReport();
    ASSERT_EQ(report["gap_count"], 1);
    ASSERT_EQ(report["gaps"][0]["duration_ms"], 250);
}

TEST_F(StatisticsTest, CreateCollectorFactoryMovingAverageRateInvalidBucketFallsBackToDefault) {
    StatisticConfig config;
    config.type = StatisticType::MOVING_AVERAGE_RATE;
    config.params["bucket"] = "0";
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
    const json report = collector->generateReport();
    ASSERT_EQ(report["bucket_seconds"], 60);
}

TEST_F(StatisticsTest, GapDetectorCollectorExactlyAtThresholdNotReported) {
    GapDetectorCollector collector(100);
    auto base = std::chrono::system_clock::from_time_t(100000);
    LogEntry e0, e1;
    e0.message = "a"; e0.timestamp = base;
    e1.message = "b"; e1.timestamp = base + std::chrono::milliseconds(100);
    collector.collect(e0);
    collector.collect(e1);
    const json report = collector.generateReport();
    ASSERT_EQ(report["gap_count"], 0);
}

TEST_F(StatisticsTest, UniqueMessagesRoundTrip) {
    ASSERT_EQ(Utils::statisticTypeToString(StatisticType::UNIQUE_MESSAGES), "UNIQUE_MESSAGES");
    auto opt = Utils::stringToStatisticType("UNIQUE_MESSAGES");
    ASSERT_TRUE(opt.has_value());
    ASSERT_EQ(*opt, StatisticType::UNIQUE_MESSAGES);
}

TEST_F(StatisticsTest, TopMessagesRoundTrip) {
    ASSERT_EQ(Utils::statisticTypeToString(StatisticType::TOP_MESSAGES), "TOP_MESSAGES");
    auto opt = Utils::stringToStatisticType("TOP_MESSAGES");
    ASSERT_TRUE(opt.has_value());
    ASSERT_EQ(*opt, StatisticType::TOP_MESSAGES);
}

TEST_F(StatisticsTest, LogLevelCountRoundTrip) {
    ASSERT_EQ(Utils::statisticTypeToString(StatisticType::LOG_LEVEL_COUNT), "COUNT_BY_LEVEL");
    auto opt = Utils::stringToStatisticType("COUNT_BY_LEVEL");
    ASSERT_TRUE(opt.has_value());
    ASSERT_EQ(*opt, StatisticType::LOG_LEVEL_COUNT);
    auto opt2 = Utils::stringToStatisticType("LOG_LEVEL_COUNT");
    ASSERT_TRUE(opt2.has_value());
    ASSERT_EQ(*opt2, StatisticType::LOG_LEVEL_COUNT);
}

TEST_F(StatisticsTest, FieldValueCountRoundTrip) {
    ASSERT_EQ(Utils::statisticTypeToString(StatisticType::FIELD_VALUE_COUNT), "FIELD_VALUE_COUNT");
    auto opt = Utils::stringToStatisticType("FIELD_VALUE_COUNT");
    ASSERT_TRUE(opt.has_value());
    ASSERT_EQ(*opt, StatisticType::FIELD_VALUE_COUNT);
}

TEST_F(StatisticsTest, TopNFieldValuesRoundTrip) {
    ASSERT_EQ(Utils::statisticTypeToString(StatisticType::TOP_N_FIELD_VALUES), "TOP_N_FIELD_VALUES");
    auto opt = Utils::stringToStatisticType("TOP_N_FIELD_VALUES");
    ASSERT_TRUE(opt.has_value());
    ASSERT_EQ(*opt, StatisticType::TOP_N_FIELD_VALUES);
}

TEST_F(StatisticsTest, FieldValueCountCollectorForId) {
    FieldValueCountCollector collector("id");
    LogEntry e1;
    e1.id = 42;
    e1.level = LogLevel::INFO;
    e1.message = "msg1";
    LogEntry e2;
    e2.id = 99;
    e2.level = LogLevel::INFO;
    e2.message = "msg2";
    LogEntry e3;
    e3.id = 42;
    e3.level = LogLevel::DEBUG;
    e3.message = "msg3";
    LogEntry e4; // no id
    e4.level = LogLevel::WARNING;
    e4.message = "msg4";
    collector.collect(e1);
    collector.collect(e2);
    collector.collect(e3);
    collector.collect(e4);
    json report = collector.generateReport();
    ASSERT_TRUE(report.contains("counts"));
    EXPECT_EQ(report["counts"]["42"], 2);
    EXPECT_EQ(report["counts"]["99"], 1);
    EXPECT_EQ(report["total_unique_values"], 2u);
}

TEST_F(StatisticsTest, CreateCollectorFactoryFieldValueCountId) {
    StatisticConfig config;
    config.type = StatisticType::FIELD_VALUE_COUNT;
    config.params["target_field"] = "id";
    auto collector = Statistics::createCollector(config);
    ASSERT_NE(collector, nullptr);
}

TEST_F(StatisticsTest, PercentileStatsCollectorForLineNumber) {
    PercentileStatsCollector collector("line_number");
    // fixture entries have sourceLineNumber 1-7
    for (const auto& entry : entries) {
        collector.collect(entry);
    }
    json report = collector.generateReport();
    ASSERT_EQ(report["count"], 7);
    EXPECT_NEAR(report["p50"].get<double>(), 4.0, 0.01);
}

TEST_F(StatisticsTest, PercentileStatsCollectorStandardNonNumericSkipped) {
    PercentileStatsCollector collector("message");
    for (const auto& entry : entries) {
        collector.collect(entry);
    }
    const json report = collector.generateReport();
    EXPECT_EQ(report.at("count"), 0u);
    EXPECT_TRUE(report.at("p50").is_null());
}

TEST_F(StatisticsTest, PercentileStatsCollectorReadsNumericTextFields) {
    LogEntry entry;
    entry.message = "42";
    entry.threadId = "  +17 ";
    entry.module = "1.5 KiB/s";
    entry.host = "85%";
    for (const auto& [field, expected] : {std::pair{"message", 42.0}, {"thread_id", 17.0},
                                          {"tid", 17.0}, {"module", 1.5}, {"host", 85.0}}) {
        SCOPED_TRACE(field);
        PercentileStatsCollector collector(field);
        collector.collect(entry);
        LogEntry overridden = entry;
        overridden.customFields[field] = "unknown";
        collector.collect(overridden);
        const json report = collector.generateReport();
        ASSERT_EQ(report["count"], 1u);
        EXPECT_DOUBLE_EQ(report["p50"].get<double>(), expected);
    }
}

TEST_F(StatisticsTest, PercentileStatsCollectorUsesCustomFieldsForTimeAndMessage) {
    LogEntry entry;
    entry.timestamp = std::chrono::system_clock::time_point{};
    entry.message = "200";
    entry.customFields = {{"time", "12ms"}, {"message", "85%"}};
    LogEntry withoutCustomFields = entry;
    withoutCustomFields.customFields.clear();

    for (const auto& [field, expected] : {std::pair{"time", 12.0}, {"message", 85.0}}) {
        SCOPED_TRACE(field);
        PercentileStatsCollector collector(field);
        collector.collect(entry);
        const json report = collector.generateReport();
        ASSERT_EQ(report["count"], 1u);
        EXPECT_DOUBLE_EQ(report["p50"].get<double>(), expected);

        collector.collect(withoutCustomFields);
        const json mixed = collector.generateReport();
        if (field == std::string_view("message")) {
            ASSERT_EQ(mixed["count"], 2u);
            EXPECT_EQ(mixed["min"], 85);
            EXPECT_EQ(mixed["max"], 200);
            EXPECT_EQ(mixed["p50"], 142.5);
        } else {
            EXPECT_EQ(mixed, report);
        }
    }
}

TEST_F(StatisticsTest, PercentileStatsCollectorForId) {
    PercentileStatsCollector collector("id");
    LogEntry e1; e1.id = 10; e1.level = LogLevel::INFO; e1.message = "a";
    LogEntry e2; e2.id = 20; e2.level = LogLevel::INFO; e2.message = "b";
    LogEntry e3; e3.id = 30; e3.level = LogLevel::INFO; e3.message = "c";
    LogEntry e4; e4.id = 40; e4.level = LogLevel::INFO; e4.message = "d";
    LogEntry e5; e5.id = 50; e5.level = LogLevel::INFO; e5.message = "e";
    LogEntry e6; /* no id */ e6.level = LogLevel::DEBUG; e6.message = "absent";
    for (auto& e : {e1, e2, e3, e4, e5, e6}) collector.collect(e);
    json report = collector.generateReport();
    ASSERT_EQ(report["count"], 5); // e6 skipped (no id)
    EXPECT_NEAR(report["p50"].get<double>(), 30.0, 0.01); // median of {10,20,30,40,50}
}

TEST_F(StatisticsTest, TopNFieldValuesCollectorForId) {
    TopNFieldValuesCollector collector(2, "id");
    LogEntry e1; e1.id = 10; e1.level = LogLevel::INFO; e1.message = "a";
    LogEntry e2; e2.id = 10; e2.level = LogLevel::INFO; e2.message = "b";
    LogEntry e3; e3.id = 20; e3.level = LogLevel::INFO; e3.message = "c";
    LogEntry e4; e4.id = 30; e4.level = LogLevel::INFO; e4.message = "d";
    LogEntry e5; /* no id */ e5.level = LogLevel::DEBUG; e5.message = "e";
    collector.collect(e1);
    collector.collect(e2);
    collector.collect(e3);
    collector.collect(e4);
    collector.collect(e5);
    json report = collector.generateReport();
    ASSERT_TRUE(report.contains("values"));
    ASSERT_EQ(report["values"].size(), 2u); // top_n=2
    EXPECT_EQ(report["values"][0]["value"], "10");
    EXPECT_EQ(report["values"][0]["count"], 2);
}

TEST_F(StatisticsTest, FieldValueCountCollectorForHost) {
    FieldValueCountCollector collector("host");
    auto makeHostEntry = [](const std::string& host, const std::string& msg) {
        LogEntry e; e.level = LogLevel::INFO; e.message = msg;
        e.host = host; return e;
    };
    collector.collect(makeHostEntry("srv-a", "m1"));
    collector.collect(makeHostEntry("srv-b", "m2"));
    collector.collect(makeHostEntry("srv-a", "m3"));
    LogEntry noHost; noHost.level = LogLevel::INFO; noHost.message = "m4";
    collector.collect(noHost);
    json report = collector.generateReport();
    ASSERT_TRUE(report.contains("counts"));
    EXPECT_EQ(report["counts"]["srv-a"], 2);
    EXPECT_EQ(report["counts"]["srv-b"], 1);
    EXPECT_EQ(report["total_unique_values"], 2u);
}

TEST_F(StatisticsTest, FieldValueCountCollectorForModule) {
    FieldValueCountCollector collector("module");
    auto makeModuleEntry = [](const std::string& mod, const std::string& msg) {
        LogEntry e; e.level = LogLevel::INFO; e.message = msg;
        e.module = mod; return e;
    };
    collector.collect(makeModuleEntry("auth", "m1"));
    collector.collect(makeModuleEntry("api", "m2"));
    collector.collect(makeModuleEntry("auth", "m3"));
    json report = collector.generateReport();
    ASSERT_TRUE(report.contains("counts"));
    EXPECT_EQ(report["counts"]["auth"], 2);
    EXPECT_EQ(report["counts"]["api"], 1);
    EXPECT_EQ(report["total_unique_values"], 2u);
}

TEST_F(StatisticsTest, CreateCollectorFactoryPercentileStatsTrimsFieldName) {
    StatisticConfig trimmedCfg;
    trimmedCfg.type = StatisticType::PERCENTILE_STATS;
    trimmedCfg.params["field"] = "latency";

    StatisticConfig paddedCfg;
    paddedCfg.type = StatisticType::PERCENTILE_STATS;
    paddedCfg.params["field"] = " latency ";

    auto trimmedCollector = Statistics::createCollector(trimmedCfg);
    auto paddedCollector = Statistics::createCollector(paddedCfg);
    ASSERT_NE(trimmedCollector, nullptr);
    ASSERT_NE(paddedCollector, nullptr);

    for (const char* v : {"10.0", "25.0", "40.0", "100.0"}) {
        LogEntry e;
        e.message = "req";
        e.customFields["latency"] = v;
        trimmedCollector->collect(e);
        paddedCollector->collect(e);
    }

    const json trimmedReport = trimmedCollector->generateReport();
    const json paddedReport = paddedCollector->generateReport();
    EXPECT_EQ(paddedReport["count"], 4u);
    EXPECT_EQ(paddedReport, trimmedReport);

    StatisticConfig blankCfg;
    blankCfg.type = StatisticType::PERCENTILE_STATS;
    blankCfg.params["field"] = "   \t ";
    EXPECT_EQ(Statistics::createCollector(blankCfg), nullptr);
}
