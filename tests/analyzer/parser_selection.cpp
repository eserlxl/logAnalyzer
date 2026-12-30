// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "core/log/json_parser.h"
#include "core/log/json_parser_factory.h"
#include "core/log/regex_parser_factory.h"
#include "filter/expression.h"
#include "stats/core.h"
#include <gtest/gtest.h>
#include <barrier>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <utility>

namespace {

constexpr auto kIgnore = ParserErrorAction::Ignore;
constexpr auto kJsonLine = R"({"timestamp":"2026-02-12T10:00:00Z","level":"INFO","message":"json entry"})";

// Runs before main() and, with the static library, before the global objects of the library.
const bool registeredEarly = LogAnalyzer::registerParserFactory("early", std::make_shared<JsonLogParserFactory>()).has_value();

class ParserSelectionTest : public ::testing::Test {
protected:
    LogAnalyzer analyzer;

    void SetUp() override {
        ::setenv("TZ", "UTC", 1);
        ::tzset();
        std::string path = (std::filesystem::temp_directory_path() / "loganalyzer_parser_XXXXXX").string();
        ASSERT_NE(::mkdtemp(path.data()), nullptr);
        dir = path;
    }

    void TearDown() override {
        if (!dir.empty()) {
            std::filesystem::remove_all(dir);
        }
    }

    std::string writeLog(std::string_view text) const {
        auto path = (dir / "input.log").string();
        std::ofstream(path) << text;
        return path;
    }

    std::string writeJsonLog() const { return writeLog(std::string(kJsonLine) + '\n'); }

private:
    std::filesystem::path dir;
};

TEST_F(ParserSelectionTest, FactoryCanBeRegisteredBeforeMain) {
    ASSERT_TRUE(registeredEarly);
    EXPECT_TRUE(analyzer.selectParser("early"));
}

TEST_F(ParserSelectionTest, LoadingLeavesOutTheEntryThatWaitsInTheParser) {
    auto settings = analyzer.getSettings();
    settings.logEntryStartPattern = R"(^\d{4}-)";
    ASSERT_TRUE(analyzer.setSettings(settings));
    auto* parser = analyzer.getCurrentParser();
    ASSERT_FALSE(parser->processLine("2026-01-01 10:00:00 LIVE: live", 7, "live"));

    testing::internal::CaptureStderr();
    const auto report = analyzer.load(writeLog(" more\n2026-01-01 10:00:01 INFO: file\n"), kIgnore);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
    ASSERT_TRUE(report);
    EXPECT_EQ(report->successfulParses, 1u);
    const auto entries = analyzer.getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].message, "file");
    const auto waiting = parser->flushRemaining();
    ASSERT_EQ(waiting.size(), 1u);
    EXPECT_EQ(waiting[0].value().message, "live");
}

TEST_F(ParserSelectionTest, IdentifierSnapshotSurvivesConcurrentParserSelections) {
    EXPECT_TRUE(analyzer.getSelectedParserIdentifier().empty());
    auto factory = std::make_shared<JsonLogParserFactory>();
    ASSERT_TRUE(LogAnalyzer::registerParserFactory("json-a", factory));
    ASSERT_TRUE(LogAnalyzer::registerParserFactory("json-b", factory));
    ASSERT_TRUE(analyzer.selectParser("json-a"));
    const auto first = analyzer.getSelectedParserIdentifier();

    std::barrier start(2);
    std::jthread writer([&] {
        start.arrive_and_wait();
        for (int i = 0; i < 500; ++i) {
            ASSERT_TRUE(analyzer.selectParser(i % 2 ? "json-b" : "json-a"));
        }
    });
    start.arrive_and_wait();
    for (int i = 0; i < 500; ++i) {
        const auto id = analyzer.getSelectedParserIdentifier();
        EXPECT_TRUE(id == "json-a" || id == "json-b");
    }
    writer.join();
    EXPECT_EQ(first, "json-a");
    EXPECT_EQ(analyzer.getSelectedParserIdentifier(), "json-b");
}

