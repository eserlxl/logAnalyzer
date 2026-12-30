// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "count_allocations.h"
#include "analyzer/core.h"
#include "core/log/parser.h"
#include "filter/expression.h"
#include "filter/concrete_filters.h"
#include "filter/condition.h"
#include "filter/condition_evaluation.h"
#include "filter/parser.h"
#include "filter/types.h"
#include "stats/core.h"
#include "utils/time.h"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <future>
#include <locale>
#include <chrono>
#include <atomic>
#include <thread>
#include <span>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

using namespace filter;

class LogAnalyzerTest : public ::testing::Test {
protected:
    LogAnalyzer analyzer;
};

TEST(LogAnalyzerCoreTest, DefaultFieldMappingsReplaceOtherOnes) {
    LogAnalyzer analyzer;
    auto settings = analyzer.getSettings();
    settings.clearFieldMappings().addFieldMapping("user", 4);
    analyzer.setDefaultFieldMappings(settings);
    EXPECT_EQ(settings.toJson(), analyzer.getSettings().toJson());
}

// A program that links the library can take over the locale of its user. Then the names of months are in another
// language, a comma stands before the decimals, and a Turkish locale does not pair I with i.
TEST(LogAnalyzerCoreTest, ResultsDoNotDependOnTheGlobalLocale) {
    struct ReadsNoNames : std::time_get<char> {
        iter_type do_get(iter_type at, iter_type, std::ios_base&, std::ios_base::iostate& state, std::tm*, char, char) const override {
            state |= std::ios_base::failbit;
            return at;
        }
    };
    struct WritesNoNames : std::time_put<char> {
        iter_type do_put(iter_type at, std::ios_base&, char, const std::tm*, char, char) const override { return at; }
    };
    struct Comma : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
    };
    struct NoPairs : std::ctype<char> {
        char do_tolower(char c) const override { return c; }
        char do_toupper(char c) const override { return c; }
    };
    struct Restore {
        std::locale previous = std::locale();
        ~Restore() { std::locale::global(previous); }
    } restore;
    std::locale foreign(std::locale::classic(), new ReadsNoNames);
    foreign = std::locale(foreign, new WritesNoNames);
    foreign = std::locale(foreign, new Comma);
    std::locale::global(std::locale(foreign, new NoPairs));

    using namespace std::chrono;
    const sys_time<nanoseconds> noon = sys_days(2026y / April / 12) + 12h;
    EXPECT_EQ(Utils::parse_utc("12/Apr/2026 12:00", "%d/%b/%Y %H:%M"), noon);
    EXPECT_EQ(Utils::format_utc(noon, "%d/%b/%Y"), "12/Apr/2026");

    const auto withDigit = filter::parseQuery("message regex '[[:DIGIT:]]'");
    ASSERT_TRUE(withDigit);
    EXPECT_TRUE(withDigit->validate());
    LogAnalyzerSettings byClass("^([[:DIGIT:]]+)$");
    byClass.addFieldMapping("number", 1);
    byClass.logEntryStartPattern = "^[[:DIGIT:]]";
    EXPECT_TRUE(byClass.validate().empty());
    EXPECT_EQ(Utils::parseISO8601("2026-04-12T12:00:00.5Z"), noon + 500ms);
    EXPECT_EQ(Utils::parseTimeWithFormats("12/Apr/2026:12:00:00.5 +0000", {"%d/%b/%Y:%H:%M:%S %z"}), noon + 500ms);
    EXPECT_TRUE(Utils::parseTime("IN 10s"));
    EXPECT_TRUE(Utils::parseTime("10s AGO"));

    LogAnalyzer analyzer(LogAnalyzerSettings()
                             .setLineParsePattern("info: (.*)")
                             .setLogEntryStartPattern("^info")
                             .setCaseSensitiveParsing(false)
                             .clearFieldMappings()
                             .addFieldMapping(LogEntryField::MESSAGE, 1));
    std::istringstream log("INFO: Login failed\n  retry\nINFO: done\n");
    std::vector<LogEntry> entries;
    for (const auto& entry : analyzer.streamAnalyze(log, "app.log", ParserErrorAction::Throw)) entries.push_back(entry);
    ASSERT_EQ(entries.size(), 2u);
    ASSERT_EQ(entries[0].message, "Login failed\n  retry");

    auto condition = FilterCondition::createString(LogEntryField::MESSAGE, FilterOperator::REGEX, "^LOGIN").value();
    EXPECT_EQ(evaluateCondition(condition, entries[0]), true);
    EXPECT_EQ(FilterExpression(condition).evaluate(entries[0]), true);
    ASSERT_TRUE(condition.compileRegex());
    EXPECT_EQ(FilterExpression(condition).evaluate(entries[0]), true);
    EXPECT_TRUE(RegexFilter::create("^LOGIN").value()->matches(entries[0]));
    entries[0].customFields["user"] = "Iris";
    auto userCond = FilterCondition::createCustomTyped("user", FilterOperator::REGEX, "^iRIS$", FilterValueType::STRING, false).value();
    EXPECT_EQ(FilterExpression(userCond).evaluate(entries[0]), true);
}

