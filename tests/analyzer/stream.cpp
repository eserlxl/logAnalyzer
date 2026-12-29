// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "analyzer/core.h"
#include <algorithm>
#include <format>
#include <fstream>
#include <filesystem>
#include <chrono>
#include <future>
#include <atomic>
#include <thread>
#include <span>
#include <sstream>
#include <stdexcept>
#include <cstdlib>
#include <unistd.h>

using namespace filter;

class LogAnalyzerStreamTest : public ::testing::Test {
protected:
    LogAnalyzer analyzer;

    ~LogAnalyzerStreamTest() override {
        std::error_code ec;
        for (const auto& path : files_) std::filesystem::remove(path, ec);
    }

    // The file lasts until the end of the test.
    std::string writeTemp(std::string_view text) {
        std::string path = (std::filesystem::temp_directory_path() / "loganalyzer_stream_XXXXXX").string();
        const int fd = ::mkstemp(path.data());
        EXPECT_GE(fd, 0);
        if (fd >= 0) ::close(fd);
        std::ofstream(path) << text;
        files_.push_back(path);
        return path;
    }

    static std::vector<std::string> messagesOf(const LogAnalyzer& source) {
        std::vector<std::string> messages;
        for (const auto& entry : source.getEntriesSnapshot()) messages.push_back(entry.message);
        return messages;
    }

    // Starts with an analyzer that holds one old entry.
    static std::vector<std::string> messagesAfter(const LogAnalyzerSettings& settings, const auto& load) {
        LogAnalyzer target(settings);
        LogEntry old;
        old.message = "old";
        target.replaceEntries({old});
        EXPECT_TRUE(load(target));
        return messagesOf(target);
    }

private:
    std::vector<std::string> files_;
};

TEST_F(LogAnalyzerStreamTest, AppendAndStreamInMoveProgressAndMergeIdentically) {
    struct Progress {
        double& value;
        explicit Progress(double& value) : value(value) {}
        Progress(Progress&&) = default;
        Progress(const Progress& other) : value(other.value) { throw std::runtime_error("copied"); }
        void operator()(double percent, std::string_view) const { value = percent; }
    };

    ::setenv("TZ", "UTC", 1);
    ::tzset();
    const std::string path = std::string(LOGANALYZER_TEST_DATA_DIR) + "/test2.log";
    auto settings = analyzer.getSettings();
    settings.lineParsePattern = R"(^\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})\] (\w+): (.*)$)";
    LogAnalyzer streamed(settings);
    ASSERT_TRUE(analyzer.setSettings(settings));
    const auto action = ParserErrorAction::Throw;
    for (auto* target : {&analyzer, &streamed}) {
        target->addStatisticCollector(std::make_shared<LogLevelCountCollector>());
        std::istringstream seed("[2023-10-27 10:00:01] ERROR: tied\n"
                                "[2023-10-27 10:00:02] INFO: later\n");
        ASSERT_TRUE(target->streamIn(seed, "seed", action));
    }

    double fileProgress = -1, streamProgress = -1;
    ProgressCallback fileCallback = Progress(fileProgress);
    ProgressCallback streamCallback = Progress(streamProgress);
    std::ifstream input(path);
    auto file = analyzer.append(path, action, std::nullopt, std::move(fileCallback));
    auto stream = streamed.streamIn(input, path, action, std::nullopt, std::move(streamCallback));
    ASSERT_TRUE(file);
    ASSERT_TRUE(stream);
    EXPECT_EQ(fileProgress, 100);
    EXPECT_EQ(streamProgress, 100);
    for (const auto& report : {*file, *stream, analyzer.getLastReportSnapshot(), streamed.getLastReportSnapshot()}) {
        EXPECT_EQ(report.status, ParseError::SUCCESS);
        EXPECT_EQ(report.linesProcessed, 1u);
        EXPECT_EQ(report.successfulParses, 1u);
        EXPECT_TRUE(report.parseErrors.empty());
    }
    const auto entries = analyzer.getEntriesSnapshot();
    EXPECT_EQ(entries, streamed.getEntriesSnapshot());
    ASSERT_EQ(entries.size(), 3u);
    EXPECT_EQ(entries[0].message, "tied");
    EXPECT_EQ(entries[1].message, "Message 2 from file 2");
    EXPECT_EQ(entries[2].message, "later");
    const auto stats = analyzer.getAllStatisticReports();
    EXPECT_EQ(stats, streamed.getAllStatisticReports());
    EXPECT_EQ(stats.at("log_level_count")["total_entries"], 3);
}

TEST_F(LogAnalyzerStreamTest, SmallAppendsReuseCapacityAndKeepInputOrderOnTies) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    auto settings = analyzer.getSettings();
    settings.lineParsePattern = R"(^\[(.{19})\] (\w+): (.*)$)";
    ASSERT_TRUE(analyzer.setSettings(settings));
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());

    const std::string path = std::string(LOGANALYZER_TEST_DATA_DIR) + "/test2.log";
    const auto action = ParserErrorAction::Throw;
    constexpr size_t count = 2048;
    size_t capacityChanges = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto capacity = analyzer.getEntries().capacity();
        std::istringstream input("[2023-10-27 10:00:01] ERROR: " + std::to_string(i) + '\n');
        const auto result = i % 2 == 0 ? analyzer.streamIn(input, "live", action) : analyzer.append(path, action);
        ASSERT_TRUE(result) << result.error().toString();
        if (analyzer.getEntries().capacity() != capacity) ++capacityChanges;
        for (const auto& report : {*result, analyzer.getLastReportSnapshot()}) {
            EXPECT_EQ(report.status, ParseError::SUCCESS);
            EXPECT_EQ(report.linesProcessed, 1u);
            EXPECT_EQ(report.successfulParses, 1u);
            EXPECT_TRUE(report.parseErrors.empty());
        }
    }
    EXPECT_LT(capacityChanges, 30u);
    const auto& entries = analyzer.getEntries();
    ASSERT_EQ(entries.size(), count);
    for (size_t i = 0; i < count; ++i) {
        EXPECT_EQ(entries[i].message, i % 2 == 0 ? std::to_string(i) : "Message 2 from file 2") << i;
    }
    const auto stats = analyzer.getAllStatisticReports().at("log_level_count");
    EXPECT_EQ(stats.at("total_entries"), count);
    EXPECT_EQ(stats.at("counts").at("ERROR"), count / 2);
    EXPECT_EQ(stats.at("counts").at("INFO"), count / 2);
}