TEST_F(ParserSelectionTest, JsonFactorySurvivesSettingsAndLevelChanges) {
    auto factory = std::make_shared<JsonLogParserFactory>();
    ASSERT_TRUE(LogAnalyzer::registerParserFactory(factory->getFormatIdentifier(), factory));
    ASSERT_TRUE(analyzer.selectParser("json"));
    const auto path = writeJsonLog();

    auto checkLoad = [&](LogLevel level) {
        auto report = analyzer.load(path, kIgnore);
        ASSERT_TRUE(report) << report.error().toString();
        EXPECT_EQ(report->status, ParseError::SUCCESS);
        const auto entries = analyzer.getEntriesSnapshot();
        ASSERT_EQ(entries.size(), 1u);
        EXPECT_EQ(entries[0].message, "json entry");
        EXPECT_EQ(entries[0].level, level);
        EXPECT_EQ(analyzer.getSelectedParserIdentifier(), "json");
    };

    checkLoad(LogLevel::INFO);
    auto settings = analyzer.getSettings();
    settings.lineParsePattern = R"(^(pattern-only)$)";
    settings.customLogLevelMappings["INFO"] = LogLevel::WARNING;
    ASSERT_TRUE(analyzer.setSettings(settings));
    checkLoad(LogLevel::WARNING);
    analyzer.setCustomLogLevelMapping("info", LogLevel::DEBUG);
    checkLoad(LogLevel::DEBUG);
    EXPECT_EQ(analyzer.getSettings().customLogLevelMappings.at("INFO"), LogLevel::DEBUG);
}

TEST_F(ParserSelectionTest, JsonStreamSkipsEmptyAndBlankLines) {
    auto factory = std::make_shared<JsonLogParserFactory>();
    ASSERT_TRUE(LogAnalyzer::registerParserFactory(factory->getFormatIdentifier(), factory));
    ASSERT_TRUE(analyzer.selectParser("json"));
    const auto path = writeJsonLog();
    std::ofstream(path, std::ios::app) << "\n \t\r\n" << kJsonLine << '\n';
    std::ifstream input(path);
    auto report = analyzer.streamIn(input, path, ParserErrorAction::Throw);
    ASSERT_TRUE(report) << report.error().toString();
    EXPECT_EQ(report->status, ParseError::SUCCESS);
    EXPECT_TRUE(report->parseErrors.empty());
    EXPECT_EQ(report->linesProcessed, 4u);
    EXPECT_EQ(report->successfulParses, 2u);
    const auto entries = analyzer.getEntriesSnapshot();
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].sourceLineNumber, 1u);
    EXPECT_EQ(entries[1].sourceLineNumber, 4u);
}

class NullParserFactory : public ILogParserFactory {
public:
    std::unique_ptr<ILogParser> createParser(const LogAnalyzerSettings&) override { return nullptr; }
    std::string_view getFormatIdentifier() const override { return "null"; }
};