TEST(LogAnalyzerSortTest, StandardSortsKeepTiesAndSkipAlreadyOrderedEntries) {
    LogAnalyzer analyzer;
    const FilterExpression all;
    for (const std::string_view keys : {"aaaaaabbbbbbcccccc", "ccccccbbbbbbaaaaaa", "cabbacacbbaccabacb", "aaaaaaaaaaaaaaaaaa"}) {
        SCOPED_TRACE(keys);
        std::vector<LogEntry> entries;
        for (const char key : keys) {
            auto& entry = entries.emplace_back();
            entry.id = entries.size();
            entry.sourceFile = key;
            entry.sourceLineNumber = key - 'a' + 1;
        }
        analyzer.replaceEntries(entries);
        const auto before = allocations;
        const auto plain = analyzer.getFilteredEntries(all);
        const auto filtering = allocations - before;
        ASSERT_TRUE(plain);
        EXPECT_EQ(*plain, entries);

        for (auto order : {SortOrder::ASCENDING, SortOrder::DESCENDING}) {
            auto expected = entries;
            if (order == SortOrder::ASCENDING) std::ranges::stable_sort(expected, {}, &LogEntry::sourceFile);
            else std::ranges::stable_sort(expected, std::ranges::greater{}, &LogEntry::sourceFile);
            for (auto field : {SortBy::LINE_NUMBER, SortBy::SOURCE}) {
                SCOPED_TRACE(::testing::Message() << static_cast<int>(field) << ' ' << static_cast<int>(order));
                const auto start = allocations;
                const auto sorted = analyzer.getSortedFilteredEntries(all, field, order);
                const auto used = allocations - start;
                ASSERT_TRUE(sorted);
                EXPECT_EQ(*sorted, expected);
                if (expected == entries) EXPECT_EQ(used, filtering);
            }
        }
    }
}

TEST(LogAnalyzerSortTest, CustomNumbersSortByValueAndEqualOnesKeepTheirOrder) {
    std::vector<LogEntry> entries;
    for (const auto* value : {"18446744073709551615", "9", "-0.00", "0", "1e+2", ".005", "-2", "-12", "0100.00"}) {
        entries.emplace_back().customFields["n"] = value;
    }
    LogAnalyzer::sortByCustomField(entries, "n", SortOrder::ASCENDING);
    std::vector<std::string> values;
    for (const auto& entry : entries) values.push_back(entry.customFields.at("n"));
    EXPECT_EQ(values, (std::vector<std::string>{"-12", "-2", "-0.00", "0", ".005", "9", "1e+2", "0100.00",
                                                "18446744073709551615"}));
}

TEST(LogAnalyzerSortTest, CustomTextUsesByteOrderAndMissingFollowsEmpty) {
    std::vector<LogEntry> entries(1);
    for (const auto* value : {"", "nan", "0x10", "3ms", "inf", "-inf", "\x80", "Z", "12"}) {
        entries.emplace_back().customFields["x"] = value;
    }
    LogAnalyzer::sortByCustomField(entries, "x", SortOrder::DESCENDING);
    EXPECT_TRUE(entries.back().customFields.empty());
    std::vector<std::string> values;
    for (const auto& entry : entries) {
        if (!entry.customFields.empty()) values.push_back(entry.customFields.at("x"));
    }
    EXPECT_EQ(values, (std::vector<std::string>{"12", "\x80", "nan", "inf", "Z", "3ms", "0x10", "-inf", ""}));
}

TEST_F(LogAnalyzerTest, CustomLogLevelMappingIsAppliedDuringParsing) {
    analyzer.setCustomLogLevelMapping("VERBOSE", LogLevel::DEBUG);
    const std::string filePath = "test_custom_level_mapping.log";
    {
        std::ofstream ofs(filePath);
        ofs << "2023-01-01 10:00:00 VERBOSE: mapped message\n";
    }
    auto result = analyzer.loadAndReplace(filePath, ParserErrorAction::Warn);
    std::remove(filePath.c_str());
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    auto entries = analyzer.getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 1);
    EXPECT_EQ(entries[0].level, LogLevel::DEBUG);
}

