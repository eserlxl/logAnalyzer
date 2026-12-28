// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

// Focused tests for the statistic-collector lifecycle API on LogAnalyzer
// (src/stats/analyzer.cpp): add/remove/clear/reset and the generator overload
// of processEntriesForStatistics. These pin externally-observable behavior via
// getAllStatisticReports(); the existing analyzer tests only exercise the span
// overload and the add+remove-of-a-known-collector happy path.

#include <gtest/gtest.h>
#include "analyzer/core.h"
#include "filter/expression.h"
#include "stats/core.h"

#include <barrier>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <generator>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

// Deterministic, timezone-independent timestamp (LogLevelCountCollector counts
// by level, so the exact value is irrelevant — it only needs to be fixed).
const auto kTs = std::chrono::system_clock::from_time_t(1700000000);

std::vector<LogEntry> sampleEntries() {
    return {
        {1, "test.log", 1, kTs, LogLevel::INFO, "one"},
        {2, "test.log", 2, kTs, LogLevel::ERROR, "two"},
        {3, "test.log", 3, kTs, LogLevel::INFO, "three"},
    };
}

std::generator<const LogEntry&> entryGenerator(std::vector<LogEntry> entries) {
    for (const auto& entry : entries) {
        co_yield entry;
    }
}

class StatisticsLifecycleTest : public ::testing::Test {
protected:
    LogAnalyzer analyzer;
};

TEST_F(StatisticsLifecycleTest, AddNullCollectorIsIgnored) {
    analyzer.addStatisticCollector(nullptr);
    EXPECT_TRUE(analyzer.getAllStatisticReports().empty());
}

TEST_F(StatisticsLifecycleTest, ClearStatisticCollectorsEmptiesReports) {
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    auto entries = sampleEntries();
    analyzer.processEntriesForStatistics(std::span<const LogEntry>(entries));
    ASSERT_FALSE(analyzer.getAllStatisticReports().empty());

    analyzer.clearStatisticCollectors();
    EXPECT_TRUE(analyzer.getAllStatisticReports().empty());
}

TEST_F(StatisticsLifecycleTest, RemoveNonExistentCollectorIsNoop) {
    auto kept = std::make_shared<LogLevelCountCollector>();
    analyzer.addStatisticCollector(kept);

    // A different instance that was never added; removal is identity-based.
    auto neverAdded = std::make_shared<LogLevelCountCollector>();
    analyzer.removeStatisticCollector(neverAdded);

    EXPECT_TRUE(analyzer.getAllStatisticReports().contains("log_level_count"));
}

TEST_F(StatisticsLifecycleTest, ResetStatisticCollectorsClearsAccumulationButKeepsCollector) {
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    auto entries = sampleEntries();
    analyzer.processEntriesForStatistics(std::span<const LogEntry>(entries));
    const auto withData = analyzer.getAllStatisticReports();

    // A pristine collector that has never seen an entry.
    LogAnalyzer fresh;
    fresh.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    const auto pristine = fresh.getAllStatisticReports();

    analyzer.resetStatisticCollectors();
    const auto afterReset = analyzer.getAllStatisticReports();

    EXPECT_NE(withData, afterReset);                       // accumulated data was cleared
    EXPECT_EQ(pristine, afterReset);                       // restored to a pristine state
    EXPECT_TRUE(afterReset.contains("log_level_count"));   // the collector itself is retained
}

TEST_F(StatisticsLifecycleTest, GeneratorOverloadMatchesSpanOverload) {
    const auto entries = sampleEntries();

    LogAnalyzer viaSpan;
    viaSpan.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    viaSpan.processEntriesForStatistics(std::span<const LogEntry>(entries));

    LogAnalyzer viaGenerator;
    viaGenerator.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    viaGenerator.processEntriesForStatistics(entryGenerator(entries));

    EXPECT_FALSE(viaGenerator.getAllStatisticReports().empty());
    EXPECT_EQ(viaSpan.getAllStatisticReports(), viaGenerator.getAllStatisticReports());
}