TEST_F(ParserSelectionTest, NullFactoryLeavesParserIdentifierAndSettingsIntact) {
    auto factory = std::make_shared<JsonLogParserFactory>();
    ASSERT_TRUE(LogAnalyzer::registerParserFactory("rollback-json", factory));
    ASSERT_TRUE(analyzer.selectParser("rollback-json"));
    auto* parser = analyzer.getCurrentParser();

    auto nullFactory = std::make_shared<NullParserFactory>();
    ASSERT_TRUE(LogAnalyzer::registerParserFactory("null", nullFactory));
    EXPECT_FALSE(analyzer.selectParser("null"));
    EXPECT_EQ(analyzer.getSelectedParserIdentifier(), "rollback-json");
    EXPECT_EQ(analyzer.getCurrentParser(), parser);

    ASSERT_TRUE(LogAnalyzer::registerParserFactory("ROLLBACK-JSON", nullFactory));
    const auto oldSettings = analyzer.getSettings();
    auto changed = oldSettings;
    changed.lineParsePattern = R"(^(changed)$)";
    EXPECT_FALSE(analyzer.setSettings(changed));
    analyzer.setCustomLogLevelMapping("CUSTOM", LogLevel::DEBUG);
    EXPECT_EQ(analyzer.getSelectedParserIdentifier(), "rollback-json");
    EXPECT_EQ(analyzer.getCurrentParser(), parser);
    EXPECT_EQ(analyzer.getSettings().lineParsePattern, oldSettings.lineParsePattern);
    EXPECT_EQ(analyzer.getSettings().customLogLevelMappings, oldSettings.customLogLevelMappings);

    auto loaded = analyzer.load(writeJsonLog(), kIgnore);
    ASSERT_TRUE(loaded) << loaded.error().toString();
    EXPECT_EQ(loaded->successfulParses, 1u);
}

// A program's own parser that takes each line as a message and fails on some of them.
struct FailingParser : JsonLogParser {
    FailingParser() : JsonLogParser({}, kIgnore) {}
    std::unique_ptr<ILogParser> clone() const override { return std::make_unique<FailingParser>(); }
    std::optional<ErrorCode::Result<LogEntry>> processLine(std::string_view line, size_t, const std::string&) override {
        if (line == "broken") throw std::runtime_error("parser failed");
        if (line == "memory") throw std::bad_alloc();
        if (line == "held") { held_.emplace_back(LogEntry{}); return std::nullopt; }
        LogEntry entry;
        entry.message = line;
        return entry;
    }
    std::vector<ErrorCode::Result<LogEntry>> flushRemaining() override {
        if (held_.empty()) throw std::runtime_error("flush failed");
        return std::exchange(held_, {});
    }
    std::vector<ErrorCode::Result<LogEntry>> held_;
};

struct FailingParserFactory : ILogParserFactory {
    std::unique_ptr<ILogParser> createParser(const LogAnalyzerSettings&) override { return std::make_unique<FailingParser>(); }
    std::string_view getFormatIdentifier() const override { return "failing"; }
};

TEST_F(ParserSelectionTest, WhatAParserThrowsIsAnErrorOfItsLineInEveryMode) {
    ASSERT_TRUE(LogAnalyzer::registerParserFactory("failing", std::make_shared<FailingParserFactory>()));
    ASSERT_TRUE(analyzer.selectParser("failing"));
    const auto path = writeLog("first\nbroken\nlast\n");
    const std::vector<std::string> expected{"first", "last"};
    std::vector<std::string> messages;
    const auto collect = [&](const LogEntry& entry) { messages.push_back(entry.message); return true; };

    const auto report = analyzer.load(path, kIgnore);
    ASSERT_TRUE(report) << report.error().toString();
    EXPECT_EQ(report->status, ParseError::PARTIAL_FAILURE);
    ASSERT_EQ(report->parseErrors.size(), 2u);
    EXPECT_EQ(report->parseErrors[0].message, "parser failed");
    EXPECT_EQ(report->parseErrors[0].lineNumber, 2u);
    EXPECT_EQ(report->parseErrors[1].message, "flush failed");
    for (const auto& entry : analyzer.getEntriesSnapshot()) collect(entry);
    EXPECT_EQ(messages, expected);

    messages.clear();
    EXPECT_TRUE(analyzer.analyzeStream({path}, collect, kIgnore));
    EXPECT_EQ(messages, expected);
    const auto strict = analyzer.analyzeStream({path}, collect, ParserErrorAction::Throw);
    ASSERT_FALSE(strict);
    EXPECT_TRUE(strict.error().message.ends_with(" line 2: parser failed")) << strict.error().message;

    messages.clear();
    std::istringstream input("first\nbroken\nlast\n");
    for (const auto& entry : analyzer.streamAnalyze(input, "input", kIgnore)) collect(entry);
    EXPECT_EQ(messages, expected);

    // The callback can end the stream between two entries that the parser held back.
    const auto held = writeLog("held\nheld\n");
    std::vector<std::string> sources;
    EXPECT_TRUE(analyzer.analyzeStream({held}, [&](const LogEntry& entry) { sources.push_back(entry.sourceFile); return false; }, kIgnore));
    EXPECT_EQ(sources, std::vector{std::string(held)});

    const auto exhausted = writeLog("memory\n");
    EXPECT_THROW((void)analyzer.load(exhausted, kIgnore), std::bad_alloc);
    EXPECT_THROW((void)analyzer.analyzeStream({exhausted}, collect, kIgnore), std::bad_alloc);
}

