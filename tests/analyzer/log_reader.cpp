// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "analyzer/core.h"
#include "analyzer/log/reader.h"
#include "config/core.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

class TempFile {
public:
    explicit TempFile(const std::string& content) {
        static std::atomic<uint64_t> counter{0};
        auto dir = std::filesystem::temp_directory_path();
        path_ = dir / ("loganalyzer_reader_test_" + std::to_string(::getpid()) + "_" + std::to_string(counter.fetch_add(1)) + ".log");
        std::ofstream ofs(path_);
        ofs << content;
    }

    ~TempFile() {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }

    std::string str() const { return path_.string(); }

private:
    std::filesystem::path path_;
};

void expectEntriesEqual(const std::vector<LogEntry>& actual, const std::vector<LogEntry>& expected) {
    ASSERT_EQ(actual.size(), expected.size());
    for (size_t i = 0; i < actual.size(); ++i) {
        EXPECT_EQ(actual[i].timestamp, expected[i].timestamp) << "index " << i;
        EXPECT_EQ(actual[i].level, expected[i].level) << "index " << i;
        EXPECT_EQ(actual[i].message, expected[i].message) << "index " << i;
        EXPECT_EQ(actual[i].sourceFile, expected[i].sourceFile) << "index " << i;
        EXPECT_EQ(actual[i].sourceLineNumber, expected[i].sourceLineNumber) << "index " << i;
        EXPECT_EQ(actual[i].id, expected[i].id) << "index " << i;
        EXPECT_EQ(actual[i].customFields, expected[i].customFields) << "index " << i;
    }
}

void expectReportsEqual(const AnalysisReport& actual, const AnalysisReport& expected) {
    EXPECT_EQ(actual.status, expected.status);
    EXPECT_EQ(actual.linesProcessed, expected.linesProcessed);
    EXPECT_EQ(actual.successfulParses, expected.successfulParses);
    EXPECT_EQ(actual.parseErrors.size(), expected.parseErrors.size());
}

LogAnalyzerSettings makeMultilineSettings() {
    LogAnalyzerSettings settings;
    settings.lineParsePattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): ([\s\S]*)$)";
    settings.logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2} )";
    return settings;
}

const std::string kSingleLineContent1 =
    "2023-05-01 10:00:00 INFO: First entry\n"
    "2023-05-01 10:01:00 WARNING: Second entry\n";

const std::string kSingleLineContent2 =
    "2023-05-01 10:02:00 ERROR: Third entry\n";

const std::string kMultilineContent =
    "2023-05-01 10:00:00 ERROR: Stack trace start\n"
    "    at frame1()\n"
    "    at frame2()\n"
    "2023-05-01 10:01:00 INFO: Recovered\n";

} // namespace

TEST(LogReaderTest, LoadAndReplaceWithErrorActionMatchesAnalyzerIncludingMultiline) {
    TempFile file(kMultilineContent);
    const auto settings = makeMultilineSettings();

    LogAnalyzer viaReaderAnalyzer(settings);
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer(settings);

    viaReaderAnalyzer.replaceEntries({LogEntry{}});
    auto readerRes = reader.loadAndReplace(file.str(), ParserErrorAction::Warn);
    auto directRes = directAnalyzer.loadAndReplace(file.str(), ParserErrorAction::Warn);

    ASSERT_TRUE(readerRes.has_value()) << readerRes.error().toString();
    ASSERT_TRUE(directRes.has_value()) << directRes.error().toString();
    expectReportsEqual(*readerRes, *directRes);
    expectEntriesEqual(viaReaderAnalyzer.getEntriesSnapshot(), directAnalyzer.getEntriesSnapshot());
    ASSERT_EQ(viaReaderAnalyzer.getEntriesSnapshot().size(), 2u);
    EXPECT_NE(viaReaderAnalyzer.getEntriesSnapshot()[0].message.find("frame1()"), std::string::npos);
}

TEST(LogReaderTest, LoadAndReplaceWithPatternMatchesAnalyzer) {
    TempFile file(
        "2023-05-01 10:00:00 [INFO] First entry\n"
        "2023-05-01 10:01:00 [WARNING] Second entry\n");
    const std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) \[([A-Z]+)\] (.*)$)";

    LogAnalyzer viaReaderAnalyzer;
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer;

    auto readerRes = reader.loadAndReplace(file.str(), pattern);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    auto directRes = directAnalyzer.loadAndReplace(file.str(), pattern);
