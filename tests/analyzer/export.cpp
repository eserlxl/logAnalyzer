// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "analyzer/core.h"
#include <fstream>
#include <filesystem>
#include <future>
#include <chrono>
#include <sstream>
#include <stdexcept>
#include <atomic>
#include <thread>
#include <nlohmann/json.hpp>

using namespace filter;

class LogAnalyzerExportTest : public ::testing::Test {
protected:
    LogAnalyzer analyzer;
};

TEST_F(LogAnalyzerExportTest, TheCsvHeaderIsOptional) {
    LogEntry entry;
    entry.message = "one, two";
    entry.sourceFile = "app.log";
    auto timed = entry;
    timed.timestamp = std::chrono::sys_days{std::chrono::year{2026} / 1 / 2};
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    analyzer.replaceEntries({entry, timed});
    const std::string row = "0,N/A,UNKNOWN,\"one, two\",app.log\n0,2026-01-02 00:00:00,UNKNOWN,\"one, two\",app.log\n";
    for (const bool header : {false, true}) {
        std::ostringstream out;
        ASSERT_TRUE(analyzer.exportAsCsv(out, FilterExpression{}, header));
        EXPECT_EQ(out.str(), (header ? "id,timestamp,level,message,source_file\n" : "") + row);
    }
}

TEST_F(LogAnalyzerExportTest, ExportAsJsonEdgeCases) {
    FilterExpression emptyFilter;
    std::stringstream ssEmptyNoSummary;
    (void)analyzer.exportAsJson(ssEmptyNoSummary, emptyFilter, false);
    const nlohmann::json jEmpty = nlohmann::json::parse(ssEmptyNoSummary.str());
    ASSERT_FALSE(jEmpty.contains("summary"));
    ASSERT_TRUE(jEmpty.at("entries").is_array());
    ASSERT_TRUE(jEmpty.at("entries").empty());

    std::stringstream ssDefault;
    ASSERT_TRUE(analyzer.exportAsJson(ssDefault, emptyFilter));
    ASSERT_EQ(nlohmann::json::parse(ssDefault.str()).at("summary").at("count"), 0);

    std::string logContent = "2023-01-01 10:00:00 INFO: First message.\n2023-01-01 10:01:00 DEBUG: Second message.\n";
    std::string filePath = "test_json_edge_cases.log";
    std::ofstream ofs(filePath);
    ofs << logContent;
    ofs.close();
    auto reportResult = analyzer.loadAndReplace(filePath, ParserErrorAction::Warn);
    ASSERT_TRUE(reportResult.has_value());
    std::remove(filePath.c_str());

    std::stringstream ss;
    FilterExpression allFilter;
    (void)analyzer.exportAsJson(ss, allFilter, true);
    nlohmann::json j = nlohmann::json::parse(ss.str());
    ASSERT_EQ(j["summary"]["count"], 2);
    ASSERT_EQ(j["entries"].size(), 2);
    ASSERT_EQ(j["entries"][0]["level"], "INFO");
    ASSERT_EQ(j["entries"][1]["level"], "DEBUG");
}

TEST_F(LogAnalyzerExportTest, ConcurrentLoadAsyncWithFilterAndExport) {
    const std::string filePath = "test_concurrent_async_filter_export.log";
    std::ofstream ofs(filePath);
    for (int i = 0; i < 1000; ++i) {
        ofs << "2023-01-01 12:00:" << (i % 60 < 10 ? "0" : "") << (i % 60) << " INFO: async-msg-" << i << "\n";
    }
    ofs.close();

    std::atomic<int> reads = 0;
    std::atomic<bool> waited = false;
    std::atomic<bool> readerSeen = false;
    // The load waits for the first reader, else it can end before one is there.
    const ProgressCallback waitForReader = [&](double, std::string_view) {
        if (waited.exchange(true)) return;
        for (int i = 0; i < 30000 && reads == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        readerSeen = reads > 0;
    };
    auto futureLoad = analyzer.loadAsync(filePath, ParserErrorAction::Warn, nullptr, waitForReader);
    auto cond = FilterCondition::createString(LogEntryField::LEVEL, FilterOperator::NOT_EQUALS, "NONE");
    ASSERT_TRUE(cond.has_value());
    FilterExpression all(*cond);

    for (; reads < 500 && futureLoad.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready; ++reads) {
        auto filtered = analyzer.getFilteredEntries(all);
        ASSERT_TRUE(filtered.has_value());
        std::stringstream jsonOut;
        ASSERT_TRUE(analyzer.exportAsJson(jsonOut, all, false));
        nlohmann::json j;
        ASSERT_NO_THROW(j = nlohmann::json::parse(jsonOut.str()));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    auto result = futureLoad.get();
    std::remove(filePath.c_str());
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(readerSeen);
    EXPECT_GT(reads, 0);
    EXPECT_EQ(analyzer.getEntriesSnapshot().size(), 1000);
}

TEST_F(LogAnalyzerExportTest, JsonAndCsvReportOutputFailureWithOrWithoutExceptions) {
    FilterExpression expression;
    struct RejectingBuffer : std::streambuf {} rejectingBuffer;
    struct ThrowingBuffer : std::streambuf {
        int_type overflow(int_type) override { throw std::runtime_error("simulated write failure"); }
    } throwingBuffer;
    struct RefusingFlushBuffer : std::stringbuf {
        int sync() override { return view().empty() ? 0 : -1; }
    };

    for (bool json : {false, true}) {
        SCOPED_TRACE(json ? "JSON" : "CSV");
        auto check = [&](std::streambuf& buffer, bool throwOnWrite) {
            std::ostream out(&buffer);
            if (throwOnWrite) {
                out.exceptions(std::ios::badbit | std::ios::failbit);
            }
            ErrorCode::Result<void> result;
            EXPECT_NO_THROW(result = json ? analyzer.exportAsJson(out, expression) : analyzer.exportAsCsv(out, expression));
            ASSERT_FALSE(result.has_value());
            EXPECT_EQ(result.error().code, Code::Unexpected);
            EXPECT_TRUE(result.error().message.contains(json ? "Failed to write JSON output" : "Failed to write CSV output"));
        };
        check(rejectingBuffer, false);
        check(rejectingBuffer, true);
        check(throwingBuffer, true);
        RefusingFlushBuffer buffered;
        check(buffered, false);
        check(buffered, true);
    }
}