TEST_F(ParserSelectionTest, RegexFactoryExtractsTheSameMessagePairsAsTheBuiltInParser) {
    const std::string line = "2026-01-01 10:00:00 ERROR: disk full user=alice code=507";
    const auto builtin = analyzer.getCurrentParser()->parseLine(line, 1, "app.log");
    ASSERT_TRUE(builtin);
    EXPECT_EQ(builtin->customFields.at("user"), "alice");
    EXPECT_EQ(builtin->customFields.at("code"), "507");
    auto factory = std::make_shared<RegexLogParserFactory>();
    ASSERT_TRUE(LogAnalyzer::registerParserFactory(factory->getFormatIdentifier(), factory));
    ASSERT_TRUE(analyzer.selectParser("regex"));
    EXPECT_EQ(analyzer.getCurrentParser()->parseLine(line, 1, "app.log"), builtin);

    auto settings = analyzer.getSettings();
    settings.exportSettings.textFormatString = "{raw}";
    ASSERT_TRUE(analyzer.setSettings(settings));
    ASSERT_TRUE(analyzer.selectParser("regex"));
    EXPECT_EQ(analyzer.getCurrentParser()->parseLine(line, 1, "app.log")->raw, line);
}

TEST_F(ParserSelectionTest, AnalysisAppliesItsOwnFieldErrorActionOnce) {
    auto settings = analyzer.getSettings();
    settings.parserErrorAction = ParserErrorAction::Throw;
    ASSERT_TRUE(analyzer.setSettings(settings));
    auto factory = std::make_shared<JsonLogParserFactory>();
    ASSERT_TRUE(LogAnalyzer::registerParserFactory(factory->getFormatIdentifier(), factory));
    for (bool json : {false, true}) {
        SCOPED_TRACE(json);
        if (json) ASSERT_TRUE(analyzer.selectParser("json"));
        const std::string line = json
            ? R"({"timestamp":"2026-01-01T10:00:00Z","level":"ERROR","message":"kept","host":123})"
            : "2026-02-30 10:00:00 ERROR: kept";
        const auto direct = analyzer.getCurrentParser()->parseLine(line, 1, "app.log");
        ASSERT_FALSE(direct);
        std::istringstream input(line);
        testing::internal::CaptureStderr();
        const auto [entries, report] = analyzer.parseAndReport(input, "app.log", ParserErrorAction::Warn);
        const auto warning = testing::internal::GetCapturedStderr();
        EXPECT_EQ(warning, "Warning: Failed to parse line 1 in app.log: " + direct.error().message + "\n");
        ASSERT_EQ(entries.size(), 1u);
        EXPECT_EQ(entries.front().message, "kept");
        EXPECT_EQ(entries.front().parsingErrors, std::vector<ErrorCode::Error>{direct.error()});
        EXPECT_EQ(report.successfulParses, 1u);
    }
}

struct PatternCountingFactory : ILogParserFactory {
    std::unique_ptr<ILogParser> createParser(const LogAnalyzerSettings& settings) override {
        patterns = settings.fieldMappings.at(0).compiledKvPatterns.size();
        return JsonLogParserFactory{}.createParser(settings);
    }
    std::string_view getFormatIdentifier() const override { return "counting"; }
    size_t patterns = 0;
};