TEST_F(LogAnalyzerStreamTest, VisitFilesInInputOrderAndSortOnlyAnInterleavedBatch) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    auto settings = analyzer.getSettings();
    settings.lineParsePattern = R"(^\[(.{19})\] (\w+): (.*)$)";
    settings.logEntryStartPattern = R"(^\[)";
    ASSERT_TRUE(analyzer.setSettings(settings));
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    std::istringstream seed(
        "[2023-10-27 10:00:00] INFO: seed 1\n"
        "[2023-10-27 10:00:01] INFO: seed 2\n"
        "[2023-10-27 10:00:02] INFO: seed 3\n");
    const auto action = ParserErrorAction::Throw;
    ASSERT_TRUE(analyzer.streamIn(seed, "seed", action));
    const auto original = analyzer.getEntriesSnapshot();
    const auto stats = analyzer.getAllStatisticReports();

    const std::string dir = LOGANALYZER_TEST_DATA_DIR;
    std::vector<LogEntry> batch;
    auto collect = [&](LogEntry&& entry) { batch.push_back(std::move(entry)); };
    auto first = analyzer.visitFile(dir + "/test1.log", action, collect);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->successfulParses, 2u);
    EXPECT_FALSE(LogAnalyzer::sortByTimestamp(batch));
    auto second = analyzer.visitFile(dir + "/test2.log", action, collect);
    ASSERT_TRUE(second);
    EXPECT_EQ(second->successfulParses, 1u);
    ASSERT_EQ(batch.size(), 3u);
    EXPECT_EQ(batch[1].sourceLineNumber, 2u);
    EXPECT_EQ(batch[2].sourceFile, dir + "/test2.log");
    EXPECT_EQ(batch[2].sourceLineNumber, 1u);
    EXPECT_TRUE(LogAnalyzer::sortByTimestamp(batch));
    EXPECT_EQ(batch[0].message, "Message 1 from file 1");
    EXPECT_EQ(batch[1].message, "Message 2 from file 2");
    EXPECT_EQ(batch[2].message, "Message 3 from file 1");
    EXPECT_FALSE(LogAnalyzer::sortByTimestamp(batch));
    EXPECT_EQ(analyzer.getEntriesSnapshot(), original);
    EXPECT_EQ(analyzer.getAllStatisticReports(), stats);
    EXPECT_EQ(analyzer.getLastReportSnapshot().linesProcessed, 3u);
}

TEST_F(LogAnalyzerStreamTest, VisitFileReportsParseAndOpenFailuresSeparately) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    std::string path = (std::filesystem::temp_directory_path() / "loganalyzer_visit_XXXXXX").string();
    const int fd = ::mkstemp(path.data());
    ASSERT_GE(fd, 0);
    ::close(fd);
    std::ofstream(path) << "2026-01-01 10:00:02 INFO: later\nbad\n2026-01-01 10:00:01 INFO: earlier\n";
    std::vector<std::string> messages;
    auto visit = [&](LogEntry&& entry) { messages.push_back(std::move(entry.message)); };
    const auto action = ParserErrorAction::Throw;
    auto report = analyzer.visitFile(path, action, visit);
    auto empty = analyzer.visitFile(path, action, {});
    std::filesystem::remove(path);
    ASSERT_TRUE(report);
    EXPECT_EQ(report->status, ParseError::PARTIAL_FAILURE);
    EXPECT_EQ(report->linesProcessed, 3u);
    EXPECT_EQ(report->successfulParses, 2u);
    ASSERT_EQ(report->parseErrors.size(), 1u);
    EXPECT_EQ(report->parseErrors[0].lineNumber, 2u);
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error().code, Code::InvalidArgument);
    auto missing = analyzer.visitFile(path, action, visit);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, Code::FileNotFound);
    EXPECT_EQ(messages, (std::vector<std::string>{"later", "earlier"}));
    EXPECT_EQ(analyzer.getLastReportSnapshot().linesProcessed, 0u);
}

TEST_F(LogAnalyzerStreamTest, VisitFilePropagatesVisitorExceptions) {
    std::string path = (std::filesystem::temp_directory_path() / "loganalyzer_visit_throw_XXXXXX").string();
    const int fd = ::mkstemp(path.data());
    ASSERT_GE(fd, 0);
    ::close(fd);
    struct Cleanup { std::string p; ~Cleanup() { std::filesystem::remove(p); } } cleanup{path};
    std::ofstream(path) << "2026-01-01 10:00:00 INFO: first\n2026-01-01 10:00:01 INFO: second\n";

    size_t calls = 0;
    try {
        (void)analyzer.visitFile(path, ParserErrorAction::Throw, [&](LogEntry&&) {
            ++calls;
            throw std::runtime_error("visitor failed");
        });
        FAIL() << "Expected std::runtime_error";
    } catch (const std::runtime_error& err) {
        EXPECT_STREQ(err.what(), "visitor failed");
    }
    EXPECT_EQ(calls, 1u);
}

TEST_F(LogAnalyzerStreamTest, AppendUpdatesLastReportSnapshot) {
    const std::string filePath = "test_append_last_report.log";
    {
        std::ofstream ofs(filePath);
        ofs << "2023-01-01 10:00:00 INFO: Entry 1\n";
        ofs << "2023-01-01 10:01:00 ERROR: Entry 2\n";
    }

    auto appendResult = analyzer.append(filePath, ParserErrorAction::Warn);
    std::remove(filePath.c_str());
    ASSERT_TRUE(appendResult.has_value()) << appendResult.error().toString();

    const auto reportSnapshot = analyzer.getLastReportSnapshot();
    EXPECT_EQ(reportSnapshot.successfulParses, appendResult->successfulParses);
    EXPECT_EQ(reportSnapshot.status, appendResult->status);
}

