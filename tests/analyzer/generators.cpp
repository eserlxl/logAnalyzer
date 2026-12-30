// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "filter/expression.h"
#include "stats/core.h"
#include <gtest/gtest.h>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {

using namespace std::chrono_literals;
constexpr auto kIgnore = ParserErrorAction::Ignore;
constexpr auto kLog = "2026-02-12 10:00:00 INFO: first\n"
                      "2026-02-12 10:00:01 INFO: second\n";

class GeneratorsTest : public ::testing::Test {
protected:
    LogAnalyzer analyzer;
    const filter::FilterExpression all;

    void SetUp() override {
        ::setenv("TZ", "UTC", 1);
        ::tzset();
        std::string path = (std::filesystem::temp_directory_path() / "loganalyzer_generators_XXXXXX").string();
        ASSERT_NE(::mkdtemp(path.data()), nullptr);
        dir = path;
    }

    void TearDown() override {
        if (!dir.empty()) {
            std::filesystem::remove_all(dir);
        }
    }

    std::string writeLog(std::string_view content) const {
        auto path = (dir / "input.log").string();
        std::ofstream(path) << content;
        return path;
    }

private:
    std::filesystem::path dir;
};

TEST_F(GeneratorsTest, ClearWhileFilteredEntriesAreSuspended) {
    std::istringstream input(kLog);
    ASSERT_TRUE(analyzer.streamIn(input, "input", kIgnore));
    std::future<void> cleared;
    {
        auto entries = analyzer.streamFilteredEntries(all);
        auto it = entries.begin();
        ASSERT_NE(it, entries.end());
        EXPECT_EQ((*it).message, "first");

        cleared = std::async(std::launch::async, [&] { analyzer.clear(); });
        const auto state = cleared.wait_for(10s);
        EXPECT_EQ(state, std::future_status::ready);
        if (state == std::future_status::ready) {
            EXPECT_TRUE(analyzer.getEntriesSnapshot().empty());
            ++it;
            ASSERT_NE(it, entries.end());
            EXPECT_EQ((*it).message, "second");
            ++it;
            EXPECT_EQ(it, entries.end());
        }
    }
    cleared.get();
}

TEST_F(GeneratorsTest, SortedGeneratorPreservesTiesAndAnalyzerSnapshot) {
    std::vector<LogEntry> input(40);
    std::vector<size_t> expected;
    for (size_t i = 0; i < input.size(); ++i) {
        input[i].id = i;
        input[i].level = i % 2 == 0 ? LogLevel::INFO : LogLevel::ERROR;
        if (i % 2 == 1) expected.push_back(i);
    }
    for (size_t i = 0; i < input.size(); i += 2) expected.push_back(i);
    analyzer.replaceEntries(input);

    std::vector<size_t> actual;
    for (const auto& entry : analyzer.streamSortedFilteredEntries(all, filter::SortBy::LEVEL,
                                                                  filter::SortOrder::DESCENDING)) {
        actual.push_back(entry.id.value());
    }
    EXPECT_EQ(actual, expected);
    EXPECT_EQ(analyzer.getEntriesSnapshot(), input);

    const filter::FilterExpression invalid(filter::FilterLogicalOperator::AND, {});
    auto rejected = analyzer.streamSortedFilteredEntries(invalid, filter::SortBy::ID, filter::SortOrder::ASCENDING);
    EXPECT_EQ(rejected.begin(), rejected.end());
}