TEST_F(ParserSelectionTest, ARegisteredParserGetsThePatternsCompiledWithItsSettings) {
    LogAnalyzerSettings built("^(.*)$");
    built.fieldMappings = {{LogEntryField::STRUCTURED_FIELD, std::make_optional<size_t>(1), {"(key)=(.*)"}}};
    const auto loaded = LogAnalyzerSettings::fromJson(built.toJson());
    ASSERT_TRUE(loaded);
    auto factory = std::make_shared<PatternCountingFactory>();
    ASSERT_TRUE(LogAnalyzer::registerParserFactory(factory->getFormatIdentifier(), factory));

    LogAnalyzer constructed(*loaded);
    ASSERT_TRUE(constructed.selectParser("counting"));
    EXPECT_EQ(factory->patterns, 1u);

    ASSERT_TRUE(analyzer.selectParser("counting"));
    EXPECT_EQ(factory->patterns, 0u);
    ASSERT_TRUE(analyzer.setSettings(*loaded));
    EXPECT_EQ(factory->patterns, 1u);
}

TEST_F(ParserSelectionTest, RegexFactoryRejectsInvalidSettingsWithoutReplacingParser) {
    auto factory = std::make_shared<RegexLogParserFactory>();
    ASSERT_TRUE(LogAnalyzer::registerParserFactory(factory->getFormatIdentifier(), factory));
    ASSERT_TRUE(analyzer.selectParser("regex"));
    auto* parser = analyzer.getCurrentParser();
    auto settings = analyzer.getSettings();
    const auto pattern = settings.lineParsePattern;
    settings.lineParsePattern = "[";
    EXPECT_FALSE(analyzer.setSettings(settings));
    EXPECT_EQ(analyzer.getCurrentParser(), parser);
    EXPECT_EQ(analyzer.getSelectedParserIdentifier(), "regex");
    EXPECT_EQ(analyzer.getSettings().lineParsePattern, pattern);
}

TEST_F(ParserSelectionTest, JsonFactoryRejectsAnInvalidPatternWithoutReplacingParser) {
    auto factory = std::make_shared<JsonLogParserFactory>();
    ASSERT_TRUE(LogAnalyzer::registerParserFactory(factory->getFormatIdentifier(), factory));
    ASSERT_TRUE(analyzer.selectParser("json"));
    auto* parser = analyzer.getCurrentParser();
    const auto previous = analyzer.getSettings();
    auto settings = previous;
    settings.fieldMappings.push_back({LogEntryField::STRUCTURED_FIELD, std::nullopt, {"[unclosed"}});
    settings.fieldMappings.back().key = "data";
    EXPECT_FALSE(analyzer.setSettings(settings));
    EXPECT_EQ(analyzer.getCurrentParser(), parser);
    EXPECT_EQ(analyzer.getSettings().fieldMappings.size(), previous.fieldMappings.size());
}

TEST_F(ParserSelectionTest, SettingsSnapshotsBelongToTheCaller) {
    LogAnalyzer other(LogAnalyzerSettings(R"(^(other)$)"));
    const auto& first = analyzer.getSettings();
    const auto& second = other.getSettings();
    EXPECT_EQ(first.lineParsePattern, DEFAULT_LOG_REGEX_PATTERN_SV);
    EXPECT_EQ(second.lineParsePattern, R"(^(other)$)");

    ASSERT_TRUE(analyzer.setSettings(LogAnalyzerSettings(R"(^(updated)$)")));
    EXPECT_EQ(analyzer.getSettings().lineParsePattern, R"(^(updated)$)");
    EXPECT_EQ(first.lineParsePattern, DEFAULT_LOG_REGEX_PATTERN_SV);
}