TEST_F(LogAnalyzerStreamTest, AppendUpdatesStatisticsWhenAnalyzerStartsEmpty) {
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());

    const std::string filePath = "test_append_stats_empty.log";
    {
        std::ofstream ofs(filePath);
        ofs << "2023-01-01 10:00:00 INFO: Entry 1\n";
        ofs << "2023-01-01 10:01:00 ERROR: Entry 2\n";
    }

    auto appendResult = analyzer.append(filePath, ParserErrorAction::Warn);
    std::remove(filePath.c_str());
    ASSERT_TRUE(appendResult.has_value()) << appendResult.error().toString();

    const auto reports = analyzer.getAllStatisticReports();
    ASSERT_TRUE(reports.contains("log_level_count"));
    const auto& report = reports.at("log_level_count");
    ASSERT_EQ(report["total_entries"], 2);
    ASSERT_EQ(report["counts"]["INFO"], 1);
    ASSERT_EQ(report["counts"]["ERROR"], 1);
}

TEST_F(LogAnalyzerStreamTest, StreamInUpdatesStatisticsWhenAnalyzerStartsEmpty) {
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());

    std::stringstream ss;
    ss << "2023-01-01 10:00:00 INFO: Stream entry 1\n";
    ss << "2023-01-01 10:01:00 WARNING: Stream entry 2\n";

    auto streamResult = analyzer.streamIn(ss, "stats_stream", ParserErrorAction::Warn);
    ASSERT_TRUE(streamResult.has_value()) << streamResult.error().toString();

    const auto reports = analyzer.getAllStatisticReports();
    ASSERT_TRUE(reports.contains("log_level_count"));
    const auto& report = reports.at("log_level_count");
    ASSERT_EQ(report["total_entries"], 2);
    ASSERT_EQ(report["counts"]["INFO"], 1);
    ASSERT_EQ(report["counts"]["WARNING"], 1);
}

TEST_F(LogAnalyzerStreamTest, StreamInUpdatesLastReportSnapshot) {
    std::stringstream ss;
    ss << "2023-01-01 10:00:00 INFO: Stream entry 1\n";
    ss << "2023-01-01 10:01:00 WARNING: Stream entry 2\n";

    auto streamResult = analyzer.streamIn(ss, "report_stream", ParserErrorAction::Warn);
    ASSERT_TRUE(streamResult.has_value()) << streamResult.error().toString();

    const auto reportSnapshot = analyzer.getLastReportSnapshot();
    EXPECT_EQ(reportSnapshot.successfulParses, streamResult->successfulParses);
    EXPECT_EQ(reportSnapshot.status, streamResult->status);
}

TEST_F(LogAnalyzerStreamTest, StreamInPreservesStateOnReadFailure) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    std::istringstream empty;
    const auto initial = analyzer.streamIn(empty, "empty", ParserErrorAction::Throw);
    ASSERT_TRUE(initial);
    EXPECT_EQ(initial->linesProcessed, 0u);
    std::istringstream seed("2026-01-01 10:00:00 INFO: first\n2026-01-01 10:00:01 INFO: last");
    const auto saved = analyzer.streamIn(seed, "seed", ParserErrorAction::Throw);
    ASSERT_TRUE(saved);
    ASSERT_EQ(saved->successfulParses, 2u);
    const auto entries = analyzer.getEntriesSnapshot();
    const auto stats = analyzer.getAllStatisticReports();

    for (auto action : {ParserErrorAction::Ignore, ParserErrorAction::Warn, ParserErrorAction::Throw}) {
        SCOPED_TRACE(static_cast<int>(action));
        const auto checkFailure = [&](const ErrorCode::Result<AnalysisReport>& result) {
            EXPECT_FALSE(result);
            if (!result) EXPECT_EQ(result.error(), ErrorCode::Error::fileNotReadable("broken.log"));
            EXPECT_EQ(analyzer.getEntriesSnapshot(), entries);
            EXPECT_EQ(analyzer.getAllStatisticReports(), stats);
            const auto report = analyzer.getLastReportSnapshot();
            EXPECT_EQ(report.status, saved->status);
            EXPECT_EQ(report.linesProcessed, saved->linesProcessed);
            EXPECT_EQ(report.successfulParses, saved->successfulParses);
            EXPECT_TRUE(report.parseErrors.empty());
        };
        std::ifstream unopened;
        checkFailure(analyzer.streamIn(unopened, "broken.log", action));
        std::ifstream missing("missing.log");
        checkFailure(analyzer.streamIn(missing, "broken.log", action));
        std::istringstream input("2026-01-01 10:00:02 ERROR: partial\n");
        input.setstate(std::ios::failbit);
        checkFailure(analyzer.streamIn(input, "broken.log", action));
        input.clear();
        checkFailure(analyzer.streamIn(input, "broken.log", action, {}, [&](double, std::string_view message) {
            if (message == "Parsing line 1") input.setstate(std::ios::failbit);
        }));
    }
}

TEST_F(LogAnalyzerStreamTest, ProgressLosesNothingFromABufferThatSeeksOnlyByOffset) {
    struct OffsetBuffer : std::stringbuf {
        using std::stringbuf::stringbuf;
        pos_type seekpos(pos_type, std::ios::openmode) override { return off_type(-1); }
    } buffer("2026-01-01 10:00:00 INFO: skipped\n2026-01-01 10:00:01 INFO: kept\n");
    std::istream input(&buffer);
    std::string line;
    std::getline(input, line);
    const auto report = analyzer.streamIn(input, "offset.log", ParserErrorAction::Throw, std::nullopt, [](double, std::string_view) {});
    ASSERT_TRUE(report) << report.error().toString();
    EXPECT_EQ(report->successfulParses, 1u);
}