TEST_F(LogAnalyzerTest, GetSettingsReflectsLatestSetSettingsValues) {
    LogAnalyzerSettings settings;
    settings.lineParsePattern = R"(^(\w+)\|(.*)$)";
    settings.fieldMappings.clear();
    settings.fieldMappings.emplace_back(LogEntryField::LEVEL, std::make_optional<size_t>(1));
    settings.fieldMappings.emplace_back(LogEntryField::MESSAGE, std::make_optional<size_t>(2));
    auto setResult = analyzer.setSettings(settings);
    ASSERT_TRUE(setResult.has_value()) << setResult.error().toString();
    const auto& snapshot = analyzer.getSettings();
    EXPECT_EQ(snapshot.lineParsePattern, settings.lineParsePattern);
    ASSERT_EQ(snapshot.fieldMappings.size(), settings.fieldMappings.size());
}

TEST(LogAnalyzerCoreTest, SettingsExposeStructuredPatternsInFormatOrder) {
    LogAnalyzerSettings settings("^(.*)$");
    settings.fieldMappings = {{LogEntryField::STRUCTURED_FIELD, std::make_optional<size_t>(1),
                               {" ", "(key)=(.*)", "(key):(.*)"}}};
    LogAnalyzer constructed(settings);
    LogAnalyzer updated;
    ASSERT_TRUE(updated.setSettings(settings));
    EXPECT_FALSE(settings.fieldMappings.front().compiledKvPattern);
    for (const auto* analyzer : {&constructed, &updated}) {
        const auto stored = analyzer->getSettings();
        const auto& mapping = stored.fieldMappings.at(0);
        EXPECT_EQ(mapping.formats, settings.fieldMappings.front().formats);
        ASSERT_EQ(mapping.compiledKvPatterns.size(), 2u);
        ASSERT_TRUE(mapping.compiledKvPattern);
        EXPECT_EQ(mapping.compiledKvPattern, mapping.compiledKvPatterns.front());
        EXPECT_TRUE(std::regex_match("key=abc", *mapping.compiledKvPattern));
        EXPECT_TRUE(std::regex_match("key:abc", *mapping.compiledKvPatterns.back()));
    }

    auto edited = constructed.getSettings();
    edited.fieldMappings.front().formats.clear();
    ASSERT_TRUE(updated.setSettings(edited));
    const auto cleared = updated.getSettings().fieldMappings.at(0);
    EXPECT_EQ(cleared.compiledKvPattern, edited.fieldMappings.front().compiledKvPattern);
    EXPECT_EQ(cleared.compiledKvPatterns, std::vector{cleared.compiledKvPattern});

    const LogAnalyzerSettings defaults;
    ASSERT_TRUE(updated.setSettings(defaults));
    const auto plain = updated.getSettings();
    EXPECT_EQ(plain.toJson(), defaults.toJson());
    for (const auto& mapping : plain.fieldMappings) {
        EXPECT_FALSE(mapping.compiledKvPattern);
        EXPECT_TRUE(mapping.compiledKvPatterns.empty());
    }
}

TEST_F(LogAnalyzerTest, EditedFormatsReplaceTheStoredPatternsOnlyOnSuccess) {
    LogAnalyzerSettings settings("^(.*)$");
    settings.addFieldMapping(LogEntryField::STRUCTURED_FIELD, 1);
    const auto original = std::make_shared<const std::regex>("(key)=(.*)");
    settings.fieldMappings.front().compiledKvPattern = original;
    ASSERT_TRUE(analyzer.setSettings(settings));
    auto edited = analyzer.getSettings();
    auto& field = edited.fieldMappings.at(0);
    EXPECT_EQ(field.compiledKvPattern, original);
    EXPECT_TRUE(field.compiledKvPatterns.empty());
    field.formats = {"(key)=(.)"};
    ASSERT_TRUE(analyzer.setSettings(edited));

    const auto stored = analyzer.getSettings().fieldMappings.at(0);
    ASSERT_TRUE(stored.compiledKvPattern);
    EXPECT_EQ(stored.compiledKvPatterns, std::vector{stored.compiledKvPattern});
    std::cmatch match;
    ASSERT_TRUE(std::regex_search("key=abc", match, *stored.compiledKvPattern));
    EXPECT_EQ(match[2].str(), "a");
    EXPECT_EQ(field.compiledKvPattern, original);

    const auto* parser = analyzer.getCurrentParser();
    field.formats = {"(key)=(.*)", "["};
    const auto failed = analyzer.setSettings(edited);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error().code, Code::InvalidRegex);
    EXPECT_EQ(analyzer.getCurrentParser(), parser);
    const auto kept = analyzer.getSettings().fieldMappings.at(0);
    EXPECT_EQ(kept.formats, stored.formats);
    EXPECT_EQ(kept.compiledKvPattern, stored.compiledKvPattern);
    EXPECT_EQ(kept.compiledKvPatterns, stored.compiledKvPatterns);
    const auto entry = analyzer.getCurrentParser()->parseLine("key=abc", 1, "input");
    ASSERT_TRUE(entry);
    EXPECT_EQ(entry->customFields.at("key"), "a");
}