#pragma GCC diagnostic pop

    ASSERT_TRUE(readerRes.has_value()) << readerRes.error().toString();
    ASSERT_TRUE(directRes.has_value()) << directRes.error().toString();
    expectReportsEqual(*readerRes, *directRes);
    const auto readerEntries = viaReaderAnalyzer.getEntriesSnapshot();
    expectEntriesEqual(readerEntries, directAnalyzer.getEntriesSnapshot());
    ASSERT_EQ(readerEntries.size(), 2u);
    EXPECT_EQ(readerEntries[0].level, LogLevel::INFO);
    EXPECT_EQ(readerEntries[0].message, "First entry");
    EXPECT_EQ(readerEntries[1].level, LogLevel::WARNING);
    EXPECT_EQ(readerEntries[1].message, "Second entry");
}

TEST(LogReaderTest, LoadWithErrorActionMatchesAnalyzerIncludingMultiline) {
    TempFile file(kMultilineContent);
    const auto settings = makeMultilineSettings();

    LogAnalyzer viaReaderAnalyzer(settings);
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer(settings);

    viaReaderAnalyzer.replaceEntries({LogEntry{}});
    auto readerRes = reader.load(file.str(), ParserErrorAction::Warn);
    auto directRes = directAnalyzer.load(file.str(), ParserErrorAction::Warn);

    ASSERT_TRUE(readerRes.has_value()) << readerRes.error().toString();
    ASSERT_TRUE(directRes.has_value()) << directRes.error().toString();
    expectReportsEqual(*readerRes, *directRes);
    expectEntriesEqual(viaReaderAnalyzer.getEntriesSnapshot(), directAnalyzer.getEntriesSnapshot());
    ASSERT_EQ(viaReaderAnalyzer.getEntriesSnapshot().size(), 2u);
}

TEST(LogReaderTest, LoadWithPatternMatchesAnalyzer) {
    TempFile file(kSingleLineContent1);
    const std::string pattern(DEFAULT_LOG_REGEX_PATTERN_SV);

    LogAnalyzer viaReaderAnalyzer;
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer;

    auto readerRes = reader.load(file.str(), pattern);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    auto directRes = directAnalyzer.load(file.str(), pattern);
#pragma GCC diagnostic pop

    ASSERT_TRUE(readerRes.has_value());
    ASSERT_TRUE(directRes.has_value());
    expectReportsEqual(viaReaderAnalyzer.getLastReportSnapshot(), directAnalyzer.getLastReportSnapshot());
    expectEntriesEqual(viaReaderAnalyzer.getEntriesSnapshot(), directAnalyzer.getEntriesSnapshot());
}

TEST(LogReaderTest, LoadAsyncWithErrorActionMatchesAnalyzerIncludingMultiline) {
    TempFile file(kMultilineContent);
    const auto settings = makeMultilineSettings();

    LogAnalyzer viaReaderAnalyzer(settings);
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer(settings);

    auto readerFut = reader.loadAsync(file.str(), ParserErrorAction::Warn);
    ASSERT_EQ(readerFut.wait_for(std::chrono::seconds(20)), std::future_status::ready);
    auto readerRes = readerFut.get();

    auto directFut = directAnalyzer.loadAsync(file.str(), ParserErrorAction::Warn);
    ASSERT_EQ(directFut.wait_for(std::chrono::seconds(20)), std::future_status::ready);
    auto directRes = directFut.get();

    ASSERT_TRUE(readerRes.has_value()) << readerRes.error().toString();
    ASSERT_TRUE(directRes.has_value()) << directRes.error().toString();
    expectReportsEqual(*readerRes, *directRes);
    expectEntriesEqual(viaReaderAnalyzer.getEntriesSnapshot(), directAnalyzer.getEntriesSnapshot());
    ASSERT_EQ(viaReaderAnalyzer.getEntriesSnapshot().size(), 2u);
}