TEST_F(GeneratorsTest, NullAndCancelledTokensForEveryInputMethod) {
    const auto path = writeLog(kLog);
    auto cancelledToken = std::make_shared<CancellationToken>();
    cancelledToken->cancel();

    for (auto token : {std::shared_ptr<CancellationToken>{}, cancelledToken}) {
        const auto expectedStatus = token ? ParseError::CANCELLED : ParseError::SUCCESS;
        const size_t expectedCount = token ? 0 : 2;
        for (const auto& result : {
                 analyzer.loadAndReplace(path, kIgnore, token.get()),
                 analyzer.load(path, kIgnore, token.get()),
                 analyzer.append(path, kIgnore, token.get()),
                 analyzer.loadAsync(path, kIgnore, token).get()}) {
            ASSERT_TRUE(result) << result.error().toString();
            EXPECT_EQ(result->status, expectedStatus);
            EXPECT_EQ(result->successfulParses, expectedCount);
            EXPECT_EQ(result->linesProcessed, expectedCount);
        }

        std::istringstream in(kLog);
        auto streamed = analyzer.streamIn(in, "input", kIgnore, token.get());
        ASSERT_TRUE(streamed) << streamed.error().toString();
        EXPECT_EQ(streamed->status, expectedStatus);
        EXPECT_EQ(streamed->successfulParses, expectedCount);
        if (token) EXPECT_EQ(in.tellg(), std::streampos(0));

        std::istringstream direct(kLog);
        auto [entries, report] = analyzer.parseAndReport(direct, "input", kIgnore, token.get());
        EXPECT_EQ(report.status, expectedStatus);
        EXPECT_EQ(entries.size(), expectedCount);
        if (token) EXPECT_EQ(direct.tellg(), std::streampos(0));

        std::istringstream lazy(kLog);
        size_t count = 0;
        for (const auto& entry : analyzer.streamAnalyze(lazy, "input", kIgnore, {}, {}, token.get())) {
            EXPECT_EQ(entry.sourceFile, "input");
            ++count;
        }
        EXPECT_EQ(count, expectedCount);
        if (token) EXPECT_EQ(lazy.tellg(), std::streampos(0));
    }
}

TEST_F(GeneratorsTest, CancelAfterYieldLeavesBufferedEntryAndUnreadLines) {
    auto settings = analyzer.getSettings();
    settings.logEntryStartPattern = R"(^\d{4}-)";
    ASSERT_TRUE(analyzer.setSettings(settings));
    CancellationToken token;
    std::istringstream input(std::string(kLog) + "2026-02-12 10:00:02 INFO: third\n");
    auto entries = analyzer.streamAnalyze(input, "input", kIgnore, {}, {}, &token);
    auto it = entries.begin();
    ASSERT_NE(it, entries.end());
    EXPECT_EQ((*it).message, "first");
    const auto position = input.tellg();
    token.cancel();
    ++it;
    EXPECT_EQ(it, entries.end());
    EXPECT_EQ(input.tellg(), position);
}

TEST_F(GeneratorsTest, CancelFromProgressDropsBufferedEntryAtEndOfInput) {
    auto settings = analyzer.getSettings();
    settings.logEntryStartPattern = R"(^\d{4}-)";
    ASSERT_TRUE(analyzer.setSettings(settings));
    const std::string line = "2026-02-12 10:00:00 INFO: buffered\n";
    CancellationToken batchToken;
    std::istringstream batch(line);
    auto [entries, report] = analyzer.parseAndReport(batch, "input", kIgnore, &batchToken,
        [&](double, std::string_view message) {
            if (message == "Parsing line 1") batchToken.cancel();
        });
    EXPECT_TRUE(entries.empty());
    EXPECT_EQ(report.status, ParseError::CANCELLED);

    CancellationToken streamToken;
    std::istringstream input(line);
    auto generator = analyzer.streamAnalyze(input, "input", kIgnore, {}, {}, &streamToken,
        [&](double, std::string_view message) {
            if (message == "Parsing line 1") streamToken.cancel();
        });
    EXPECT_TRUE(generator.begin() == generator.end());
    EXPECT_TRUE(streamToken.isCancelled());
}

TEST_F(GeneratorsTest, CancelFromTransformStopsBeforeYield) {
    CancellationToken token;
    std::istringstream input(kLog);
    auto generator = analyzer.streamAnalyze(input, "input", kIgnore, {},
        [&](LogEntry entry) {
            token.cancel();
            return entry;
        }, &token);
    EXPECT_TRUE(generator.begin() == generator.end());
    EXPECT_TRUE(token.isCancelled());
}