TEST_F(LogAnalyzerTest, SetCustomLogLevelMappingDoesNotThrowAfterRejectedSettings) {
    LogAnalyzerSettings invalidSettings;
    invalidSettings.lineParsePattern = "[";
    auto setResult = analyzer.setSettings(invalidSettings);
    ASSERT_FALSE(setResult.has_value());
    EXPECT_NO_THROW({ analyzer.setCustomLogLevelMapping("VERBOSE", LogLevel::DEBUG); });
}

TEST_F(LogAnalyzerTest, DefaultLogLevelMapping) {
    const std::string filePath = "test_default_level_mapping.log";
    {
        std::ofstream ofs(filePath);
        ofs << "2023-01-01 10:00:00 DEBUG: debug line\n"
            << "2023-01-01 10:00:01 INFO: info line\n"
            << "2023-01-01 10:00:02 WARNING: warning line\n"
            << "2023-01-01 10:00:03 ERROR: error line\n";
    }
    auto result = analyzer.loadAndReplace(filePath, ParserErrorAction::Warn);
    std::remove(filePath.c_str());
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    auto entries = analyzer.getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 4);
    EXPECT_EQ(entries[0].level, LogLevel::DEBUG);
    EXPECT_EQ(entries[1].level, LogLevel::INFO);
    EXPECT_EQ(entries[2].level, LogLevel::WARNING);
    EXPECT_EQ(entries[3].level, LogLevel::ERROR);
}

TEST_F(LogAnalyzerTest, PublicApiInvalidInputsReturnErrorsWithoutThrowing) {
    ErrorCode::Result<AnalysisReport> loadReplaceResult;
    EXPECT_NO_THROW({ loadReplaceResult = analyzer.loadAndReplace("missing.log", ParserErrorAction::Warn); });
    ASSERT_FALSE(loadReplaceResult.has_value());
    EXPECT_EQ(loadReplaceResult.error().code, Code::FileNotFound);

    ErrorCode::Result<AnalysisReport> appendResult;
    EXPECT_NO_THROW({ appendResult = analyzer.append("missing.log", ParserErrorAction::Warn); });
    ASSERT_FALSE(appendResult.has_value());
    EXPECT_EQ(appendResult.error().code, Code::FileNotFound);

    ErrorCode::Result<void> streamResult;
    EXPECT_NO_THROW({ streamResult = analyzer.analyzeStream({"missing.log"}, [](const LogEntry&) { return true; }, ParserErrorAction::Warn); });
    ASSERT_FALSE(streamResult.has_value());
    EXPECT_EQ(streamResult.error().code, Code::FileNotFound);
}

TEST_F(LogAnalyzerTest, CancellationStatusTakesPrecedenceOverParseErrors) {
    const std::string filePath = "test_cancel_precedence.log";
    {
        std::ofstream ofs(filePath);
        ofs << "malformed line without expected format\n";
        ofs << "2023-01-01 10:00:00 INFO: should-not-be-fully-processed\n";
    }
    CancellationToken token;
    bool cancelIssued = false;
    auto result = analyzer.loadAndReplace(filePath, ParserErrorAction::Throw, &token, ProgressCallback([&](double progress, std::string_view) {
            if (!cancelIssued && progress > 0.0) { token.cancel(); cancelIssued = true; }
        }));
    std::remove(filePath.c_str());
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    EXPECT_EQ(result->status, ParseError::CANCELLED);
    EXPECT_TRUE(cancelIssued);
}

TEST_F(LogAnalyzerTest, FailedSetSettingsKeepsTheParser) {
    LogAnalyzerSettings settings;
    settings.lineParsePattern = "[";
    auto result = analyzer.setSettings(settings);
    ASSERT_FALSE(result.has_value());
    const std::string filePath = "test_set_settings_rollback.log";
    std::ofstream ofs(filePath);
    ofs << "2023-01-01 10:00:00 INFO: still-usable\n";
    ofs.close();
    auto loadResult = analyzer.loadAndReplace(filePath, ParserErrorAction::Warn);
    std::remove(filePath.c_str());
    ASSERT_TRUE(loadResult.has_value()) << loadResult.error().toString();
    EXPECT_EQ(loadResult->successfulParses, 1);
}