TEST_F(LogAnalyzerStreamTest, StreamsWithExceptionsSwitchedOnAreReadLikeOthers) {
    struct FailingBuffer : std::stringbuf {
        using std::stringbuf::stringbuf;
        int_type underflow() override { throw std::runtime_error("simulated read failure"); }
    };
    const std::string lines = "2026-01-01 10:00:00 INFO: first\n2026-01-01 10:00:01 INFO: last";
    constexpr auto all = std::ios::badbit | std::ios::failbit | std::ios::eofbit;
    for (const auto mask : {std::ios::goodbit, std::ios::badbit, std::ios::failbit, std::ios::eofbit, all}) {
        SCOPED_TRACE(static_cast<int>(mask));
        std::istringstream complete(lines);
        complete.exceptions(mask);
        std::vector<std::string> progress;
        const auto report = analyzer.streamIn(complete, "complete.log", ParserErrorAction::Throw, std::nullopt,
            [&](double, std::string_view message) { progress.emplace_back(message); });
        ASSERT_TRUE(report) << report.error().toString();
        EXPECT_EQ(report->successfulParses, 2u);
        EXPECT_EQ(progress, (std::vector<std::string>{"Starting", "Parsing line 1", "Parsing line 2", "Complete"}));

        FailingBuffer buffer(lines, std::ios::in);
        std::istream failing(&buffer);
        failing.exceptions(mask);
        const auto failed = analyzer.streamIn(failing, "broken.log", ParserErrorAction::Throw);
        ASSERT_FALSE(failed);
        EXPECT_EQ(failed.error(), ErrorCode::Error::fileNotReadable("broken.log"));
    }

    std::ifstream missing("missing.log");
    missing.exceptions(std::ios::badbit);
    const auto failed = analyzer.streamIn(missing, "missing.log", ParserErrorAction::Throw);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error(), ErrorCode::Error::fileNotReadable("missing.log"));
}

TEST_F(LogAnalyzerStreamTest, ConcurrentAppendAndFilterIsStable) {
    const std::string filePath1 = "test_concurrent_append_1.log";
    const std::string filePath2 = "test_concurrent_append_2.log";

    {
        std::ofstream ofs(filePath1);
        for (int i = 0; i < 150; ++i) {
            ofs << "2023-01-01 10:00:" << (i % 60 < 10 ? "0" : "") << (i % 60)
                << " INFO: append-a-" << i << "\n";
        }
    }
    {
        std::ofstream ofs(filePath2);
        for (int i = 0; i < 150; ++i) {
            ofs << "2023-01-01 11:00:" << (i % 60 < 10 ? "0" : "") << (i % 60)
                << " DEBUG: append-b-" << i << "\n";
        }
    }

    std::atomic<bool> writerDone{false};
    std::atomic<bool> writerOk{true};
    std::atomic<int> reads = 0;
    std::atomic<bool> waited = false;
    std::atomic<bool> readerSeen = false;
    // The writer waits for the first reader, else it can end before one is there.
    const ProgressCallback waitForReader = [&](double, std::string_view) {
        if (waited.exchange(true)) return;
        for (int i = 0; i < 30000 && reads == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        readerSeen = reads > 0;
    };

    auto writer = std::async(std::launch::async, [&]() {
        auto r1 = analyzer.append(filePath1, ParserErrorAction::Warn, std::nullopt, waitForReader);
        auto r2 = analyzer.append(filePath2, ParserErrorAction::Warn);
        writerOk.store(r1.has_value() && r2.has_value());
        writerDone.store(true);
    });

    auto cond = FilterCondition::createString(LogEntryField::LEVEL, FilterOperator::NOT_EQUALS, "NONE");
    ASSERT_TRUE(cond.has_value());
    FilterExpression all(*cond);

    size_t observedMax = 0;
    for (; reads < 400 && !writerDone.load(); ++reads) {
        auto filteredResult = analyzer.getFilteredEntries(all);
        ASSERT_TRUE(filteredResult.has_value()) << filteredResult.error().toString();
        observedMax = std::max(observedMax, filteredResult->size());

        std::stringstream ss;
        ASSERT_TRUE(analyzer.exportAsJson(ss, all, false));
        nlohmann::json j;
        ASSERT_NO_THROW(j = nlohmann::json::parse(ss.str()));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    writer.wait();
    std::remove(filePath1.c_str());
    std::remove(filePath2.c_str());
    ASSERT_TRUE(writerOk.load());
    EXPECT_TRUE(readerSeen);
    EXPECT_GT(reads, 0);

    auto finalEntries = analyzer.getEntriesSnapshot();
    EXPECT_EQ(finalEntries.size(), 300);
    EXPECT_LE(observedMax, finalEntries.size());
}

TEST_F(LogAnalyzerStreamTest, ConcurrentAppendFromTwoThreadsPreservesAllEntries) {
    const std::string filePath1 = "test_concurrent_append_threads_1.log";
    const std::string filePath2 = "test_concurrent_append_threads_2.log";

    {
        std::ofstream ofs(filePath1);
        for (int i = 0; i < 120; ++i) {
            ofs << "2023-01-01 10:10:" << (i % 60 < 10 ? "0" : "") << (i % 60)
                << " INFO: thread-a-" << i << "\n";
        }
    }
    {
        std::ofstream ofs(filePath2);
        for (int i = 0; i < 130; ++i) {
            ofs << "2023-01-01 10:20:" << (i % 60 < 10 ? "0" : "") << (i % 60)
                << " INFO: thread-b-" << i << "\n";
        }
    }

    auto f1 = std::async(std::launch::async, [&]() {
        return analyzer.append(filePath1, ParserErrorAction::Warn);
    });
    auto f2 = std::async(std::launch::async, [&]() {
        return analyzer.append(filePath2, ParserErrorAction::Warn);
    });

    auto r1 = f1.get();
    auto r2 = f2.get();
    std::remove(filePath1.c_str());
    std::remove(filePath2.c_str());
    ASSERT_TRUE(r1.has_value()) << r1.error().toString();
    ASSERT_TRUE(r2.has_value()) << r2.error().toString();

    auto snapshot = analyzer.getEntriesSnapshot();
    std::vector<std::string> actual;
    actual.reserve(snapshot.size());
    for (const auto& entry : snapshot) actual.push_back(entry.message);
    std::ranges::sort(actual);
    std::vector<std::string> expected;
    expected.reserve(250);
    for (int i = 0; i < 120; ++i) expected.push_back("thread-a-" + std::to_string(i));
    for (int i = 0; i < 130; ++i) expected.push_back("thread-b-" + std::to_string(i));
    std::ranges::sort(expected);
    EXPECT_EQ(actual, expected);
}

TEST_F(LogAnalyzerStreamTest, ConcurrentAnalyzeStreamUsesIndependentParserState) {
    LogAnalyzerSettings settings;
    settings.lineParsePattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) (\w+): ([\s\S]*)$)";
    settings.logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2} \w+:)";
    settings.fieldMappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional<size_t>(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(3), {}}
    };
    auto settingsResult = analyzer.setSettings(settings);
    ASSERT_TRUE(settingsResult.has_value()) << settingsResult.error().toString();

    const std::string filePath1 = "test_stream_concurrent_1.log";
    const std::string filePath2 = "test_stream_concurrent_2.log";
    {
        std::ofstream ofs(filePath1);
        for (int i = 0; i < 100; ++i) {
            ofs << "2023-01-01 12:00:" << (i % 60 < 10 ? "0" : "") << (i % 60)
                << " INFO: entry-a-" << i << "\n";
            ofs << "  continuation-a-" << i << "\n";
        }
    }
    {
        std::ofstream ofs(filePath2);
        for (int i = 0; i < 100; ++i) {
            ofs << "2023-01-01 13:00:" << (i % 60 < 10 ? "0" : "") << (i % 60)
                << " INFO: entry-b-" << i << "\n";
            ofs << "  continuation-b-" << i << "\n";
        }
    }

    std::vector<std::string> messagesA;
    std::vector<std::string> messagesB;

    auto f1 = std::async(std::launch::async, [&]() {
        return analyzer.analyzeStream({filePath1}, [&](const LogEntry& entry) {
            messagesA.push_back(entry.message);
            return true;
        }, ParserErrorAction::Warn);
    });
    auto f2 = std::async(std::launch::async, [&]() {
        return analyzer.analyzeStream({filePath2}, [&](const LogEntry& entry) {
            messagesB.push_back(entry.message);
            return true;
        }, ParserErrorAction::Warn);
    });

    auto r1 = f1.get();
    auto r2 = f2.get();
    std::remove(filePath1.c_str());
    std::remove(filePath2.c_str());

    ASSERT_TRUE(r1.has_value()) << r1.error().toString();
    ASSERT_TRUE(r2.has_value()) << r2.error().toString();
    std::vector<std::string> expectedA;
    std::vector<std::string> expectedB;
    expectedA.reserve(100);
    expectedB.reserve(100);
    for (int i = 0; i < 100; ++i) {
        expectedA.push_back("entry-a-" + std::to_string(i) + "\n  continuation-a-" + std::to_string(i));
        expectedB.push_back("entry-b-" + std::to_string(i) + "\n  continuation-b-" + std::to_string(i));
    }
    EXPECT_EQ(messagesA, expectedA);
    EXPECT_EQ(messagesB, expectedB);
}