TEST(LogReaderTest, LoadAsyncWithPatternMatchesAnalyzer) {
    TempFile file(kSingleLineContent1);
    const std::string pattern(DEFAULT_LOG_REGEX_PATTERN_SV);

    LogAnalyzer viaReaderAnalyzer;
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer;

    auto readerFut = reader.loadAsync(file.str(), pattern);
    ASSERT_EQ(readerFut.wait_for(std::chrono::seconds(20)), std::future_status::ready);
    auto readerRes = readerFut.get();

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    auto directFut = directAnalyzer.loadAsync(file.str(), pattern);
#pragma GCC diagnostic pop
    ASSERT_EQ(directFut.wait_for(std::chrono::seconds(20)), std::future_status::ready);
    auto directRes = directFut.get();

    ASSERT_TRUE(readerRes.has_value()) << readerRes.error().toString();
    ASSERT_TRUE(directRes.has_value()) << directRes.error().toString();
    expectReportsEqual(*readerRes, *directRes);
    expectEntriesEqual(viaReaderAnalyzer.getEntriesSnapshot(), directAnalyzer.getEntriesSnapshot());
}

TEST(LogReaderTest, AppendWithErrorActionMatchesAnalyzerIncludingMultiline) {
    TempFile file1(kSingleLineContent1);
    TempFile file2(kMultilineContent);
    const auto settings = makeMultilineSettings();

    LogAnalyzer viaReaderAnalyzer(settings);
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer(settings);

    ASSERT_TRUE(viaReaderAnalyzer.load(file1.str(), ParserErrorAction::Warn).has_value());
    ASSERT_TRUE(directAnalyzer.load(file1.str(), ParserErrorAction::Warn).has_value());

    auto readerRes = reader.append(file2.str(), ParserErrorAction::Warn);
    auto directRes = directAnalyzer.append(file2.str(), ParserErrorAction::Warn);

    ASSERT_TRUE(readerRes.has_value()) << readerRes.error().toString();
    ASSERT_TRUE(directRes.has_value()) << directRes.error().toString();
    expectReportsEqual(*readerRes, *directRes);
    expectEntriesEqual(viaReaderAnalyzer.getEntriesSnapshot(), directAnalyzer.getEntriesSnapshot());
    ASSERT_EQ(viaReaderAnalyzer.getEntriesSnapshot().size(), 4u);
}

TEST(LogReaderTest, AppendWithPatternMatchesAnalyzer) {
    TempFile file1(kSingleLineContent1);
    TempFile file2(kSingleLineContent2);
    const std::string pattern(DEFAULT_LOG_REGEX_PATTERN_SV);

    LogAnalyzer viaReaderAnalyzer;
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer;

    ASSERT_TRUE(viaReaderAnalyzer.load(file1.str(), ParserErrorAction::Warn).has_value());
    ASSERT_TRUE(directAnalyzer.load(file1.str(), ParserErrorAction::Warn).has_value());

    auto readerRes = reader.append(file2.str(), pattern);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    auto directRes = directAnalyzer.append(file2.str(), pattern);
#pragma GCC diagnostic pop

    ASSERT_TRUE(readerRes.has_value());
    ASSERT_TRUE(directRes.has_value());
    expectReportsEqual(viaReaderAnalyzer.getLastReportSnapshot(), directAnalyzer.getLastReportSnapshot());
    expectEntriesEqual(viaReaderAnalyzer.getEntriesSnapshot(), directAnalyzer.getEntriesSnapshot());
}

TEST(LogReaderTest, StreamInMatchesAnalyzerIncludingMultiline) {
    const auto settings = makeMultilineSettings();

    LogAnalyzer viaReaderAnalyzer(settings);
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer(settings);

    std::istringstream ss1(kMultilineContent);
    std::istringstream ss2(kMultilineContent);

    auto readerRes = reader.streamIn(ss1, "mem_stream", ParserErrorAction::Warn);
    auto directRes = directAnalyzer.streamIn(ss2, "mem_stream", ParserErrorAction::Warn);

    ASSERT_TRUE(readerRes.has_value()) << readerRes.error().toString();
    ASSERT_TRUE(directRes.has_value()) << directRes.error().toString();
    expectReportsEqual(*readerRes, *directRes);
    expectEntriesEqual(viaReaderAnalyzer.getEntriesSnapshot(), directAnalyzer.getEntriesSnapshot());
    ASSERT_EQ(viaReaderAnalyzer.getEntriesSnapshot().size(), 2u);
}