TEST_F(LogAnalyzerTest, DeprecatedLoadAndReplacePatternUsesProvidedPattern) {
    auto settings = analyzer.getSettings();
    settings.fieldMappings = {
        {LogEntryField::LEVEL, std::optional<size_t>(1)},
        {LogEntryField::MESSAGE, std::optional<size_t>(2)}
    };
    settings.recognizeFormats = true;
    ASSERT_TRUE(analyzer.setSettings(settings));
    const std::string filePath = "test_deprecated_load_replace_pattern.log";
    {
        std::ofstream ofs(filePath);
        ofs << "INFO|message-a\nERROR|message-b\n";
    }
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
    const auto loadWith = [&](const std::string& pattern) { return analyzer.loadAndReplace(filePath, pattern); };
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    auto result = loadWith(R"(^(\w+)\|(.*)$)");
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    EXPECT_EQ(result->successfulParses, 2);
    const auto entries = analyzer.getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].message, "message-a");
    EXPECT_EQ(entries[1].message, "message-b");

    {
        std::ofstream ofs(filePath);
        ofs << "2026-01-01 10:00:00 ERROR: built-in format\n[ERROR] another layout\n";
    }
    // The built-in pattern brings its own field mappings. A pattern in the call always runs alone.
    result = loadWith(std::string(DEFAULT_LOG_REGEX_PATTERN_SV));
    std::remove(filePath.c_str());
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    const auto builtIn = analyzer.getEntriesSnapshot();
    ASSERT_EQ(builtIn.size(), 1u);
    EXPECT_EQ(builtIn[0].level, LogLevel::ERROR);
    EXPECT_EQ(builtIn[0].message, "built-in format");
}

TEST_F(LogAnalyzerTest, GetFilteredEntriesInvalidRegex) {
    auto condition = FilterCondition::createTyped(LogEntryField::MESSAGE, FilterOperator::REGEX, "[", FilterValueType::REGEX);
    ASSERT_TRUE(condition.has_value());
    FilterExpression expression(*condition);
    auto result = analyzer.getFilteredEntries(expression);
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidRegex);
}

TEST_F(LogAnalyzerTest, LoadAndReplaceResetsStatisticsToCurrentDataset) {
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    const std::string firstFile = "test_load_replace_stats_first.log";
    {
        std::ofstream ofs(firstFile);
        ofs << "2023-01-01 10:00:00 INFO: First 1\n2023-01-01 10:01:00 INFO: First 2\n";
    }
    (void)analyzer.loadAndReplace(firstFile, ParserErrorAction::Warn);
    std::remove(firstFile.c_str());
    const std::string secondFile = "test_load_replace_stats_second.log";
    {
        std::ofstream ofs(secondFile);
        ofs << "2023-01-01 11:00:00 ERROR: Second 1\n";
    }
    (void)analyzer.loadAndReplace(secondFile, ParserErrorAction::Warn);
    std::remove(secondFile.c_str());
    const auto reports = analyzer.getAllStatisticReports();
    ASSERT_TRUE(reports.contains("log_level_count"));
    EXPECT_EQ(reports.at("log_level_count")["total_entries"], 1);
}

TEST_F(LogAnalyzerTest, ClearResetsStatisticsAndFreesMemory) {
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    const std::string filePath = "test_clear_stats.log";
    {
        std::ofstream ofs(filePath);
        ofs << "2023-01-01 10:00:00 INFO: Entry 1\n";
    }
    (void)analyzer.loadAndReplace(filePath, ParserErrorAction::Warn);
    std::remove(filePath.c_str());
    analyzer.clear();
    EXPECT_EQ(analyzer.getAllStatisticReports().at("log_level_count")["total_entries"], 0);
    EXPECT_EQ(analyzer.getEntries().capacity(), 0u);
}

TEST_F(LogAnalyzerTest, StatisticCollectorLifecycleApisWork) {
    auto collector = std::make_shared<LogLevelCountCollector>();
    analyzer.addStatisticCollector(collector);
    analyzer.processEntriesForStatistics(std::span<const LogEntry>({{1, "a.log", 1, std::chrono::system_clock::now(), LogLevel::INFO, "one"}}));
    ASSERT_TRUE(analyzer.getAllStatisticReports().contains("log_level_count"));
    analyzer.removeStatisticCollector(collector);
    EXPECT_TRUE(analyzer.getAllStatisticReports().empty());
}

TEST_F(LogAnalyzerTest, InvalidStatisticConfigDoesNotThrowOnSetSettings) {
    LogAnalyzerSettings settings;
    settings.statisticConfigs = {{StatisticType::FIELD_VALUE_COUNT, {}}};
    ErrorCode::Result<void> result;
    EXPECT_NO_THROW({ result = analyzer.setSettings(settings); });
    ASSERT_TRUE(result.has_value()) << result.error().toString();
    EXPECT_TRUE(analyzer.getAllStatisticReports().empty());
}