TEST_F(LogAnalyzerStreamTest, AppendDoesNotThrowWhenParserConfiguredToThrow) {
    LogAnalyzerSettings settings;
    settings.lineParsePattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) (\w+): (.*)$)";
    settings.fieldMappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional<size_t>(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(3), {}}
    };
    settings.parserErrorAction = ParserErrorAction::Throw;
    auto settingsResult = analyzer.setSettings(settings);
    ASSERT_TRUE(settingsResult.has_value()) << settingsResult.error().toString();

    const std::string seedFile = "test_append_throw_seed.log";
    {
        std::ofstream ofs(seedFile);
        ofs << "2023-01-01 10:00:00 INFO: seed line\n";
    }
    auto seedLoad = analyzer.loadAndReplace(seedFile, ParserErrorAction::Warn);
    std::remove(seedFile.c_str());
    ASSERT_TRUE(seedLoad.has_value()) << seedLoad.error().toString();

    const std::string appendFile = "test_append_throw.log";
    {
        std::ofstream ofs(appendFile);
        ofs << "bad line\n";
        ofs << "2023-01-01 10:00:01 INFO: valid append line\n";
    }

    ErrorCode::Result<AnalysisReport> appendResult;
    EXPECT_NO_THROW({
        appendResult = analyzer.append(appendFile, ParserErrorAction::Throw);
    });
    std::remove(appendFile.c_str());

    ASSERT_TRUE(appendResult.has_value());
    EXPECT_EQ(appendResult->status, ParseError::PARTIAL_FAILURE);

    const auto entries = analyzer.getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].message, "seed line");
    EXPECT_EQ(entries[1].message, "valid append line");
}

TEST_F(LogAnalyzerStreamTest, AnalyzeStreamDoesNotThrowWhenParserConfiguredToThrow) {
    LogAnalyzerSettings settings;
    settings.lineParsePattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) (\w+): (.*)$)";
    settings.fieldMappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional<size_t>(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(3), {}}
    };
    settings.parserErrorAction = ParserErrorAction::Throw;
    auto settingsResult = analyzer.setSettings(settings);
    ASSERT_TRUE(settingsResult.has_value()) << settingsResult.error().toString();

    const std::string filePath = "test_analyze_stream_throw.log";
    {
        std::ofstream ofs(filePath);
        ofs << "bad line\n";
        ofs << "2023-01-01 10:00:01 INFO: valid stream line\n";
    }

    size_t callbackCount = 0;
    ErrorCode::Result<void> streamResult;
    EXPECT_NO_THROW({
        streamResult = analyzer.analyzeStream({filePath}, [&](const LogEntry&) {
            ++callbackCount;
            return true;
        }, ParserErrorAction::Throw);
    });
    std::remove(filePath.c_str());

    ASSERT_FALSE(streamResult.has_value());
    EXPECT_EQ(callbackCount, 0u);
}