TEST_F(GeneratorsTest, GeneratorOwnsSourceAndReportsProgress) {
    std::istringstream input(kLog);
    std::string source = "a source name that is long enough to require allocation";
    const auto expected = source;
    std::vector<std::pair<double, std::string>> progress;
    auto entries = analyzer.streamAnalyze(input, source, kIgnore, {}, {}, {},
        [&](double percentage, std::string_view message) { progress.emplace_back(percentage, message); });
    source.assign(source.size(), 'x');

    size_t count = 0;
    for (const auto& entry : entries) {
        EXPECT_EQ(entry.sourceFile, expected);
        ++count;
    }
    EXPECT_EQ(count, 2u);
    ASSERT_EQ(progress.size(), 4u);
    EXPECT_EQ(progress.front(), std::make_pair(0.0, std::string("Starting")));
    EXPECT_EQ(progress[1].second, "Parsing line 1");
    EXPECT_GT(progress[1].first, 0.0);
    EXPECT_LT(progress[1].first, 100.0);
    EXPECT_EQ(progress[2], std::make_pair(100.0, std::string("Parsing line 2")));
    EXPECT_EQ(progress.back(), std::make_pair(100.0, std::string("Complete")));

    std::istringstream otherInput(kLog);
    auto other = analyzer.streamAnalyze(otherInput, std::string(120, 's'), kIgnore);
    auto it = other.begin();
    ASSERT_NE(it, other.end());
    EXPECT_EQ((*it).sourceFile, std::string(120, 's'));
}

TEST_F(GeneratorsTest, StreamAnalyzeFiltersBeforeItTransforms) {
    auto condition = filter::FilterCondition::createString(
        LogEntryField::MESSAGE, filter::FilterOperator::EQUALS, "second");
    ASSERT_TRUE(condition.has_value());
    std::istringstream input(kLog);
    std::vector<std::string> messages;
    const auto addMark = [](LogEntry entry) {
        entry.message += "!";
        return entry;
    };
    for (const auto& entry : analyzer.streamAnalyze(input, "input", kIgnore, filter::FilterExpression(*condition), addMark)) {
        messages.push_back(entry.message);
    }
    EXPECT_EQ(messages, std::vector<std::string>{"second!"});
}

struct FailingInputBuffer : std::stringbuf {
    using std::stringbuf::stringbuf;
    CancellationToken* cancelOnFailure = nullptr;

    int_type underflow() override {
        if (cancelOnFailure) cancelOnFailure->cancel();
        throw std::runtime_error("simulated read failure");
    }
};

TEST_F(GeneratorsTest, AnInvalidFilterYieldsNoEntries) {
    std::istringstream input(kLog);
    ASSERT_TRUE(analyzer.streamIn(input, "input", kIgnore));
    const auto count = [](std::generator<const LogEntry&> entries) { return std::ranges::distance(entries); };
    for (const bool negated : {false, true}) {
        // Without operands AND is true and OR is false, so both of these would match every entry.
        const filter::FilterExpression invalid(
            negated ? filter::FilterLogicalOperator::OR : filter::FilterLogicalOperator::AND, {}, negated);
        ASSERT_FALSE(invalid.validate());
        EXPECT_EQ(count(analyzer.streamFilteredEntries(invalid)), 0);
        EXPECT_EQ(count(analyzer.filter(analyzer.streamFilteredEntries(all), invalid)), 0);
        std::istringstream lines(kLog);
        EXPECT_EQ(count(analyzer.streamAnalyze(lines, "input", kIgnore, invalid)), 0);
    }
}