TEST_F(LogAnalyzerTest, NonPositiveTopNDefaultsForTopMessagesCollector) {
    LogAnalyzerSettings settings;
    settings.statisticConfigs = {{StatisticType::TOP_MESSAGES, {{"top_n", "0"}}}};
    auto setResult = analyzer.setSettings(settings);
    ASSERT_TRUE(setResult.has_value()) << setResult.error().toString();
    const auto reports = analyzer.getAllStatisticReports();
    ASSERT_TRUE(reports.contains("top_messages"));
    EXPECT_EQ(reports.at("top_messages").at("top_n"), 10);
}

TEST_F(LogAnalyzerTest, LoadAndReplaceSupportsMultilineEntries) {
    LogAnalyzerSettings settings;
    settings.lineParsePattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) (\w+): ([\s\S]*)$)";
    settings.logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2} \w+:)";
    settings.fieldMappings = { 
        FieldMapping(LogEntryField::TIMESTAMP, std::optional<size_t>(1), std::vector<std::string>{"%Y-%m-%d %H:%M:%S"}), 
        FieldMapping(LogEntryField::LEVEL, std::optional<size_t>(2)), 
        FieldMapping(LogEntryField::MESSAGE, std::optional<size_t>(3)) 
    };
    ASSERT_TRUE(analyzer.setSettings(settings));
    const std::string filePath = "test_multiline_load.log";
    std::ofstream ofs(filePath);
    ofs << "2023-01-01 10:00:00 INFO: Entry one line 1\n  Entry one line 2\n";
    ofs.close();
    const auto report = analyzer.loadAndReplace(filePath, ParserErrorAction::Warn);
    std::remove(filePath.c_str());
    ASSERT_TRUE(report);
    EXPECT_EQ(report->status, ParseError::SUCCESS);
    ASSERT_EQ(analyzer.getEntries().size(), 1);
    EXPECT_EQ(analyzer.getEntries()[0].message, "Entry one line 1\n  Entry one line 2");
}

TEST_F(LogAnalyzerTest, SnapshotAccessorsReturnIndependentCopies) {
    const std::string filePath = "test_snapshot_access.log";
    std::ofstream ofs(filePath);
    ofs << "2023-01-01 10:00:00 INFO: first\n";
    ofs.close();
    ASSERT_TRUE(analyzer.loadAndReplace(filePath, ParserErrorAction::Warn));
    const auto entries = analyzer.getEntriesSnapshot();
    const auto report = analyzer.getLastReportSnapshot();
    std::ofstream ofs2(filePath, std::ios::trunc);
    ofs2 << "2023-01-01 10:00:01 INFO: second\n2023-01-01 10:00:02 INFO: third\n";
    ofs2.close();
    ASSERT_TRUE(analyzer.loadAndReplace(filePath, ParserErrorAction::Warn));
    std::remove(filePath.c_str());
    ASSERT_EQ(entries.size(), 1);
    EXPECT_EQ(entries[0].message, "first");
    EXPECT_EQ(report.linesProcessed, 1);
    EXPECT_EQ(analyzer.getEntriesSnapshot().size(), 2);
    EXPECT_EQ(analyzer.getLastReportSnapshot().linesProcessed, 2);
}

TEST_F(LogAnalyzerTest, GetEntriesReferenceShowsCurrentEntries) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    auto filePath = (std::filesystem::temp_directory_path() / "loganalyzer_entries_XXXXXX").string();
    const int fd = ::mkstemp(filePath.data());
    ASSERT_GE(fd, 0);
    ::close(fd);
    std::ofstream ofs(filePath);
    ofs << "2023-01-01 10:00:00 INFO: one\n";
    ofs.close();
    const auto first = analyzer.loadAndReplace(filePath, ParserErrorAction::Throw);
    EXPECT_TRUE(first) << first.error().toString();
    const auto& entries = analyzer.getEntries();
    EXPECT_EQ(entries.size(), 1u);

    std::ofstream ofs2(filePath, std::ios::trunc);
    ofs2 << "2023-01-01 10:00:01 INFO: two\n"
         << "2023-01-01 10:00:02 INFO: three\n";
    ofs2.close();
    const auto second = analyzer.loadAndReplace(filePath, ParserErrorAction::Throw);
    std::remove(filePath.c_str());

    ASSERT_TRUE(second) << second.error().toString();
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].message, "two");
    EXPECT_EQ(entries[1].message, "three");
}