TEST_F(LogAnalyzerStreamTest, EmptySourceCapturesSurviveDeliveryAndFlush) {
    const std::string path = std::string(LOGANALYZER_TEST_DATA_DIR) + "/test1.log";
    auto settings = analyzer.getSettings();
    settings.lineParsePattern = R"(^(.*)\[.*$)";
    settings.fieldMappings = {{LogEntryField::SOURCE_FILE, std::make_optional(1)}};
    for (bool multiline : {false, true}) {
        SCOPED_TRACE(multiline);
        if (multiline) settings.logEntryStartPattern = R"(^\[)";
        ASSERT_TRUE(analyzer.setSettings(settings));
        std::vector<std::string> sources;
        const auto result = analyzer.analyzeStream({path}, [&](const LogEntry& entry) {
            sources.push_back(entry.sourceFile);
            return true;
        }, ParserErrorAction::Throw);
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(sources, (std::vector<std::string>{"", ""}));
    }
}

TEST_F(LogAnalyzerStreamTest, StopSkipsBufferedEntryAndRemainingFiles) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    auto settings = analyzer.getSettings();
    settings.lineParsePattern = R"(^\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})\] (\w+): (.*)$)";
    settings.logEntryStartPattern = R"(^\[\d{4}-)";
    ASSERT_TRUE(analyzer.setSettings(settings));

    const std::string filePath = std::string(LOGANALYZER_TEST_DATA_DIR) + "/test1.log";
    const std::string missing = filePath + ".missing";
    std::vector<std::string> messages;
    auto result = analyzer.analyzeStream({filePath, missing}, [&](const LogEntry& entry) {
        messages.push_back(entry.message);
        return false;
    }, ParserErrorAction::Throw);

    ASSERT_TRUE(result) << result.error().toString();
    EXPECT_EQ(messages, (std::vector<std::string>{"Message 1 from file 1"}));
}

TEST_F(LogAnalyzerStreamTest, CancelFromCallbackFlushesPendingEntryAndSkipsNextFile) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    auto settings = analyzer.getSettings();
    settings.lineParsePattern = R"(^\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})\] (\w+): ([\s\S]*)$)";
    settings.logEntryStartPattern = R"(^\[\d{4}-)";
    ASSERT_TRUE(analyzer.setSettings(settings));

    std::string path = (std::filesystem::temp_directory_path() / "loganalyzer_cancel_stream_XXXXXX").string();
    const int fd = ::mkstemp(path.data());
    ASSERT_GE(fd, 0);
    ::close(fd);
    struct Cleanup { std::string p; ~Cleanup() { std::filesystem::remove(p); } } cleanup{path};
    std::ofstream(path)
        << "[2023-10-27 10:00:01] INFO: first\n"
        << "  cont 1\n"
        << "[2023-10-27 10:00:02] ERROR: second\n"
        << "  cont 2\n"
        << "[2023-10-27 10:00:03] INFO: third\n";

    const std::string missing = path + ".missing";
    CancellationToken token;
    std::vector<std::string> messages;
    const auto result = analyzer.analyzeStream({path, missing}, [&](const LogEntry& entry) {
        messages.push_back(entry.message);
        token.cancel();
        return true;
    }, ParserErrorAction::Throw, &token);

    ASSERT_TRUE(result) << result.error().toString();
    EXPECT_EQ(messages, (std::vector<std::string>{"first\n  cont 1", "second"}));

    // A token cancelled beforehand opens no file at all.
    messages.clear();
    const auto skipped = analyzer.analyzeStream({missing}, [&](const LogEntry& entry) {
        messages.push_back(entry.message);
        return true;
    }, ParserErrorAction::Throw, &token);
    ASSERT_TRUE(skipped) << skipped.error().toString();
    EXPECT_TRUE(messages.empty());

    // A null token pointer leaves parsing enabled.
    const auto all = analyzer.analyzeStream({path}, [&](const LogEntry& entry) {
        messages.push_back(entry.message);
        return true;
    }, ParserErrorAction::Throw, static_cast<CancellationToken*>(nullptr));
    ASSERT_TRUE(all) << all.error().toString();
    EXPECT_EQ(messages.size(), 3u);
}

TEST_F(LogAnalyzerStreamTest, CancelDuringReadDropsPartialLineAndIgnoresInterruptedReadError) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    auto settings = analyzer.getSettings();
    settings.logEntryStartPattern = R"(^\d{4}-)";
    ASSERT_TRUE(analyzer.setSettings(settings));

    struct CinGuard {
        std::streambuf* saved = std::cin.rdbuf();
        ~CinGuard() {
            std::cin.rdbuf(saved);
            std::cin.clear();
        }
    };

    struct CancelOnUnderflowBuf : std::streambuf {
        std::string data;
        CancellationToken* token;
        bool failOnEof;
        bool supplied = false;

        CancelOnUnderflowBuf(std::string text, CancellationToken* tok, bool fail)
            : data(std::move(text)), token(tok), failOnEof(fail) {}

        int_type underflow() override {
            if (!supplied) {
                supplied = true;
                setg(data.data(), data.data(), data.data() + data.size());
                return traits_type::to_int_type(*gptr());
            }
            if (token) token->cancel();
            if (failOnEof) throw std::runtime_error("interrupted read");
            return traits_type::eof();
        }
    };

    const std::string missing = (std::filesystem::temp_directory_path() / "loganalyzer_never_opened.log").string();

    // Cancelled mid-line on EOF: drop the partial line just read, still flush the pending entry.
    {
        CinGuard guard;
        CancellationToken token;
        CancelOnUnderflowBuf buf(
            "2026-01-01 10:00:00 INFO: first\n  detail\n2026-01-01 10:00:01 INFO: half", &token, false);
        std::cin.rdbuf(&buf);
        std::cin.clear();

        std::vector<std::string> messages;
        const auto res = analyzer.analyzeStream({"-", missing}, [&](const LogEntry& entry) {
            messages.push_back(entry.message);
            return true;
        }, ParserErrorAction::Throw, &token);
        ASSERT_TRUE(res) << res.error().toString();
        EXPECT_EQ(messages, (std::vector<std::string>{"first\n  detail"}));
    }

    // Read failure caused by interruption returns success and delivers the pending entry.
    {
        CinGuard guard;
        CancellationToken token;
        CancelOnUnderflowBuf buf("2026-01-01 10:00:00 INFO: pending\n", &token, true);
        std::cin.rdbuf(&buf);
        std::cin.clear();

        std::vector<std::string> messages;
        const auto res = analyzer.analyzeStream({"-", missing}, [&](const LogEntry& entry) {
            messages.push_back(entry.message);
            return true;
        }, ParserErrorAction::Throw, &token);
        ASSERT_TRUE(res) << res.error().toString();
        EXPECT_EQ(messages, (std::vector<std::string>{"pending"}));
    }

    // Without cancellation, the same read failure still reports FileNotReadable.
    {
        CinGuard guard;
        CancelOnUnderflowBuf buf("2026-01-01 10:00:00 INFO: pending\n", nullptr, true);
        std::cin.rdbuf(&buf);
        std::cin.clear();

        const auto res = analyzer.analyzeStream({"-"}, [](const LogEntry&) {
            return true;
        }, ParserErrorAction::Throw);
        ASSERT_FALSE(res);
        EXPECT_EQ(res.error(), ErrorCode::Error::fileNotReadable("stdin"));
    }
}