TEST_F(GeneratorsTest, StreamAnalyzeDistinguishesFailedReadsFromEndOfInput) {
    const auto emptyPath = writeLog("");
    for (auto action : {kIgnore, ParserErrorAction::Warn, ParserErrorAction::Throw}) {
        SCOPED_TRACE(static_cast<int>(action));
        std::ifstream unopened;
        std::ifstream missing(emptyPath + ".missing");
        std::istringstream failed(kLog);
        failed.setstate(std::ios::failbit);
        std::istream* inputs[] = {&unopened, &missing, &failed};
        for (auto* input : inputs) {
            auto entries = analyzer.streamAnalyze(*input, "broken.log", action);
            try {
                (void)entries.begin();
                ADD_FAILURE() << "Expected a read error";
            } catch (const ErrorCode::Error& error) {
                EXPECT_EQ(error, ErrorCode::Error::fileNotReadable("broken.log"));
            }
        }

        std::ifstream empty(emptyPath);
        auto entries = analyzer.streamAnalyze(empty, "empty", action);
        EXPECT_EQ(entries.begin(), entries.end());
        for (const char* ending : {"", "\n"}) {
            std::istringstream input(std::string("2026-02-12 10:00:00 INFO: last") + ending);
            auto lines = analyzer.streamAnalyze(input, "input", action);
            auto it = lines.begin();
            ASSERT_NE(it, lines.end());
            EXPECT_EQ((*it).message, "last");
            EXPECT_EQ(++it, lines.end());
        }
    }
}

TEST_F(GeneratorsTest, ReadFailureFollowsYieldedEntriesWithoutReportingCompletion) {
    for (auto action : {kIgnore, ParserErrorAction::Warn, ParserErrorAction::Throw}) {
        for (bool exceptions : {false, true}) {
            SCOPED_TRACE(testing::Message() << static_cast<int>(action) << " exceptions=" << exceptions);
            FailingInputBuffer buffer(kLog, std::ios::in);
            std::istream input(&buffer);
            if (exceptions) input.exceptions(std::ios::badbit);
            std::vector<std::string> progress;
            auto entries = analyzer.streamAnalyze(input, "broken.log", action, {}, {}, {},
                [&](double, std::string_view message) { progress.emplace_back(message); });
            std::vector<std::string> messages;
            try {
                for (const auto& entry : entries) messages.push_back(entry.message);
                ADD_FAILURE() << "Expected a read error";
            } catch (const ErrorCode::Error& error) {
                EXPECT_EQ(error, ErrorCode::Error::fileNotReadable("broken.log"));
            }
            EXPECT_EQ(messages, (std::vector<std::string>{"first", "second"}));
            EXPECT_EQ(progress, (std::vector<std::string>{"Starting", "Parsing line 1", "Parsing line 2"}));
        }
    }
}

TEST_F(GeneratorsTest, CancellationDuringFailedReadEndsIterationQuietly) {
    auto settings = analyzer.getSettings();
    settings.logEntryStartPattern = "^2026-";
    ASSERT_TRUE(analyzer.setSettings(settings));
    for (bool cancel : {false, true}) {
        CancellationToken token;
        FailingInputBuffer buffer("2026-02-12 10:00:00 INFO: buffered\n", std::ios::in);
        if (cancel) buffer.cancelOnFailure = &token;
        std::istream input(&buffer);
        auto entries = analyzer.streamAnalyze(input, "input", ParserErrorAction::Throw, {}, {}, &token);
        if (cancel) {
            EXPECT_TRUE(entries.begin() == entries.end());
            EXPECT_TRUE(token.isCancelled());
        } else {
            EXPECT_THROW((void)entries.begin(), ErrorCode::Error);
        }
    }
}

TEST_F(GeneratorsTest, CancellationDuringFailedReadKeepsTheEntriesReadSoFar) {
    for (const bool replace : {false, true}) {
        SCOPED_TRACE(replace);
        analyzer.clear();
        CancellationToken token;
        FailingInputBuffer buffer(kLog, std::ios::in);
        buffer.cancelOnFailure = &token;
        std::istream input(&buffer);
        auto* original = std::cin.rdbuf(&buffer);
        const auto report = replace ? analyzer.load("-", kIgnore, &token) : analyzer.streamIn(input, "input", kIgnore, &token);
        std::cin.rdbuf(original);
        ASSERT_TRUE(report) << report.error().toString();
        EXPECT_EQ(report->status, ParseError::CANCELLED);
        EXPECT_TRUE(report->parseErrors.empty());
        EXPECT_EQ(analyzer.getEntries().size(), 2u);
    }
}