TEST(LogReaderTest, AnalyzeStreamWithErrorActionMatchesAnalyzerIncludingMultiline) {
    TempFile file(kMultilineContent);
    const auto settings = makeMultilineSettings();

    LogAnalyzer viaReaderAnalyzer(settings);
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer(settings);

    std::vector<LogEntry> readerEntries;
    std::vector<LogEntry> directEntries;

    auto readerRes = reader.analyzeStream(
        {file.str()},
        [&](const LogEntry& e) { readerEntries.push_back(e); return true; },
        ParserErrorAction::Warn);
    auto directRes = directAnalyzer.analyzeStream(
        {file.str()},
        [&](const LogEntry& e) { directEntries.push_back(e); return true; },
        ParserErrorAction::Warn);

    ASSERT_TRUE(readerRes.has_value()) << readerRes.error().toString();
    ASSERT_TRUE(directRes.has_value()) << directRes.error().toString();
    expectEntriesEqual(readerEntries, directEntries);
    ASSERT_EQ(readerEntries.size(), 2u);
}

TEST(LogReaderTest, AnalyzeStreamWithPatternMatchesAnalyzer) {
    TempFile file(kSingleLineContent1);
    const std::string pattern(DEFAULT_LOG_REGEX_PATTERN_SV);

    LogAnalyzer viaReaderAnalyzer;
    LogReader reader(viaReaderAnalyzer);
    LogAnalyzer directAnalyzer;

    std::vector<LogEntry> readerEntries;
    std::vector<LogEntry> directEntries;

    auto readerRes = reader.analyzeStream(
        {file.str()},
        [&](const LogEntry& e) { readerEntries.push_back(e); return true; },
        pattern);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    auto directRes = directAnalyzer.analyzeStream(
        {file.str()},
        [&](const LogEntry& e) { directEntries.push_back(e); return true; },
        pattern);
#pragma GCC diagnostic pop

    ASSERT_TRUE(readerRes.has_value());
    ASSERT_TRUE(directRes.has_value());
    expectEntriesEqual(readerEntries, directEntries);
    ASSERT_EQ(readerEntries.size(), 2u);
}

TEST(LogReaderTest, AppendPreservesEarlierFilesAtTheBoundaryAndRefreshesTheReport) {
    TempFile first("2026-01-01 10:00:00 INFO: original\n");
    TempFile overlap("2026-01-01 09:59:00 INFO: earlier\n"
                     "2026-01-01 10:00:00 INFO: tied\n");
    TempFile before("2026-01-01 09:58:00 INFO: oldest\n");
    TempFile empty("");
    LogAnalyzer analyzer;
    LogReader reader(analyzer);
    const auto action = ParserErrorAction::Throw;
    ASSERT_TRUE(reader.load(first.str(), action));
    ASSERT_TRUE(reader.append(overlap.str(), action));
    ASSERT_TRUE(reader.append(before.str(), action));
    ASSERT_TRUE(reader.append(empty.str(), action));

    EXPECT_EQ(analyzer.getLastReportSnapshot().linesProcessed, 0u);
    std::vector<std::string> messages;
    for (const auto& entry : analyzer.getEntriesView()) messages.push_back(entry.message);
    EXPECT_EQ(messages, (std::vector<std::string>{"oldest", "earlier", "original", "tied"}));
}

TEST(LogReaderTest, StoppingAtMultilineEndSkipsSubsequentFiles) {
    TempFile first(kSingleLineContent2);
    TempFile second(kSingleLineContent1);
    LogAnalyzer analyzer(makeMultilineSettings());
    std::vector<std::string> messages;
    auto result = analyzer.analyzeStream({first.str(), second.str()}, [&](const LogEntry& entry) {
        messages.push_back(entry.message);
        return false;
    }, ParserErrorAction::Throw);
    ASSERT_TRUE(result) << result.error().toString();
    EXPECT_EQ(messages, std::vector<std::string>{"Third entry"});
}