TEST_F(ParserSelectionTest, ReplaceEntriesSortsStablyAndRebuildsBothCollectors) {
    using namespace std::chrono_literals;
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    analyzer.addStatisticCollector(std::make_shared<UniqueMessagesCollector>());
    std::istringstream initial("2026-02-12 10:00:00 WARNING: previous\n");
    ASSERT_TRUE(analyzer.streamIn(initial, "initial", kIgnore));
    EXPECT_EQ(analyzer.getLastReport().successfulParses, 1u);

    const std::chrono::system_clock::time_point base{};
    LogEntry later;
    later.timestamp = base + 2s;
    later.level = LogLevel::DEBUG;
    later.message = "later";
    LogEntry earlier;
    earlier.timestamp = base;
    earlier.level = LogLevel::ERROR;
    earlier.message = "earlier";
    LogEntry repeated;
    repeated.timestamp = base + 1s;
    repeated.level = LogLevel::INFO;
    repeated.message = "repeated";
    std::vector<LogEntry> unsorted{later};
    for (size_t id = 0; id < 50; ++id) {
        repeated.id = id;
        unsorted.push_back(repeated);
    }
    unsorted.push_back(earlier);

    analyzer.replaceEntries(unsorted);
    const auto view = analyzer.getEntriesView();
    ASSERT_EQ(view.size(), unsorted.size());
    EXPECT_EQ(view.data(), analyzer.getEntries().data());
    EXPECT_EQ(view.front().message, "earlier");
    EXPECT_EQ(view.back().message, "later");
    for (size_t id = 0; id < 50; ++id) {
        EXPECT_EQ(view[id + 1].id, id);
    }
    EXPECT_EQ(analyzer.getLastReport().successfulParses, 0u);

    const auto reports = analyzer.getAllStatisticReports();
    const auto& levels = reports.at("log_level_count");
    EXPECT_EQ(levels["total_entries"], 52);
    EXPECT_EQ(levels["counts"]["INFO"], 50);
    EXPECT_EQ(levels["counts"]["ERROR"], 1);
    EXPECT_EQ(levels["counts"]["DEBUG"], 1);
    EXPECT_FALSE(levels["counts"].contains("WARNING"));

    const auto& messages = reports.at("unique_messages");
    EXPECT_EQ(messages["total_unique_messages"], 3);
    EXPECT_EQ(messages["counts"]["repeated"], 50);
    EXPECT_FALSE(messages["counts"].contains("previous"));
}

std::vector<std::string> readCsvRecord(std::istream& input) {
    std::vector<std::string> fields(1);
    bool quoted = false;
    for (int ch; (ch = input.get()) != std::char_traits<char>::eof();) {
        if (ch == '"') {
            if (quoted && input.peek() == '"') {
                input.get();
                fields.back().push_back('"');
            } else {
                quoted = !quoted;
            }
        } else if (!quoted && ch == ',') {
            fields.emplace_back();
        } else if (!quoted && ch == '\n') {
            break;
        } else {
            fields.back().push_back(static_cast<char>(ch));
        }
    }
    return fields;
}

TEST_F(ParserSelectionTest, CsvReaderRecoversSourceNameWithCommaQuoteAndLineFeed) {
    LogEntry entry;
    entry.id = 7;
    entry.level = LogLevel::INFO;
    entry.message = "Message with \"quotes\", comma and\nline break";
    entry.sourceFile = "logs,archive/\"error\"\nlog.txt";
    analyzer.replaceEntries({entry});

    std::stringstream csv;
    ASSERT_TRUE(analyzer.exportAsCsv(csv, filter::FilterExpression{}));
    EXPECT_EQ(readCsvRecord(csv), (std::vector<std::string>{"id", "timestamp", "level", "message", "source_file"}));
    EXPECT_EQ(readCsvRecord(csv), (std::vector<std::string>{"7", "N/A", "INFO", entry.message, entry.sourceFile}));
    EXPECT_EQ(csv.peek(), std::char_traits<char>::eof());
}

} // namespace