TEST_F(GeneratorsTest, FieldWarningUsesPhysicalStartLineEvenWithMappedLineNumber) {
    LogAnalyzerSettings settings(R"(^(\d+) (\w+) (.*)$)");
    settings.addFieldMapping(LogEntryField::LINE_NUMBER, 1)
            .addFieldMapping(LogEntryField::LEVEL, 2)
            .addFieldMapping(LogEntryField::MESSAGE, 3)
            .setLogEntryStartPattern(R"(^\d+ )");
    ASSERT_TRUE(analyzer.setSettings(settings));
    std::istringstream input("789 BOGUS failed\n  detail\n");
    testing::internal::CaptureStderr();
    size_t count = 0;
    for (const auto& entry : analyzer.streamAnalyze(input, "input", ParserErrorAction::Warn)) {
        ++count;
        EXPECT_EQ(entry.sourceLineNumber, 789u);
    }
    const auto warning = testing::internal::GetCapturedStderr();
    EXPECT_EQ(count, 1u);
    EXPECT_TRUE(warning.contains("line 1 in input")) << warning;
    EXPECT_FALSE(warning.contains("line 789"));
}

TEST_F(GeneratorsTest, WarnAndIgnoreYieldEntriesWithFieldErrors) {
    for (auto action : {ParserErrorAction::Warn, kIgnore}) {
        std::istringstream input(
            "bad line\n"
            "2026-02-30 10:00:00 INFO: bad date\n"
            "2026-02-12 10:00:02 INFO: good date\n");
        std::vector<LogEntry> entries;
        testing::internal::CaptureStderr();
        for (const auto& entry : analyzer.streamAnalyze(input, "input", action)) {
            entries.push_back(entry);
        }
        const auto warnings = testing::internal::GetCapturedStderr();
        ASSERT_EQ(entries.size(), 2u);
        EXPECT_EQ(entries[0].message, "bad date");
        EXPECT_TRUE(entries[0].hasParsingErrors());
        EXPECT_EQ(entries[1].message, "good date");
        if (action == ParserErrorAction::Warn) {
            EXPECT_NE(warnings.find("line 1 in input"), std::string::npos);
            EXPECT_NE(warnings.find("line 2 in input"), std::string::npos);
        } else {
            EXPECT_TRUE(warnings.empty()) << warnings;
        }
    }
}

TEST_F(GeneratorsTest, WarnSummarizesFailuresAfterTheTenthLine) {
    std::stringstream input;
    for (int i = 0; i < 11; ++i) input << "bad line\n";
    testing::internal::CaptureStderr();
    for (const auto& entry : analyzer.streamAnalyze(input, "broken.log", ParserErrorAction::Warn)) {
        ADD_FAILURE() << entry.message;
    }
    const auto warnings = testing::internal::GetCapturedStderr();
    EXPECT_NE(warnings.find("line 10 in broken.log"), std::string::npos);
    EXPECT_EQ(warnings.find("line 11 in broken.log"), std::string::npos);
    EXPECT_NE(warnings.find("1 more parse warning"), std::string::npos);
}

TEST_F(GeneratorsTest, ThrowReportsFailureDuringReadAndAtEndOfInput) {
    for (bool multiline : {false, true}) {
        auto settings = analyzer.getSettings();
        if (multiline) settings.logEntryStartPattern = "^2026-";
        ASSERT_TRUE(analyzer.setSettings(settings));
        std::istringstream input(
            "2026-02-12 10:00:00 INFO: good\n"
            "2026-02-30 10:00:01 INFO: bad date\n");
        auto generator = analyzer.streamAnalyze(input, "throw.log", ParserErrorAction::Throw);
        auto it = generator.begin();
        ASSERT_NE(it, generator.end());
        EXPECT_EQ((*it).message, "good");
        try {
            ++it;
            ADD_FAILURE() << "Expected a parse error";
        } catch (const ErrorCode::Error& err) {
            EXPECT_EQ(err.code, Code::TimestampParsingFailed);
            EXPECT_NE(err.message.find("throw.log line 2:"), std::string::npos);
        }
    }
}