TEST_F(LogAnalyzerTest, ConcurrentSnapshotAccessDuringLoad) {
    const std::string filePath = "test_concurrent_snapshot.log";
    std::ofstream ofs(filePath);
    for (int i = 0; i < 100; ++i) ofs << "2023-01-01 10:00:00 INFO: message\n";
    ofs.close();
    std::atomic<int> snapshots = 0;
    std::atomic<bool> waited = false;
    std::atomic<bool> readerSeen = false;
    // The load waits for the first snapshot, else it can end before one is taken.
    const ProgressCallback waitForReader = [&](double, std::string_view) {
        if (waited.exchange(true)) return;
        for (int i = 0; i < 30000 && snapshots == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        readerSeen = snapshots > 0;
    };
    auto futureLoad = std::async(std::launch::async, [&]() {
        return analyzer.loadAndReplace(filePath, ParserErrorAction::Warn, std::nullopt, waitForReader);
    });
    while (futureLoad.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
        const auto entries = analyzer.getEntriesSnapshot();
        EXPECT_TRUE(entries.empty() || entries.size() == 100) << entries.size();
        ++snapshots;
    }
    EXPECT_TRUE(futureLoad.get());
    std::remove(filePath.c_str());
    EXPECT_TRUE(readerSeen);
    EXPECT_GT(snapshots, 0);
    EXPECT_EQ(analyzer.getEntriesSnapshot().size(), 100);
}

TEST(LogAnalyzerCtorTest, InvalidStatisticConfigDoesNotThrowInConstructor) {
    LogAnalyzerSettings settings;
    settings.statisticConfigs = {{StatisticType::TOP_N_FIELD_VALUES, {{"top_n", "5"}}}};
    std::unique_ptr<LogAnalyzer> localAnalyzer;
    EXPECT_NO_THROW({ localAnalyzer = std::make_unique<LogAnalyzer>(settings); });
    ASSERT_NE(localAnalyzer, nullptr);
    EXPECT_TRUE(localAnalyzer->getAllStatisticReports().empty());
}

TEST(LogAnalyzerCtorTest, InvalidRegexSettingsFallsBackInConstructor) {
    LogAnalyzerSettings settings;
    settings.lineParsePattern = "[";
    std::unique_ptr<LogAnalyzer> localAnalyzer;
    EXPECT_NO_THROW({ localAnalyzer = std::make_unique<LogAnalyzer>(settings); });
    ASSERT_NE(localAnalyzer, nullptr);
    std::istringstream input("2026-01-01 10:00:00 INFO: built-in format\n");
    ASSERT_TRUE(localAnalyzer->streamIn(input, "app.log", ParserErrorAction::Ignore));
    const auto entries = localAnalyzer->getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].message, "built-in format");
}

TEST_F(LogAnalyzerTest, ParseErrorsRecordOwnLineNumbersAndPreviewLimitAndCrlfBom) {
    std::stringstream ss;
    ss << "\xEF\xBB\xBF"
       << "2023-10-27 10:00:00 INFO: first\r\n"
       << std::string(300, 'X') << "\r\n"
       << "2023-10-27 10:00:01 ERROR: second\r\n"
       << "trailing garbage\r\n";

    auto res = analyzer.streamIn(ss, "crlf_bom.log", ParserErrorAction::Ignore);
    ASSERT_TRUE(res.has_value()) << res.error().toString();
    EXPECT_EQ(res->status, ParseError::PARTIAL_FAILURE);
    EXPECT_EQ(res->successfulParses, 2u);
    ASSERT_EQ(res->parseErrors.size(), 2u);
    EXPECT_EQ(res->parseErrors[0].lineNumber, 2u);
    EXPECT_LE(res->parseErrors[0].message.size(), 260u);
    EXPECT_EQ(res->parseErrors[1].lineNumber, 4u);

    auto entries = analyzer.getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].message, "first");
    EXPECT_EQ(entries[1].message, "second");
}