TEST_F(LogAnalyzerStreamTest, EveryFileHasItsOwnEntriesLineNumbersAndWarnings) {
    auto settings = analyzer.getSettings();
    settings.logEntryStartPattern = "^[2X]";
    ASSERT_TRUE(analyzer.setSettings(settings));
    const std::vector<std::string> files{"test_two_files_1.log", "test_two_files_2.log"};
    for (const auto& file : files) {
        std::ofstream out(file);
        for (int i = 0; i < 12; ++i) out << "X broken\n";
        out << "2026-01-01 10:00:00 INFO: last\n  of " << file << '\n';
    }

    std::vector<std::string> entries;
    testing::internal::CaptureStderr();
    const auto result = analyzer.analyzeStream(files, [&](const LogEntry& entry) {
        entries.push_back(entry.sourceFile + ':' + std::to_string(entry.sourceLineNumber.value_or(0)) + ' ' + entry.message);
        return true;
    }, ParserErrorAction::Warn);
    const auto warnings = testing::internal::GetCapturedStderr();
    for (const auto& file : files) std::remove(file.c_str());

    ASSERT_TRUE(result) << result.error().toString();
    EXPECT_EQ(entries, (std::vector<std::string>{files[0] + ":13 last\n  of " + files[0], files[1] + ":13 last\n  of " + files[1]}));
    EXPECT_EQ(std::ranges::count(warnings, '\n'), 22) << warnings;
    for (const auto& file : files) {
        EXPECT_NE(warnings.find("Warning: 2 more parse warning(s) suppressed for " + file + ".\n"), std::string::npos) << warnings;
    }
}

TEST_F(LogAnalyzerStreamTest, LateLinesReuseCapacityAndLandInOrder) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    // The lines of two sources arrive one by one, those of the second source five seconds late.
    const auto second = [](int line) { return line % 2 == 0 ? line : std::max(line - 5, 0); };
    std::vector<int> expected;
    size_t capacityChanges = 0;
    for (int line = 0; line < 600; ++line) {
        const auto capacity = analyzer.getEntries().capacity();
        std::istringstream input(std::format("2026-01-01 10:{:02}:{:02} INFO: {}\n", second(line) / 60, second(line) % 60, line));
        ASSERT_TRUE(analyzer.streamIn(input, "live", ParserErrorAction::Throw));
        if (analyzer.getEntries().capacity() != capacity) ++capacityChanges;
        expected.push_back(line);
    }
    EXPECT_LT(capacityChanges, 30u);
    std::ranges::stable_sort(expected, {}, second);
    std::vector<int> lines;
    for (const auto& entry : analyzer.getEntries()) lines.push_back(std::stoi(entry.message));
    EXPECT_EQ(lines, expected);
}

TEST_F(LogAnalyzerStreamTest, StreamInKeepsOrderWithinAndAcrossOverlappingBatches) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    std::stringstream first;
    std::stringstream second;
    second << "2026-01-01 09:59:59 INFO: earlier\n";
    std::vector<std::string> expected{"earlier"};
    for (int i = 0; i < 50; ++i) {
        auto message = "first " + std::to_string(i);
        first << "2026-01-01 10:00:00 INFO: " << message << '\n';
        expected.push_back(std::move(message));
    }
    second << "2026-01-01 10:00:00 INFO: later input\n";
    expected.push_back("later input");

    ASSERT_TRUE(analyzer.streamIn(first, "first", ParserErrorAction::Throw));
    ASSERT_TRUE(analyzer.streamIn(second, "second", ParserErrorAction::Throw));
    std::vector<std::string> messages;
    for (const auto& entry : analyzer.getEntriesSnapshot()) {
        messages.push_back(entry.message);
    }
    EXPECT_EQ(messages, expected);
}

TEST_F(LogAnalyzerStreamTest, LoadAndReplaceKeepsEqualTimestampsInInputOrder) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    std::string path = (std::filesystem::temp_directory_path() / "loganalyzer_replace_XXXXXX").string();
    const int fd = ::mkstemp(path.data());
    ASSERT_GE(fd, 0);
    ::close(fd);
    {
        std::ofstream file(path);
        for (int i = 0; i < 50; ++i) {
            file << "2026-01-01 10:00:00 INFO: entry " << i << '\n';
        }
    }
    auto result = analyzer.loadAndReplace(path, ParserErrorAction::Throw);
    std::filesystem::remove(path);

    ASSERT_TRUE(result) << result.error().toString();
    auto entries = analyzer.getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 50u);
    for (size_t i = 0; i < entries.size(); ++i) {
        EXPECT_EQ(entries[i].message, "entry " + std::to_string(i));
    }
}