TEST_F(GeneratorsTest, QueryGeneratorsKeepTemporaryFiltersAndProjectionsUntilIteration) {
    using namespace filter;
    std::istringstream input(kLog);
    ASSERT_TRUE(analyzer.streamIn(input, "input", kIgnore));
    const auto condition = FilterCondition::createString(LogEntryField::MESSAGE, FilterOperator::EQUALS, "second");
    ASSERT_TRUE(condition);

    auto filtered = analyzer.streamFilteredEntries(FilterExpression::makeCondition(*condition));
    auto sorted = analyzer.streamSortedFilteredEntries(
        FilterExpression::makeCondition(*condition), SortBy::MESSAGE, SortOrder::DESCENDING);
    auto matches = analyzer.filter(analyzer.streamFilteredEntries(all), FilterExpression::makeCondition(*condition));
    auto projected = analyzer.project(std::move(matches), FieldProjection{{"message", "level"}});

    for (auto* entries : {&filtered, &sorted}) {
        std::vector<std::string> messages;
        for (const auto& entry : *entries) messages.push_back(entry.message);
        EXPECT_EQ(messages, std::vector<std::string>{"second"});
    }
    auto rows = nlohmann::json::array();
    for (const auto& row : projected) rows.push_back(row);
    EXPECT_EQ(rows, nlohmann::json::parse(R"([{"message":"second","level":"INFO"}])"));
}

TEST_F(GeneratorsTest, ProjectionsReadPrefixedCustomFields) {
    std::istringstream input("2026-02-12 10:00:00 INFO: login user=ann\n");
    ASSERT_TRUE(analyzer.streamIn(input, "input", kIgnore));
    auto rows = nlohmann::json::array();
    for (const auto& row : analyzer.project(analyzer.streamFilteredEntries(all),
                                            FieldProjection{{"user", "custom.user", "custom.level"}})) {
        rows.push_back(row);
    }
    EXPECT_EQ(rows, nlohmann::json::parse(R"([{"user":"ann","custom.user":"ann"}])"));
}

TEST_F(GeneratorsTest, ChangingQueryArgumentsBeforeIterationLeavesGeneratorsUnchanged) {
    using namespace filter;
    std::istringstream input(kLog);
    ASSERT_TRUE(analyzer.streamIn(input, "input", kIgnore));
    auto expression = FilterExpression::makeEmpty();
    FieldProjection fields{{"message"}};
    auto sorted = analyzer.streamSortedFilteredEntries(expression, SortBy::MESSAGE, SortOrder::DESCENDING);
    auto filtered = analyzer.filter(analyzer.streamFilteredEntries(expression), expression);
    auto projected = analyzer.project(std::move(filtered), fields);
    expression = FilterExpression::makeEmpty(true);
    fields.fieldsToInclude.clear();

    std::vector<std::string> messages;
    for (const auto& entry : sorted) messages.push_back(entry.message);
    EXPECT_EQ(messages, (std::vector<std::string>{"second", "first"}));
    auto rows = nlohmann::json::array();
    for (const auto& row : projected) rows.push_back(row);
    EXPECT_EQ(rows, nlohmann::json::parse(R"([{"message":"first"},{"message":"second"}])"));
}

TEST_F(GeneratorsTest, ProjectionYieldsObjectsAndStructuredFields) {
    LogEntry entry;
    entry.structuredData = "request_id=37";
    analyzer.replaceEntries({entry});
    for (const FieldProjection& projection : {FieldProjection{{"unknown", "HOST"}},
                                               FieldProjection{{"STRUCTURED_FIELD"}}}) {
        auto projected = analyzer.project(analyzer.streamFilteredEntries(all), projection);
        auto it = projected.begin();
        ASSERT_NE(it, projected.end());
        if (projection.fieldsToInclude.size() == 1) {
            EXPECT_EQ(*it, (nlohmann::json{{"STRUCTURED_FIELD", "request_id=37"}}));
        } else {
            EXPECT_EQ(*it, nlohmann::json::object());
        }
    }
}