TEST_F(StatisticsLifecycleTest, GeneratorOverloadCanReadFromTheSameAnalyzer) {
    analyzer.replaceEntries(sampleEntries());
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    const filter::FilterExpression expression;
    analyzer.processEntriesForStatistics(analyzer.streamFilteredEntries(expression));
    EXPECT_EQ(analyzer.getAllStatisticReports().at("log_level_count")["total_entries"], 3);
}

TEST_F(StatisticsLifecycleTest, ReportsKeepCollectorsWithTheSameName) {
    analyzer.addStatisticCollector(std::make_shared<PercentileStatsCollector>("id"));
    analyzer.addStatisticCollector(std::make_shared<PercentileStatsCollector>("lineNumber"));
    analyzer.addStatisticCollector(std::make_shared<TopNFieldValuesCollector>(1, "message"));
    analyzer.addStatisticCollector(std::make_shared<TopNFieldValuesCollector>(2, "message"));
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    const auto entries = sampleEntries();
    analyzer.processEntriesForStatistics(entries);

    const auto reports = analyzer.getAllStatisticReports();
    ASSERT_EQ(reports.size(), 5u);
    EXPECT_EQ(reports.at("percentile_stats")["field"], "id");
    EXPECT_EQ(reports.at("percentile_stats_2")["field"], "lineNumber");
    EXPECT_EQ(reports.at("percentile_stats_2")["name"], "percentile_stats");
    EXPECT_EQ(reports.at("top_n_field_values_message")["values"].size(), 1u);
    EXPECT_EQ(reports.at("top_n_field_values_message_2")["values"].size(), 2u);
    EXPECT_EQ(reports.at("top_n_field_values_message_2")["name"], "top_n_field_values_message");
    EXPECT_EQ(reports.at("log_level_count")["total_entries"], 3);
}

TEST_F(StatisticsLifecycleTest, ReportSuffixesSkipCollectorNames) {
    for (const auto* key : {"a", "a", "a_2", "a_4", "a"}) {
        analyzer.addStatisticCollector(std::make_shared<FieldValueCountCollector>("customFields", key));
    }

    const auto reports = analyzer.getAllStatisticReports();
    ASSERT_EQ(reports.size(), 5u);
    const std::string name = "field_value_count_customFields_a";
    for (const auto* suffix : {"", "_3", "_5"}) {
        EXPECT_EQ(reports.at(name + suffix)["name"], name);
    }
    EXPECT_EQ(reports.at(name + "_2")["custom_field_key"], "a_2");
    EXPECT_EQ(reports.at(name + "_4")["custom_field_key"], "a_4");
}

TEST_F(StatisticsLifecycleTest, ReportsCanBeReadWhileAppendingFiles) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    auto path = (std::filesystem::temp_directory_path() / "loganalyzer_stats_XXXXXX").string();
    const int fd = ::mkstemp(path.data());
    ASSERT_GE(fd, 0);
    ::close(fd);
    {
        std::ofstream file(path);
        file << "2026-01-01 10:00:00 INFO: appended entry\n";
        file.close();
        EXPECT_TRUE(file);
    }
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    constexpr int appends = 32;
    std::barrier start(2);
    std::jthread writer([&] {
        start.arrive_and_wait();
        for (int i = 0; i < appends; ++i) {
            const auto result = analyzer.append(path, ParserErrorAction::Throw);
            ASSERT_TRUE(result) << result.error().toString();
            EXPECT_EQ(result->successfulParses, 1u);
        }
    });

    start.arrive_and_wait();
    int previous = 0;
    for (int i = 0; i < appends; ++i) {
        const auto reports = analyzer.getAllStatisticReports();
        const auto& levels = reports.at("log_level_count");
        const int total = levels.at("total_entries").get<int>();
        EXPECT_EQ(levels.at("counts").value("INFO", 0), total);
        EXPECT_GE(total, previous);
        EXPECT_LE(total, appends);
        previous = total;
    }

    writer.join();
    std::filesystem::remove(path);
    EXPECT_EQ(analyzer.getAllStatisticReports().at("log_level_count")["total_entries"], appends);
}

} // namespace