TEST_F(LogAnalyzerStreamTest, AppendPreservesEarlierFilesAtTheBoundaryAndRefreshesTheReport) {
    ::setenv("TZ", "UTC", 1);
    ::tzset();
    const std::string first = writeTemp("2026-01-01 10:00:00 INFO: original\n");
    const std::string overlap = writeTemp("2026-01-01 09:59:00 INFO: earlier\n"
                                          "2026-01-01 10:00:00 INFO: tied\n");
    const std::string before = writeTemp("2026-01-01 09:58:00 INFO: oldest\n");
    const std::string empty = writeTemp("");

    const auto action = ParserErrorAction::Throw;
    ASSERT_TRUE(analyzer.load(first, action));
    ASSERT_TRUE(analyzer.append(overlap, action));
    ASSERT_TRUE(analyzer.append(before, action));
    ASSERT_TRUE(analyzer.append(empty, action));

    EXPECT_EQ(analyzer.getLastReportSnapshot().linesProcessed, 0u);
    EXPECT_EQ(messagesOf(analyzer), (std::vector<std::string>{"oldest", "earlier", "original", "tied"}));
}

TEST_F(LogAnalyzerStreamTest, StoppingAtMultilineEndSkipsSubsequentFiles) {
    const std::string first = writeTemp("2023-05-01 10:02:00 ERROR: Third entry\n");
    const std::string second = writeTemp("2023-05-01 10:00:00 INFO: First entry\n"
                                         "2023-05-01 10:01:00 WARNING: Second entry\n");

    LogAnalyzerSettings settings;
    settings.lineParsePattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): ([\s\S]*)$)";
    settings.logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2} )";
    LogAnalyzer multilineAnalyzer(settings);

    std::vector<std::string> messages;
    auto result = multilineAnalyzer.analyzeStream({first, second}, [&](const LogEntry& entry) {
        messages.push_back(entry.message);
        return false;
    }, ParserErrorAction::Throw);
    ASSERT_TRUE(result) << result.error().toString();
    EXPECT_EQ(messages, std::vector<std::string>{"Third entry"});
}

TEST_F(LogAnalyzerStreamTest, EveryLoaderReadsRecordsOfSeveralLines) {
    const auto path = writeTemp("2023-05-01 10:00:00 ERROR: Stack trace\n    at frame1()\n2023-05-01 10:01:00 INFO: Recovered\n");
    LogAnalyzerSettings settings;
    settings.lineParsePattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): ([\s\S]*)$)";
    settings.logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2} )";
    const auto action = ParserErrorAction::Throw;
    const std::vector<std::string> replaced{"Stack trace\n    at frame1()", "Recovered"};
    const std::vector<std::string> added{"old", replaced[0], replaced[1]};
    EXPECT_EQ(messagesAfter(settings, [&](auto& target) { return target.load(path, action); }), replaced);
    EXPECT_EQ(messagesAfter(settings, [&](auto& target) { return target.loadAndReplace(path, action); }), replaced);
    EXPECT_EQ(messagesAfter(settings, [&](auto& target) { return target.loadAsync(path, action).get(); }), replaced);
    EXPECT_EQ(messagesAfter(settings, [&](auto& target) { return target.append(path, action); }), added);
    EXPECT_EQ(messagesAfter(settings, [&](auto& target) { std::ifstream input(path); return target.streamIn(input, path, action); }), added);
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
TEST_F(LogAnalyzerStreamTest, EveryPatternOverloadReadsItsFormat) {
    const std::vector<std::string> both{"one", "two"};
    const std::vector<std::string> added{"old", "one", "two"};
    const std::pair<std::string, std::string> formats[] = {
        {std::string(DEFAULT_LOG_REGEX_PATTERN_SV), "2023-05-01 10:00:00 INFO: one\n2023-05-01 10:01:00 ERROR: two\n"},
        {R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) \[([A-Z]+)\] (.*)$)", "2023-05-01 10:00:00 [INFO] one\n2023-05-01 10:01:00 [ERROR] two\n"}};
    for (const auto& [pattern, text] : formats) {
        SCOPED_TRACE(pattern);
        const auto path = writeTemp(text);
        EXPECT_EQ(messagesAfter({}, [&](auto& target) { return target.load(path, pattern); }), both);
        EXPECT_EQ(messagesAfter({}, [&](auto& target) { return target.loadAndReplace(path, pattern); }), both);
        EXPECT_EQ(messagesAfter({}, [&](auto& target) { return target.loadAsync(path, pattern).get(); }), both);
        EXPECT_EQ(messagesAfter({}, [&](auto& target) { return target.append(path, pattern); }), added);
        std::vector<std::string> streamed;
        EXPECT_TRUE(analyzer.analyzeStream({path}, [&](const LogEntry& entry) { streamed.push_back(entry.message); return true; }, pattern));
        EXPECT_EQ(streamed, both);
    }
}
#pragma GCC diagnostic pop

TEST_F(LogAnalyzerStreamTest, StreamInInvokesProgressCallbackForSeekableStream) {
    LogAnalyzerSettings settings;
    settings.lineParsePattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) (\w+) (.*)$)";
    settings.fieldMappings.clear();
    settings.fieldMappings.emplace_back(LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), std::vector<std::string>{"%Y-%m-%d %H:%M:%S"});
    settings.fieldMappings.emplace_back(LogEntryField::LEVEL, std::make_optional<size_t>(2));
    settings.fieldMappings.emplace_back(LogEntryField::MESSAGE, std::make_optional<size_t>(3));

    LogAnalyzer localAnalyzer(settings);
    std::stringstream ss;
    ss << "2023-03-15 00:00:00 INFO User logged in.\n";
    ss << "2023-03-15 00:01:00 WARNING Disk space low.\n";
    ss << "2023-03-15 00:02:00 ERROR Failed to connect.\n";

    std::vector<double> progressValues;
    const auto result = localAnalyzer.streamIn(
        ss,
        "progress_stream",
        ParserErrorAction::Ignore,
        std::nullopt,
        ProgressCallback([&progressValues](double progress, std::string_view) {
            progressValues.push_back(progress);
        }));

    ASSERT_TRUE(result.has_value()) << result.error().toString();
    ASSERT_FALSE(progressValues.empty());
    EXPECT_DOUBLE_EQ(progressValues.front(), 0.0);
    EXPECT_DOUBLE_EQ(progressValues.back(), 100.0);
}