TEST_F(GeneratorsTest, FilterAndProjectPreserveTheSortedMatches) {
    using namespace filter;
    LogEntry first, skipped, last;
    first.message = "alpha";
    first.customFields["user"] = "alice";
    skipped.message = "beta";
    skipped.level = LogLevel::INFO;
    last.message = "gamma";
    last.customFields["user"] = "bob";
    first.level = last.level = LogLevel::ERROR;
    analyzer.replaceEntries({first, skipped, last});

    const auto condition = FilterCondition::createString(LogEntryField::LEVEL, FilterOperator::EQUALS, "ERROR");
    ASSERT_TRUE(condition);
    const auto errors = FilterExpression::makeCondition(*condition);
    const FieldProjection fields{{"message", "user"}};
    auto sorted = analyzer.streamSortedFilteredEntries(all, SortBy::MESSAGE, SortOrder::DESCENDING);
    auto matches = analyzer.filter(std::move(sorted), errors);
    auto rows = nlohmann::json::array();
    for (const auto& row : analyzer.project(std::move(matches), fields)) rows.push_back(row);
    EXPECT_EQ(rows, nlohmann::json::parse(R"([{"message":"gamma","user":"bob"},{"message":"alpha","user":"alice"}])"));
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

TEST_F(GeneratorsTest, PatternOverloadsKeepMappingsAndSettings) {
    LogAnalyzerSettings settings(R"(^(\w+):(.*)$)");
    settings.fieldMappings = {
        {LogEntryField::LEVEL, std::optional<size_t>(1)},
        {LogEntryField::MESSAGE, std::optional<size_t>(2)}
    };
    ASSERT_TRUE(analyzer.setSettings(settings));
    analyzer.setCustomLogLevelMapping("DETAIL", LogLevel::DEBUG);
    const auto path = writeLog("DETAIL|mapped\n");
    const std::string pattern = R"(^(\w+)\|(.*)$)";

    auto checkEntry = [&] {
        const auto entries = analyzer.getEntriesSnapshot();
        ASSERT_EQ(entries.size(), 1u);
        EXPECT_EQ(entries[0].message, "mapped");
        EXPECT_EQ(entries[0].level, LogLevel::DEBUG);
    };

    ASSERT_TRUE(analyzer.loadAndReplace(path, pattern));
    checkEntry();
    ASSERT_TRUE(analyzer.load(path, pattern));
    checkEntry();
    ASSERT_TRUE(analyzer.loadAsync(path, pattern).get());
    checkEntry();
    analyzer.clear();
    ASSERT_TRUE(analyzer.append(path, pattern));
    checkEntry();

    size_t count = 0;
    auto result = analyzer.analyzeStream({path}, [&](const LogEntry& entry) {
        ++count;
        auto reader = std::async(std::launch::async, [&] { return analyzer.getSettings().lineParsePattern; });
        EXPECT_EQ(reader.get(), settings.lineParsePattern);
        EXPECT_EQ(entry.message, "mapped");
        EXPECT_EQ(entry.level, LogLevel::DEBUG);
        return true;
    }, pattern);
    ASSERT_TRUE(result);
    EXPECT_EQ(count, 1u);
    EXPECT_EQ(analyzer.getSettings().lineParsePattern, settings.lineParsePattern);

    ASSERT_TRUE(analyzer.loadAndReplace(writeLog(kLog), std::string(DEFAULT_LOG_REGEX_PATTERN_SV)));
    const auto entries = analyzer.getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries.front().message, "first");
}

class BlockingCollector : public LogLevelCountCollector {
public:
    explicit BlockingCollector(std::shared_future<void> resume) : resume_(std::move(resume)) {}

    void collect(const LogEntry&) override {
        entered.set_value();
        resume_.wait();
    }

    std::promise<void> entered;

private:
    std::shared_future<void> resume_;
};