TEST_F(LogAnalyzerTest, VisitFileKeepsOnlyTheFirstRejectionWhileLoadsKeepEveryError) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    auto settings = analyzer.getSettings();
    settings.logEntryStartPattern = R"(^\d{4}-)";
    ASSERT_TRUE(analyzer.setSettings(settings));
    const std::string input =
        "2026-01-01 10:00:00 BOGUS: unknown level\n"
        "  details\n"
        "2026-bad line\n"
        "2026-01-01 10:00:01 INFO: kept\n"
        "2026-another bad line\n"
        "2026-01-01 10:00:02 INVALID: last\n";
    auto path = (std::filesystem::temp_directory_path() / "loganalyzer_errors_XXXXXX").string();
    const int fd = ::mkstemp(path.data());
    ASSERT_GE(fd, 0);
    ::close(fd);
    std::ofstream(path) << input;

    for (const auto action : {ParserErrorAction::Ignore, ParserErrorAction::Throw}) {
        const bool strict = action == ParserErrorAction::Throw;
        SCOPED_TRACE(strict ? "Throw" : "Ignore");
        const auto rejected = strict ? std::vector<size_t>{1, 3, 5, 6} : std::vector<size_t>{3, 5};
        std::vector<LogEntry> visited;
        const auto visit = analyzer.visitFile(path, action, [&](LogEntry&& entry) {
            visited.push_back(std::move(entry));
        });
        ASSERT_TRUE(visit);
        EXPECT_EQ(visit->status, ParseError::PARTIAL_FAILURE);
        EXPECT_EQ(visit->linesProcessed, 6u);
        EXPECT_EQ(visit->successfulParses, strict ? 1u : 3u);
        EXPECT_EQ(visit->parseErrors.size(), 1u);
        ASSERT_FALSE(visit->parseErrors.empty());
        const auto& first = visit->parseErrors.front();
        EXPECT_EQ(first.lineNumber, rejected.front());
        EXPECT_TRUE(first.message.contains(strict ? "BOGUS" : "2026-bad line"));
        ASSERT_TRUE(first.originalError);
        EXPECT_EQ(first.originalError->code, Code::MalformedLogEntry);

        std::istringstream stream(input);
        const auto [entries, parsed] = analyzer.parseAndReport(stream, path, action);
        EXPECT_EQ(visited, entries);
        const auto loaded = analyzer.load(path, action);
        const auto appended = analyzer.append(path, action);
        ASSERT_TRUE(loaded);
        ASSERT_TRUE(appended);
        for (const auto& report : {parsed, *loaded, *appended, analyzer.getLastReportSnapshot()}) {
            EXPECT_EQ(report.status, ParseError::PARTIAL_FAILURE);
            EXPECT_EQ(report.linesProcessed, visit->linesProcessed);
            EXPECT_EQ(report.successfulParses, visit->successfulParses);
            ASSERT_EQ(report.parseErrors.size(), rejected.size());
            for (size_t i = 0; i < rejected.size(); ++i) {
                EXPECT_EQ(report.parseErrors[i].lineNumber, rejected[i]);
            }
            EXPECT_EQ(report.parseErrors.front().message, first.message);
            EXPECT_EQ(report.parseErrors.front().originalError, first.originalError);
        }
    }
    std::filesystem::remove(path);
}

TEST_F(LogAnalyzerTest, TakeEntriesMovesEntriesOutAndResetsStatistics) {
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    std::stringstream ss;
    ss << "2023-10-27 10:00:00 INFO: first\n"
       << "2023-10-27 10:00:01 ERROR: second\n";
    auto res = analyzer.streamIn(ss, "take_entries.log", ParserErrorAction::Throw);
    ASSERT_TRUE(res.has_value()) << res.error().toString();
    ASSERT_EQ(analyzer.getAllStatisticReports().at("log_level_count")["total_entries"], 2);
    ASSERT_EQ(analyzer.getLastReportSnapshot().linesProcessed, 2u);

    auto taken = analyzer.takeEntries();
    ASSERT_EQ(taken.size(), 2u);
    EXPECT_EQ(taken[0].message, "first");
    EXPECT_EQ(taken[1].message, "second");
    EXPECT_TRUE(analyzer.getEntriesSnapshot().empty());
    EXPECT_EQ(analyzer.getAllStatisticReports().at("log_level_count")["total_entries"], 0);
    const auto report = analyzer.getLastReportSnapshot();
    EXPECT_EQ(report.linesProcessed, 0u);
    EXPECT_EQ(report.successfulParses, 0u);
}

TEST_F(LogAnalyzerTest, SetSettingsKeepsLoadedEntriesAndStartsNewCollectorsEmpty) {
    std::istringstream input(
        "2023-10-27 10:00:00 INFO: first\n"
        "2023-10-27 10:00:01 ERROR: second\n");
    ASSERT_TRUE(analyzer.streamIn(input, "seed.log", ParserErrorAction::Throw));
    ASSERT_EQ(analyzer.getEntriesSnapshot().size(), 2u);

    auto settings = analyzer.getSettings();
    settings.statisticConfigs = {{StatisticType::LOG_LEVEL_COUNT, {}}};
    ASSERT_TRUE(analyzer.setSettings(settings));

    const auto entries = analyzer.getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].message, "first");
    EXPECT_EQ(entries[1].message, "second");
    const auto reports = analyzer.getAllStatisticReports();
    ASSERT_TRUE(reports.contains("log_level_count"));
    EXPECT_EQ(reports.at("log_level_count").at("total_entries"), 0);
}

TEST_F(LogAnalyzerTest, TakeEntriesKeepsEntriesWhenACollectorThrows) {
    struct ThrowingCollector : LogLevelCountCollector {
        void reset() override { throw std::runtime_error("reset"); }
    };
    std::stringstream ss("2023-10-27 10:00:00 INFO: only copy\n");
    ASSERT_TRUE(analyzer.streamIn(ss, "app.log", ParserErrorAction::Throw));
    analyzer.addStatisticCollector(std::make_shared<ThrowingCollector>());

    EXPECT_THROW(analyzer.takeEntries(), std::runtime_error);
    EXPECT_EQ(analyzer.getEntriesSnapshot().size(), 1u);
}