TEST_F(GeneratorsTest, DestructionWaitsForBothAsyncLoadOverloads) {
    const auto path = writeLog("2026-02-12 10:00:00 INFO: first\n");

    for (bool withPattern : {false, true}) {
        SCOPED_TRACE(withPattern);
        auto owned = std::make_unique<LogAnalyzer>();
        std::promise<void> resume;
        auto collector = std::make_shared<BlockingCollector>(resume.get_future());
        auto entered = collector->entered.get_future();
        owned->addStatisticCollector(collector);
        auto load = withPattern ? owned->loadAsync(path, std::string(DEFAULT_LOG_REGEX_PATTERN_SV))
                                : owned->loadAsync(path, kIgnore);
        const auto started = entered.wait_for(10s);
        if (started != std::future_status::ready) resume.set_value();
        ASSERT_EQ(started, std::future_status::ready);

        std::promise<void> destroying;
        auto destroyingStarted = destroying.get_future();
        auto destructor = std::async(std::launch::async, [&, owned = std::move(owned)]() mutable {
            destroying.set_value();
            owned.reset();
        });
        destroyingStarted.wait();
        EXPECT_EQ(destructor.wait_for(100ms), std::future_status::timeout);
        resume.set_value();
        destructor.get();
        auto result = load.get();
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(result->successfulParses, 1u);
    }
}

TEST_F(GeneratorsTest, DestructionReturnsAfterALoadThatThrew) {
    const auto path = writeLog("2026-02-12 10:00:00 INFO: first\n");
    auto owned = std::make_unique<LogAnalyzer>();
    auto load = owned->loadAsync(path, kIgnore, nullptr, ProgressCallback{[](double, std::string_view) {
        throw std::runtime_error("stop");
    }});
    load.wait();
    owned.reset();
    EXPECT_THROW((void)load.get(), std::runtime_error);
}

TEST_F(GeneratorsTest, ProgressCallbackMayHoldTheLastReferenceToTheAnalyzer) {
    const auto path = writeLog("2026-02-12 10:00:00 INFO: first\n");
    auto owned = std::make_shared<LogAnalyzer>();
    std::promise<void> released;
    auto load = owned->loadAsync(path, kIgnore, nullptr, ProgressCallback{
        [owned, ready = released.get_future().share()](double, std::string_view) { ready.wait(); }});
    owned.reset();
    released.set_value();
    ASSERT_EQ(load.wait_for(10s), std::future_status::ready);
    const auto result = load.get();
    ASSERT_TRUE(result) << result.error().toString();
    EXPECT_EQ(result->successfulParses, 1u);
}

#pragma GCC diagnostic pop

TEST_F(GeneratorsTest, EmptyEntryCallbacksAreNotCalled) {
    const auto refused = analyzer.analyzeStream({writeLog(kLog)}, nullptr, kIgnore);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code, Code::InvalidArgument);

    std::istringstream input(kLog);
    const std::function<LogEntry(LogEntry)> none;
    std::string messages;
    for (const auto& entry : analyzer.transform(analyzer.streamAnalyze(input, "input", kIgnore, std::nullopt, none), none)) {
        messages += entry.message + ' ';
    }
    EXPECT_EQ(messages, "first second ");
}

TEST_F(GeneratorsTest, TransformAppliesFunctionToEachEntry) {
    std::istringstream input(kLog);
    std::vector<LogEntry> transformed;
    for (LogEntry entry : analyzer.transform(
             analyzer.streamAnalyze(input, "input", kIgnore),
             [](LogEntry e) {
                 e.message = "changed:" + e.message;
                 e.level = LogLevel::ERROR;
                 return e;
             })) {
        transformed.push_back(std::move(entry));
    }
    ASSERT_EQ(transformed.size(), 2u);
    EXPECT_EQ(transformed[0].message, "changed:first");
    EXPECT_EQ(transformed[0].level, LogLevel::ERROR);
    EXPECT_EQ(transformed[1].message, "changed:second");
    EXPECT_EQ(transformed[1].level, LogLevel::ERROR);
}

TEST_F(GeneratorsTest, EmptyProgressCallbackIsIgnored) {
    std::istringstream input("2026-01-01 10:00:00 INFO: a\n");
    const auto report = analyzer.streamIn(input, "a.log", ParserErrorAction::Warn, std::nullopt, ProgressCallback{});
    ASSERT_TRUE(report) << report.error().toString();
    EXPECT_EQ(report->successfulParses, 1u);
}

} // namespace
