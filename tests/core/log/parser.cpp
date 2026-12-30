// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "count_allocations.h"
#include "config/cli_helpers.h"
#include "config/settings.h"
#include "config/utils.h"
#include "core/log/json_parser.h"
#include "core/log/parser.h"
#include "core/log/parser_utils.h"
#include "core/log/types.h"
#include "core/error.h"
#include "utils/core.h"
#include "utils/time.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <locale>
#include <random>
#include <sstream>
#include <thread>
#include <memory>
#include <iostream> // Already present.

using namespace ErrorCode;

TEST(LogParserErrorHandling, RejectedLineAllocatesOnlyTheFinalMessage) {
    const std::string line(largeAllocationSize, '!');
    const std::string preview = std::string(200, '!') + "...";
    for (const auto action : {ParserErrorAction::Ignore, ParserErrorAction::Warn, ParserErrorAction::Throw}) {
        SCOPED_TRACE(static_cast<int>(action));
        std::vector<std::string> warnings;
        auto logger = [&](const std::string& warning) { warnings.push_back(warning); };
        auto regex = DefaultLogParser::create("^LOG", {}, {}, std::nullopt, true, action,
                                              DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, logger);
        ASSERT_TRUE(regex);
        JsonLogParser json({}, action, logger);
        auto check = [&](const ILogParser& parser, const std::string& prefix, const Error& error,
                         const std::string& warning) {
            SCOPED_TRACE(prefix);
            warnings.clear();
            largeAllocations = 0;
            const auto result = parser.parseLine(line, 37, "app.log");
            EXPECT_EQ(largeAllocations, action == ParserErrorAction::Throw ? 0u : 1u);
            if (action == ParserErrorAction::Throw) {
                ASSERT_FALSE(result);
                EXPECT_EQ(result.error(), error);
            } else {
                ASSERT_TRUE(result);
                EXPECT_EQ(result->sourceFile, "app.log");
                EXPECT_EQ(result->sourceLineNumber, 37u);
                EXPECT_EQ(result->level, LogLevel::UNKNOWN);
                EXPECT_EQ(result->message, prefix + line);
                EXPECT_EQ(result->parsingErrors, std::vector<Error>{error});
            }
            if (action == ParserErrorAction::Warn) {
                EXPECT_EQ(warnings, std::vector<std::string>{warning});
            } else {
                EXPECT_TRUE(warnings.empty());
            }
        };
        const bool warn = action == ParserErrorAction::Warn;
        const Error mismatch(Code::MalformedLogEntry, "Line does not match log pattern: " + preview, "37");
        check(**regex, warn ? "Parse failed (warn): " : "Parse ignored: ", mismatch,
              "Warning: Failed to parse line 37 in app.log: " + mismatch.message);
        const Error malformed(Code::JsonParseError, "JSON parse error at byte 1: " + preview, "37");
        check(json, warn ? "WARNING (parse error): " : "IGNORED LINE (parse error): ", malformed,
              "Error parsing line 37 in app.log: " + malformed.message + " Line content: " + preview);
    }
}

TEST(LogParserTest, DefaultLayoutMatchesCompiledRegexOnGeneratedBytes) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    LogAnalyzerSettings settings;
    settings.customLogLevelMappings.emplace("NOTICE", LogLevel::INFO);
    settings.fieldMappings.insert(settings.fieldMappings.end(), {
        {"clock", 1}, {"tag", 2}, {"raw", 3}, {"missing", 4},
        {LogEntryField::HOST, std::make_optional(3)},
        {LogEntryField::ID, std::make_optional(3)},
        {LogEntryField::MODULE, std::make_optional(4)}
    });
    const auto& pattern = settings.lineParsePattern;
    const auto& mappings = settings.fieldMappings;
    const auto& levels = settings.customLogLevelMappings;
    for (bool sensitive : {true, false}) {
        SCOPED_TRACE(sensitive);
        auto parser = DefaultLogParser::create(pattern, mappings, levels, std::nullopt, sensitive,
                                               ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
        ASSERT_TRUE(parser);
        auto clone = (*parser)->clone();
        auto flags = std::regex::optimize;
        if (!sensitive) flags |= std::regex::icase;
        DefaultLogParser reference(pattern, std::regex(pattern, flags), mappings, levels, std::nullopt,
                                   std::nullopt, sensitive, ParserErrorAction::Throw,
                                   DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
        size_t number = 0;
        auto compare = [&](std::string_view line) {
            ++number;
            const auto expected = reference.processLine(line, number, "bytes.log");
            EXPECT_EQ((*parser)->processLine(line, number, "bytes.log"), expected) << number;
            EXPECT_EQ(clone->processLine(line, number, "bytes.log"), expected) << number;
        };
        using namespace std::string_view_literals;
        compare("2024-02-29 01:02:03 INFO: ");
        compare("2024-02-29 01:02:03 NOTICE: tag=other x=\0\xff\tend"sv);
        compare("2023-02-29 01:02:03 BOGUS: 42");
        compare("2024-02-29 01:02:03 nOtIcE: 1");
        compare("2024-02-29 01:02:03 INFO: x\ry");
        compare("2024-02-29 01:02:03 INFO: x\ny");
        compare("2024-02-29 01:02:03 : empty level");
        compare("2024-02-29 01:02:03 INFO:missing space");

        std::mt19937 random(112);
        constexpr std::string_view tags[] = {"INFO", "warn", "NoTiCe", "Z", "NOTICE", "BAD1"};
        for (size_t i = 0; i < 3000; ++i) {
            std::string line = "2024-02-29 01:02:03 ";
            line += tags[random() % std::size(tags)];
            line += ": ";
            for (auto n = random() % 64; n > 0; --n) line += static_cast<char>(random());
            if (i % 3 == 0) line[random() % line.size()] = static_cast<char>(random());
            if (i % 5 == 0) line.resize(random() % line.size());
            compare(line);
        }
    }
}

TEST(LogParserTest, PostgresLogIsInfoOnlyInTheAutomaticLevelCapture) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    LogAnalyzerSettings settings;
    settings.recognizeFormats = true;
    settings.parserErrorAction = ParserErrorAction::Throw;
    const auto read = [&](std::string_view line) {
        return DefaultLogParser::create(settings).value()->parseLine(line, 1, "pg.log");
    };
    const auto line = "2026-12-29 13:07:05 LOG:  ready";
    const auto entry = read(line);
    ASSERT_TRUE(entry) << entry.error().message;
    EXPECT_EQ(entry->level, LogLevel::INFO);
    EXPECT_EQ(entry->message, " ready");
    EXPECT_FALSE(entry->hasParsingErrors());
    EXPECT_FALSE(read("2026-12-29 13:07:05 MYSTERY: lost"));
    EXPECT_FALSE(read(R"({"ts":1,"level":"LOG","msg":"ready"})"));
    settings.customLogLevelMappings["LOG"] = LogLevel::DEBUG;
    EXPECT_EQ(read(line).value().level, LogLevel::DEBUG);
    settings.customLogLevelMappings.clear();
    settings.caseSensitiveParsing = false;
    EXPECT_FALSE(read("2026-12-29 13:07:05 log: ready"));
    settings.recognizeFormats = false;
    EXPECT_FALSE(read(line));
    settings.recognizeFormats = true;
    settings.lineParsePattern += "()";
    EXPECT_FALSE(read(line));
    settings.lineParsePattern = DEFAULT_LOG_REGEX_PATTERN_INTERNAL;
    settings.clearFieldMappings().addFieldMapping(LogEntryField::LEVEL, 3);
    EXPECT_FALSE(read("2026-12-29 13:07:05 INFO: LOG"));
}

TEST(LogParserTest, RepeatedDefaultSecondsNeedNoNewCapture) {
    using namespace std::chrono;
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    auto parser = DefaultLogParser::create(LogAnalyzerSettings{}).value();
    const auto start = sys_days{2026y/December/20} + 10h;
    size_t number = 0;
    for (int second = 0; second < 500; ++second) {
        const auto instant = start + seconds{second};
        const auto line = Utils::formatTimestamp(instant) + " INFO: ok";
        for (int i = 0; i < 20; ++i) {
            const auto before = allocations;
            const auto result = parser->processLine(line, ++number, "app.log");
            const auto used = allocations - before;
            ASSERT_TRUE(result && *result);
            ASSERT_EQ((*result)->timestamp, instant);
            ASSERT_EQ((*result)->sourceLineNumber, number);
            if (i != 0) ASSERT_EQ(used, 0u);
        }
    }
}

TEST(LogParserTest, RepeatedTimeRespectsInvalidDatesAndZoneChanges) {
    using namespace std::chrono;
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    LogAnalyzerSettings settings;
    settings.parserErrorAction = ParserErrorAction::Ignore;
    auto parser = DefaultLogParser::create(settings).value();
    const auto instant = sys_days{2024y/February/29} + 10h;
    const auto line = "2024-02-29 10:00:00 INFO: ok";
    EXPECT_EQ(parser->parseLine(line, 1, "in").value().timestamp, instant);
    for (size_t i : {2, 3}) {
        const auto bad = parser->parseLine("2023-02-29 10:00:00 INFO: bad", i, "in").value();
        EXPECT_FALSE(bad.timestamp);
        ASSERT_EQ(bad.parsingErrors.size(), 1u);
        EXPECT_EQ(bad.parsingErrors.front().jsonPath, std::to_string(i));
    }
    const auto before = allocations;
    const auto repeated = parser->parseLine("2024-02-29 10:00:00 ERROR: next", 4, "in").value();
    EXPECT_EQ(allocations - before, 0u);
    EXPECT_EQ(repeated.timestamp, instant);
    EXPECT_EQ(repeated.message, "next");
    EXPECT_EQ(repeated.level, LogLevel::ERROR);

    ::setenv("TZ", "UTC+3", 1);
    ::tzset();
    EXPECT_EQ(parser->parseLine(line, 5, "in").value().timestamp, instant + 3h);
    parser->flushRemaining();
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    EXPECT_EQ(parser->parseLine(line, 1, "in").value().timestamp, instant);
}

TEST(LogParserTest, RepeatedCapturesUseEachTimeMappingInOrder) {
    using namespace std::chrono;
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    LogAnalyzerSettings settings;
    settings.fieldMappings.emplace_back(LogEntryField::TIMESTAMP, std::make_optional(1),
                                        std::vector<std::string>{"%Y-%d-%m %H:%M:%S"});
    auto parser = DefaultLogParser::create(settings).value();
    const auto line = "2026-03-04 10:00:00 INFO: 02-28 11:22:33";
    settings.fieldMappings.emplace_back(LogEntryField::TIMESTAMP, std::make_optional(3),
                                        std::vector<std::string>{"%m-%d %H:%M:%S"});
    auto yearless = DefaultLogParser::create(settings).value();
    const auto read = [&](size_t i) {
        const auto before = allocations;
        const auto reversed = parser->parseLine(line, i, "in").value();
        const auto entry = yearless->parseLine(line, i, "in").value();
        const auto used = allocations - before;
        EXPECT_EQ(reversed.timestamp, sys_days{2026y/April/3} + 10h);
        EXPECT_FALSE(entry.hasParsingErrors());
        EXPECT_EQ(Utils::formatTimestamp(entry.timestamp.value(), "%m-%d %H:%M:%S"), "02-28 11:22:33");
        return used;
    };
    const auto first = read(1);
    EXPECT_LT(read(2), first);
}

TEST(LogParserTest, ConcurrentParseLineKeepsEachTextWithItsInstant) {
    using namespace std::chrono;
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    auto parser = DefaultLogParser::create(LogAnalyzerSettings{}).value();
    const auto read = [&](sys_seconds instant) {
        const auto line = Utils::formatTimestamp(instant) + " INFO: ok";
        for (size_t i = 1; i <= 500; ++i) {
            const auto entry = parser->parseLine(line, i, "in");
            ASSERT_TRUE(entry);
            ASSERT_EQ(entry->timestamp, instant);
        }
    };
    std::jthread other(read, sys_days{2026y/April/3});
    read(sys_days{2026y/May/4});
}

TEST(LogParserTest, DefaultLayoutAndCloneSkipRegexAllocations) {
    const std::string pattern(DEFAULT_LOG_REGEX_PATTERN_INTERNAL);
    const std::vector<FieldMapping> mappings{{LogEntryField::MESSAGE, std::make_optional(3)}};
    for (bool sensitive : {true, false}) {
        auto parser = DefaultLogParser::create(pattern, mappings, {}, std::nullopt, sensitive,
                                               ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false);
        ASSERT_TRUE(parser);
        std::unique_ptr<ILogParser> original = std::move(*parser);
        auto clone = original->clone();
        const auto line = sensitive ? "2026-01-01 00:00:00 INFO: ok" : "2026-01-01 00:00:00 iNfO: ok";
        for (const auto* candidate : {original.get(), clone.get()}) {
            const auto before = allocations;
            const auto entry = candidate->parseLine(line, 1, "stdin");
            const auto used = allocations - before;
            ASSERT_TRUE(entry);
            EXPECT_EQ(entry->message, "ok");
            EXPECT_EQ(used, 0u);
        }
    }
}

TEST(LogParserTest, BufferedDefaultLayoutSkipsRegexAllocations) {
    auto parser = DefaultLogParser::create(std::string(DEFAULT_LOG_REGEX_PATTERN_INTERNAL),
        {{LogEntryField::MESSAGE, std::make_optional(3)}}, {}, "^2026-", true,
        ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false);
    ASSERT_TRUE(parser);
    const std::string message(400, 'x');
    const std::string first = "2026-01-01 10:00:00 ERROR: " + message;
    const std::string expected = message + "\nabc";
    // An entry that starts at line 1 and is still open at the end is compared with the start pattern once more.
    for (size_t i = 3; i <= 4000; i += 2) {
        ASSERT_FALSE((*parser)->processLine(first, i, "app.log"));
        ASSERT_FALSE((*parser)->processLine("abc", i + 1, "app.log"));
        const auto before = allocations;
        const auto entries = (*parser)->flushRemaining();
        const auto used = allocations - before;
        ASSERT_EQ(entries.size(), 1u);
        ASSERT_TRUE(entries.front());
        ASSERT_EQ(entries.front()->message, expected);
        // The message can grow once, and the result vector owns one entry.
        ASSERT_LE(used, 3u);
    }
}

TEST(LogParserTest, BufferedDefaultLayoutMatchesRegexEntriesErrorsAndWarnings) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    LogAnalyzerSettings settings;
    settings.fieldMappings.emplace_back("first", 3);
    const auto& pattern = settings.lineParsePattern;
    const std::string start = "^2026-";
    for (auto limit : {size_t{40}, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE}) {
        for (auto action : {ParserErrorAction::Ignore, ParserErrorAction::Warn, ParserErrorAction::Throw}) {
            SCOPED_TRACE(::testing::Message() << limit << " " << static_cast<int>(action));
            std::vector<std::string> warnings;
            auto logger = [&](const std::string& warning) { warnings.push_back(warning); };
            auto parser = DefaultLogParser::create(pattern, settings.fieldMappings, {}, start, false,
                                                   action, limit, true, logger, true);
            ASSERT_TRUE(parser);
            const auto flags = std::regex::optimize | std::regex::icase;
            DefaultLogParser reference(pattern, std::regex(pattern, flags), settings.fieldMappings, {},
                                       std::regex(start, flags), start, false, action, limit, true, logger, true);
            auto read = [&](ILogParser& candidate) {
                std::istringstream input(
                    "2026-01-01 10:00:00 error: a=1\r\n\r\n  a=2\r\n  at frame()\r\n"
                    "2026-bad start\r\n  bad tail\r\n"
                    "2026-01-01 11:00:00 BOGUS: oops\r\n  trace\r\n"
                    "2026-01-01 12:00:00 INFO: \r\n\r\n");
                std::vector<Result<LogEntry>> entries;
                warnings.clear();
                candidate.processStream(input, [&](Result<LogEntry> entry) {
                    entries.push_back(std::move(entry));
                }, "app.log");
                return std::pair{std::move(entries), warnings};
            };
            const auto before = allocations;
            const auto expected = read(reference);
            const auto afterRegex = allocations;
            const auto actual = read(**parser);
            const auto used = allocations - afterRegex;
            ASSERT_EQ(actual.first.size(), 4u);
            ASSERT_FALSE(actual.first[1]);
            EXPECT_EQ(actual.first[1].error(), Error(Code::MalformedLogEntry,
                "Line does not match log pattern: 2026-bad start\\n  bad tail", "5"));
            EXPECT_EQ(actual, expected);
            EXPECT_LT(used, afterRegex - before);
        }
    }
}

TEST(LogParserTest, DigitClassDoesNotDependOnTheGlobalLocale) {
    using CType = std::ctype<char>;
    std::array<CType::mask, CType::table_size> table;
    std::copy_n(CType::classic_table(), table.size(), table.begin());
    table['0'] &= ~CType::digit;
    table[' '] &= ~CType::space;
    const std::string layout(DEFAULT_LOG_REGEX_PATTERN_INTERNAL);
    const FieldMapping pairs{LogEntryField::STRUCTURED_FIELD, 3, std::vector<std::string>{R"((\w+)=(\d+))"}};
    const auto previous = std::locale::global(std::locale(std::locale::classic(), new CType(table.data())));
    const auto create = [&](const std::string& pattern) {
        return DefaultLogParser::create(pattern, {pairs}, {}, std::nullopt, true, ParserErrorAction::Throw,
                                        DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false);
    };
    // The second pattern has the same meaning, but the regex engine reads it.
    const std::array parsers{create(layout), create(layout + "()")};
    // These keep the pattern of their first call.
    EXPECT_TRUE(Utils::parseDuration("10 s"));
    EXPECT_EQ(Utils::parseHumanReadableSize("10 KB"), 10240u);
    EXPECT_EQ(CLIConfigHelpers::parseFieldAlias("level as Severity"), std::pair(std::string("level"), std::string("Severity")));
    EXPECT_EQ(CLIConfigHelpers::parseFieldAlias("as Severity"), std::pair(std::string(), std::string()));
    EXPECT_FALSE(ConfigUtils::parseFieldMappingString("1=level, 20=message", false));
    std::map<std::string, std::string> entity;
    Utils::parseLegacyStructuredData("sign=&#60;", entity);
    EXPECT_EQ(entity["sign"], "&#60;");
    std::locale::global(previous);
    for (const auto& parser : parsers) {
        ASSERT_TRUE(parser);
        const auto entry = (*parser)->parseLine("2026-01-01 00:00:00 INFO: n=100", 1, "stdin");
        ASSERT_TRUE(entry);
        EXPECT_EQ(entry->customFields.at("n"), "100");
    }
}

TEST(LogParserTest, SuppliedRegexTakesPrecedenceOverDefaultPatternText) {
    DefaultLogParser parser(std::string(DEFAULT_LOG_REGEX_PATTERN_INTERNAL), std::regex("(.*)"),
                            {{LogEntryField::MESSAGE, std::make_optional(1)}}, {}, std::nullopt, std::nullopt,
                            true, ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false);
    const std::string line = "2026-01-01 00:00:00 INFO: hello";
    const auto entry = parser.clone()->parseLine(line, 1, "stdin");
    ASSERT_TRUE(entry);
    EXPECT_EQ(entry->message, line);
}

TEST(LogParserErrorHandling, VariousActions) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    const std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})\s+\[(\w+)\]\s+(.*)$)";
    const std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional(3), {}}
    };
    const std::string logLine = "2023-02-30 10:20:30 [INFO] Message with an invalid date.";
    for (const auto action : {ParserErrorAction::Ignore, ParserErrorAction::Warn, ParserErrorAction::Throw}) {
        SCOPED_TRACE(static_cast<int>(action));
        std::vector<std::string> warnings;
        auto parser = DefaultLogParser::create(pattern, mappings, {}, std::nullopt, std::nullopt,
            action, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false,
            [&](const std::string& warning) { warnings.push_back(warning); });
        ASSERT_TRUE(parser) << parser.error().toString();
        auto entry = (*parser)->parseLine(logLine, 1, "test_timestamp.log");
        const auto directWarnings = warnings;
        warnings.clear();
        const auto processed = (*parser)->processLine(logLine, 1, "test_timestamp.log");
        ASSERT_TRUE(processed);
        EXPECT_EQ(*processed, entry);
        EXPECT_EQ(warnings, directWarnings);
        if (action != ParserErrorAction::Warn) EXPECT_TRUE(warnings.empty());
        if (action == ParserErrorAction::Throw) {
            ASSERT_FALSE(entry);
            EXPECT_EQ(entry.error().code, Code::TimestampParsingFailed);
            EXPECT_EQ(entry.error().jsonPath, "1");
            continue;
        }
        ASSERT_TRUE(entry) << entry.error().toString();
        EXPECT_EQ(entry->level, LogLevel::INFO);
        EXPECT_EQ(entry->message, "Message with an invalid date.");
        EXPECT_FALSE(entry->timestamp.has_value());
        ASSERT_EQ(entry->parsingErrors.size(), 1u);
        EXPECT_EQ(entry->parsingErrors.front().code, Code::TimestampParsingFailed);
        if (action == ParserErrorAction::Warn) {
            EXPECT_EQ(warnings, std::vector<std::string>{
                "Warning: Failed to parse line 1 in test_timestamp.log: " + entry->parsingErrors.front().message});
        }
    }
}

TEST(LogParserErrorHandling, TimeThatFitsNoGivenFormatNamesTheFormatOrTheBetterReason) {
    const auto parser = DefaultLogParser::create("(.*)", {{LogEntryField::TIMESTAMP, std::make_optional(1), {"%d.%m.%Y"}}},
                                                 {}, std::nullopt, std::nullopt, ParserErrorAction::Throw,
                                                 DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parser) << parser.error().toString();
    const auto error = [&](const std::string& time) { return (*parser)->parseLine(time, 1, "app.log").error().message; };
    EXPECT_EQ(error("28/12/2026"), "The time '28/12/2026' does not exist or does not match '%d.%m.%Y'");
    EXPECT_EQ(error("30.02.2026"), "The time '30.02.2026' does not exist or does not match '%d.%m.%Y'");
    EXPECT_EQ(error("99999999999999999999"), "Unix timestamp out of range: 99999999999999999999");
}

TEST(LogParserErrorHandling, ThrowReturnsFirstFieldErrorForImpossibleDateAndUnknownLevel) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    const std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): (.*)$)";
    const std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional<size_t>(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(3), {}}
    };

    auto makeParser = [&](ParserErrorAction action) {
        return DefaultLogParser::create(
            pattern, mappings, {}, std::nullopt, std::nullopt,
            action, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false);
    };

    auto warnParser = makeParser(ParserErrorAction::Warn);
    auto ignoreParser = makeParser(ParserErrorAction::Ignore);
    auto throwParser = makeParser(ParserErrorAction::Throw);
    ASSERT_TRUE(warnParser && ignoreParser && throwParser);

    // Impossible date
    const std::string badDateLine = "2026-13-01 00:00:00 INFO: x";
    auto warnDate = (*warnParser)->parseLine(badDateLine, 4, "field.log");
    auto ignoreDate = (*ignoreParser)->parseLine(badDateLine, 4, "field.log");
    auto throwDate = (*throwParser)->parseLine(badDateLine, 4, "field.log");
    ASSERT_TRUE(warnDate.has_value());
    ASSERT_TRUE(ignoreDate.has_value());
    ASSERT_FALSE(warnDate->timestamp.has_value());
    ASSERT_EQ(warnDate->parsingErrors.size(), 1u);
    EXPECT_EQ(ignoreDate->parsingErrors.size(), 1u);
    ASSERT_FALSE(throwDate.has_value());
    EXPECT_EQ(throwDate.error().code, warnDate->parsingErrors.front().code);
    EXPECT_EQ(throwDate.error().message, warnDate->parsingErrors.front().message);
    EXPECT_EQ(throwDate.error().jsonPath, "4");

    // Unknown level
    const std::string badLevelLine = "2026-01-01 00:00:00 BOGUS: x";
    auto warnLevel = (*warnParser)->parseLine(badLevelLine, 5, "field.log");
    auto ignoreLevel = (*ignoreParser)->parseLine(badLevelLine, 5, "field.log");
    auto throwLevel = (*throwParser)->parseLine(badLevelLine, 5, "field.log");
    ASSERT_TRUE(warnLevel.has_value());
    ASSERT_TRUE(ignoreLevel.has_value());
    EXPECT_EQ(warnLevel->level, LogLevel::UNKNOWN);
    EXPECT_EQ(ignoreLevel->level, LogLevel::UNKNOWN);
    ASSERT_EQ(warnLevel->parsingErrors.size(), 1u);
    EXPECT_EQ(warnLevel->parsingErrors.front().code, Code::MalformedLogEntry);
    ASSERT_FALSE(throwLevel.has_value());
    EXPECT_EQ(throwLevel.error().code, warnLevel->parsingErrors.front().code);
    EXPECT_EQ(throwLevel.error().message, warnLevel->parsingErrors.front().message);
    EXPECT_EQ(throwLevel.error().jsonPath, "5");

    // Multiple field errors: Throw returns the first parsing error.
    const std::string bothBadLine = "2026-13-01 00:00:00 BOGUS: both";
    auto warnBoth = (*warnParser)->parseLine(bothBadLine, 6, "field.log");
    auto throwBoth = (*throwParser)->parseLine(bothBadLine, 6, "field.log");
    ASSERT_TRUE(warnBoth.has_value());
    ASSERT_EQ(warnBoth->parsingErrors.size(), 2u);
    ASSERT_FALSE(throwBoth.has_value());
    EXPECT_EQ(throwBoth.error().code, warnBoth->parsingErrors.front().code);
    EXPECT_EQ(throwBoth.error().message, warnBoth->parsingErrors.front().message);

    auto processed = (*throwParser)->processLine(badDateLine, 7, "field.log");
    ASSERT_TRUE(processed.has_value());
    ASSERT_FALSE(processed->has_value());
    EXPECT_EQ(processed->error().code, warnDate->parsingErrors.front().code);
    EXPECT_EQ(processed->error().jsonPath, "7");
}

// Test invalid main regex pattern
TEST(LogParserTest, InvalidMainRegexPattern) {
    std::string invalidPattern = R"([)"; // Invalid regex pattern
    std::vector<FieldMapping> mappings = {};

    auto parserResult = DefaultLogParser::create(invalidPattern, mappings, {}, std::nullopt, std::nullopt, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_FALSE(parserResult.has_value());
    ASSERT_EQ(parserResult.error().code, Code::InvalidRegex); // Fixed: .code() -> .code
    ASSERT_NE(parserResult.error().message.find("Invalid main regex pattern:"), std::string::npos);
}

// Test invalid logEntryStartPattern regex
TEST(LogParserTest, InvalidLogEntryStartRegexPattern) {
    std::string pattern = R"(^(\d+) (.*)$)";
    std::vector<FieldMapping> mappings = {};
    std::string invalidLogEntryStartPattern = R"([)"; // Invalid regex

    auto parserResult = DefaultLogParser::create(pattern, mappings, {}, invalidLogEntryStartPattern, std::nullopt, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_FALSE(parserResult.has_value());
    ASSERT_EQ(parserResult.error().code, Code::InvalidRegex); // Fixed: .code() -> .code
    ASSERT_NE(parserResult.error().message.find("Invalid log entry start regex pattern:"), std::string::npos);
}

TEST(LogParserTest, InvalidStructuredFieldPattern) {
    std::vector<std::string> warnings;
    const FieldMapping mapping{LogEntryField::STRUCTURED_FIELD, std::make_optional<size_t>(1), {"(a)=(.)", "[invalid"}};
    const auto parser = DefaultLogParser::create(
        "^(.*)$", {mapping}, {}, std::nullopt, std::nullopt, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE,
        true, [&](const std::string& warning) { warnings.push_back(warning); });
    ASSERT_FALSE(parser);
    EXPECT_EQ(parser.error().code, Code::InvalidRegex);
    EXPECT_NE(parser.error().message.find("[invalid"), std::string::npos);
    EXPECT_TRUE(warnings.empty());

    // Without a pattern the field keeps its text, but a blank one is a mistake.
    EXPECT_FALSE(DefaultLogParser::create(
        "^(.*)$", {{LogEntryField::STRUCTURED_FIELD, std::make_optional<size_t>(1), {" "}}}, {}, std::nullopt, std::nullopt,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true));
    EXPECT_TRUE(DefaultLogParser::create(
        "^(.*)$", {{LogEntryField::STRUCTURED_FIELD, std::make_optional<size_t>(1)}}, {}, std::nullopt, std::nullopt,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true));
}

// Test structured field parsing with custom delimiters
TEST(LogParserTest, StructuredFieldCustomDelimiters) {
    std::string pattern = R"(^LOG:\s*(.*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping(LogEntryField::STRUCTURED_FIELD, 1, std::vector<std::string>{"([\\w.-]+)\\s*:\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s,.]+))"})
    };
    auto parserResult = DefaultLogParser::create(pattern, mappings, {}, std::nullopt, std::nullopt, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    std::string logLine = "LOG: user_id:123, status:active, task:do_something_important";
    Result<LogEntry> result = parser->parseLine(logLine, 1, "test.log");
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().customFields.size(), 3);
    ASSERT_EQ(result.value().customFields["user_id"], "123");
    ASSERT_EQ(result.value().customFields["status"], "active");
    ASSERT_EQ(result.value().customFields["task"], "do_something_important");
}

// Test structured field parsing with quoted values and special characters
TEST(LogParserTest, StructuredFieldQuotedValuesAndSpecialChars) {
    std::string pattern = R"(^DATA:\s*(.*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping(LogEntryField::STRUCTURED_FIELD, 1, std::vector<std::string>{"([\\w.-]+)\\s*=\\s*(?:\"(.*?)\"|'(.*?)'|([^\\s,]+))"})
    };

    auto parserResult = DefaultLogParser::create(pattern, mappings, {}, std::nullopt, std::nullopt, ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    std::string logLine = R"(DATA: item="Apples & Pears", price=1.99, desc='fresh fruit (seasonal)', qty=10)";
    Result<LogEntry> result = parser->parseLine(logLine, 1, "test.log");
    ASSERT_TRUE(result.has_value());
    
    ASSERT_EQ(result.value().customFields.size(), 4);
    ASSERT_EQ(result.value().customFields["item"], "Apples & Pears");
    ASSERT_EQ(result.value().customFields["price"], "1.99");
    ASSERT_EQ(result.value().customFields["desc"], "fresh fruit (seasonal)");
    ASSERT_EQ(result.value().customFields["qty"], "10");

    std::string logLine2 = R"(DATA: item=Banana Split, topping="Chocolate Sauce")";
    Result<LogEntry> result2 = parser->parseLine(logLine2, 2, "test.log");
    ASSERT_TRUE(result2.has_value());
    ASSERT_EQ(result2.value().customFields.size(), 2);
    ASSERT_EQ(result2.value().customFields["item"], "Banana");
    ASSERT_EQ(result2.value().customFields["topping"], "Chocolate Sauce");
}

TEST(LogParserTest, OptionalCapturesDistinguishMissingFromEmptyText) {
    const std::vector<FieldMapping> mappings = {
        {LogEntryField::HOST, std::make_optional(1)},
        {LogEntryField::MODULE, std::make_optional(1)},
        {LogEntryField::THREAD_ID, std::make_optional(1)},
        {LogEntryField::STRUCTURED_FIELD, std::make_optional(1), {R"((\w+)=(\w+))"}},
        {LogEntryField::SOURCE_FILE, std::make_optional(1)},
        {LogEntryField::ID, std::make_optional(1)},
        {LogEntryField::LINE_NUMBER, std::make_optional(1)},
        {"user", 1},
        {LogEntryField::MESSAGE, std::make_optional(2)}
    };
    auto parser = DefaultLogParser::create(
        R"(^(?:\[(\d*)\] )?(.*)$)", mappings, {}, std::nullopt, true,
        ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false);
    ASSERT_TRUE(parser);

    const auto missing = (*parser)->parseLine("hello", 7, "stdin");
    ASSERT_TRUE(missing);
    EXPECT_FALSE(missing->host);
    EXPECT_FALSE(missing->module);
    EXPECT_FALSE(missing->threadId);
    EXPECT_FALSE(missing->structuredData);
    EXPECT_FALSE(missing->id);
    EXPECT_EQ(missing->sourceLineNumber, 7u);
    EXPECT_EQ(missing->sourceFile, "stdin");
    EXPECT_FALSE(missing->customFields.contains("user"));
    EXPECT_EQ(missing->message, "hello");

    const auto empty = (*parser)->parseLine("[] hello", 8, "app.log");
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->host, "");
    EXPECT_EQ(empty->module, "");
    EXPECT_EQ(empty->threadId, "");
    EXPECT_EQ(empty->structuredData, "");
    EXPECT_EQ(empty->customFields.at("user"), "");
    EXPECT_EQ(empty->sourceFile, "");

    const auto present = (*parser)->parseLine("[42] hello", 9, "stream");
    ASSERT_TRUE(present);
    EXPECT_EQ(present->id, 42u);
    EXPECT_EQ(present->sourceLineNumber, 42u);
    EXPECT_EQ(present->sourceFile, "42");

    const auto file = (*parser)->parseLine("[23] hello", 10, "app.log");
    ASSERT_TRUE(file);
    EXPECT_EQ(file->sourceFile, "23");
    const auto absent = (*parser)->parseLine("hello", 11, "app.log");
    ASSERT_TRUE(absent);
    EXPECT_EQ(absent->sourceFile, "app.log");

    // Only one of two alternatives takes part in the match.
    parser = DefaultLogParser::create(
        R"(^(?:\[line=(\d+)\]|<line=(\d+)>) (.*)$)",
        {{LogEntryField::LINE_NUMBER, std::make_optional(1)}, {LogEntryField::LINE_NUMBER, std::make_optional(2)},
         {LogEntryField::MESSAGE, std::make_optional(3)}},
        {}, std::nullopt, true, ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false);
    ASSERT_TRUE(parser);
    EXPECT_EQ((*parser)->parseLine("[line=42] a", 1, "app.log")->sourceLineNumber, 42u);
    EXPECT_EQ((*parser)->parseLine("<line=43> a", 2, "app.log")->sourceLineNumber, 43u);
}

TEST(LogParserTest, OnlyParticipatingTimestampAndLevelCapturesCount) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    std::vector<std::string> warnings;
    auto parser = DefaultLogParser::create(
        R"(^(?:(\S+) (\w+) )?(?:\[([^\]]*)\] \[(\w*)\] )?(.*)$)",
        {{LogEntryField::TIMESTAMP, std::make_optional(1)}, {LogEntryField::LEVEL, std::make_optional(2)},
         {LogEntryField::TIMESTAMP, std::make_optional(3), {"%d/%m/%Y"}},
         {LogEntryField::LEVEL, std::make_optional(4)}, {LogEntryField::MESSAGE, std::make_optional(5)}},
        {{"NOTICE", LogLevel::UNKNOWN}}, std::nullopt, true, ParserErrorAction::Warn,
        DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false,
        [&](const std::string& warning) { warnings.push_back(warning); });
    ASSERT_TRUE(parser);
    const auto check = [&](std::string_view line, const char* time, LogLevel level) {
        SCOPED_TRACE(line);
        const auto entry = (*parser)->parseLine(line, 7, "app.log");
        ASSERT_TRUE(entry && entry->timestamp);
        EXPECT_EQ(Utils::formatTimestamp(*entry->timestamp), time);
        EXPECT_EQ(entry->level, level);
        EXPECT_EQ(entry->message, "hi");
        EXPECT_TRUE(entry->parsingErrors.empty());
    };
    check("2026-01-01 ERROR hi", "2026-01-01 00:00:00", LogLevel::ERROR);
    check("[02/01/2026] [INFO] hi", "2026-01-02 00:00:00", LogLevel::INFO);
    check("2026-01-01 ERROR [02/01/2026] [INFO] hi", "2026-01-02 00:00:00", LogLevel::INFO);
    check("2026-01-01 NOTICE hi", "2026-01-01 00:00:00", LogLevel::UNKNOWN);
    EXPECT_TRUE(warnings.empty());

    const auto missing = (*parser)->parseLine("hi", 8, "app.log");
    ASSERT_TRUE(missing);
    EXPECT_EQ(missing->parsingErrors, (std::vector<Error>{
        {Code::TimestampParsingFailed, "Timestamp field empty (Line: 8)", "8"},
        {Code::MalformedLogEntry, "Unknown log level:  (Line: 8)", "8"}}));
    EXPECT_EQ(warnings, std::vector<std::string>{
        "Warning: Failed to parse line 8 in app.log: Timestamp field empty (Line: 8); Unknown log level:  (Line: 8)"});

    const auto empty = (*parser)->parseLine("2026-01-01 ERROR [] [] hi", 8, "app.log");
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->level, LogLevel::UNKNOWN);
    EXPECT_EQ(empty->parsingErrors, missing->parsingErrors);

    const auto invalid = (*parser)->parseLine("bad BOGUS hi", 9, "app.log");
    ASSERT_TRUE(invalid);
    ASSERT_EQ(invalid->parsingErrors.size(), 2u);
    EXPECT_EQ(invalid->parsingErrors[1].message, "Unknown log level: BOGUS (Line: 9)");
}

TEST(LogParserTest, MissingTimestampAndLevelStillReportErrors) {
    auto parser = DefaultLogParser::create(
        R"(^(?:(\S+) (\w+) )?(.*)$)",
        {{LogEntryField::TIMESTAMP, std::make_optional(1)}, {LogEntryField::LEVEL, std::make_optional(2)},
         {LogEntryField::HOST, std::make_optional(2)}, {LogEntryField::MESSAGE, std::make_optional(3)}},
        {}, std::nullopt, true, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
    ASSERT_TRUE(parser);
    const auto entry = (*parser)->parseLine("a=1", 4, "app.log");
    ASSERT_TRUE(entry);
    EXPECT_FALSE(entry->host);
    EXPECT_EQ(entry->customFields.at("a"), "1");
    ASSERT_EQ(entry->parsingErrors.size(), 2u);
    EXPECT_EQ(entry->parsingErrors[0].code, Code::TimestampParsingFailed);
    EXPECT_TRUE(entry->parsingErrors[0].message.contains("Timestamp field empty"));
    EXPECT_EQ(entry->parsingErrors[1].code, Code::MalformedLogEntry);
    EXPECT_TRUE(entry->parsingErrors[1].message.contains("Unknown log level"));
    EXPECT_EQ(entry->parsingErrors[0].message, "Timestamp field empty (Line: 4)");
    EXPECT_EQ(entry->parsingErrors[1].message, "Unknown log level:  (Line: 4)");
}

TEST(LogParserTest, BlanksAroundLevelsAndNumbersDoNotCount) {
    auto parser = DefaultLogParser::create(
        R"(^\[([^\]]*)\]\[([^\]]*)\]\[([^\]]*)\] (.*)$)",
        {{LogEntryField::LEVEL, std::make_optional(1)}, {LogEntryField::LINE_NUMBER, std::make_optional(2)},
         {LogEntryField::ID, std::make_optional(3)}, {LogEntryField::MESSAGE, std::make_optional(4)}},
        {{"NOTICE", LogLevel::WARNING}, {"INFO ", LogLevel::TRACE}}, std::nullopt, true, ParserErrorAction::Ignore,
        DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
    ASSERT_TRUE(parser);
    const struct {
        const char* line;
        LogLevel level;
        size_t number;
        std::optional<size_t> id;
        std::vector<std::string> errors;
    } cases[] = {
        {"[ERROR ][  42][ 7] m", LogLevel::ERROR, 42, 7, {}},
        {"[\twarn ][42 ][7\t] m", LogLevel::WARNING, 42, 7, {}},
        {"[ notice][ ][] m", LogLevel::WARNING, 5, std::nullopt, {}},
        {"[INFO ][1][1] m", LogLevel::TRACE, 1, 1, {}}, // A name counts as written first.
        {"[ INFO][1][1] m", LogLevel::INFO, 1, 1, {}},
        {"[BOGUS ][ 4 2][1] m", LogLevel::UNKNOWN, 5, 1,
         {"Unknown log level: BOGUS  (Line: 5)", "Failed to convert line number to unsigned integer: '4 2'"}},
        {"[ ][1][1] m", LogLevel::UNKNOWN, 1, 1, {"Unknown log level:   (Line: 5)"}},
    };
    for (const auto& [line, level, number, id, errors] : cases) {
        SCOPED_TRACE(line);
        const auto entry = (*parser)->parseLine(line, 5, "app.log");
        ASSERT_TRUE(entry);
        EXPECT_EQ(entry->level, level);
        EXPECT_EQ(entry->sourceLineNumber, number);
        EXPECT_EQ(entry->id, id);
        std::vector<std::string> messages;
        for (const auto& error : entry->parsingErrors) messages.push_back(error.message);
        EXPECT_EQ(messages, errors);
    }
}

TEST(LogParserTest, TheEmptyLevelNameCanBeMapped) {
    auto parser = DefaultLogParser::create(
        R"(^(?:\[(\w+)\] )?(.*)$)",
        {{LogEntryField::LEVEL, std::make_optional(1)}, {LogEntryField::MESSAGE, std::make_optional(2)}},
        {{"", LogLevel::INFO}}, std::nullopt, true, ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
    ASSERT_TRUE(parser);
    for (const auto& [line, level] : {std::pair{"hello", LogLevel::INFO}, std::pair{"[ERROR] hello", LogLevel::ERROR}}) {
        const auto entry = (*parser)->parseLine(line, 1, "app.log");
        ASSERT_TRUE(entry) << entry.error().toString();
        EXPECT_EQ(entry->level, level);
    }

    // The pattern need not have a group for the level.
    parser = DefaultLogParser::create(
        R"(^(.*)$)", {{LogEntryField::MESSAGE, std::make_optional(1)}},
        {{"", LogLevel::INFO}}, std::nullopt, true, ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
    ASSERT_TRUE(parser);
    EXPECT_EQ((*parser)->parseLine("hello", 1, "app.log").value().level, LogLevel::INFO);
}

TEST(LogParserTest, OnlyMisspeltLevelsAreReported) {
    auto parser = DefaultLogParser::create(
        R"(^(\w+): (.*)$)",
        {{LogEntryField::LEVEL, std::make_optional(1)}, {LogEntryField::MESSAGE, std::make_optional(2)}},
        {}, std::nullopt, true, ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
    ASSERT_TRUE(parser);
    for (const auto* line : {"UNKNOWN: a", "Unknown: a"}) {
        const auto entry = (*parser)->parseLine(line, 1, "app.log");
        ASSERT_TRUE(entry) << entry.error().toString();
        EXPECT_EQ(entry->level, LogLevel::UNKNOWN);
    }
    EXPECT_FALSE((*parser)->parseLine("UNKNOWNS: a", 1, "app.log"));
}

TEST(LogParserTest, RejectsPartialNumericLineNumberField) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) (\w+): (.*) \[line=(\S+)\]$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional(3), {}},
        FieldMapping{LogEntryField::LINE_NUMBER, std::make_optional(4), {}}
    };

    auto parserResult = DefaultLogParser::create(
        pattern, mappings, {}, std::nullopt, std::nullopt,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    for (const std::string number : {"12abc", "99999999999999999999999"}) {
        auto result = parser->parseLine(
            "2023-01-01 10:00:00 INFO: Sample payload [line=" + number + "]",
            999,
            "line_number_partial.log");
        ASSERT_TRUE(result.has_value());
        const auto& entry = result.value();
        ASSERT_TRUE(entry.sourceLineNumber.has_value());
        EXPECT_EQ(entry.sourceLineNumber.value(), 999u);
        ASSERT_TRUE(entry.hasParsingErrors());
        EXPECT_EQ(entry.parsingErrors.back().code, Code::ConversionError);
    }
}

TEST(LogParserTest, RejectsPartialNumericIdField) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) (\w+): (.*) \[id=(\S+)\]$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional(3), {}},
        FieldMapping{LogEntryField::ID, std::make_optional(4), {}}
    };

    auto parserResult = DefaultLogParser::create(
        pattern, mappings, {}, std::nullopt, std::nullopt,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    for (const std::string number : {"12abc", "99999999999999999999999"}) {
        auto result = parser->parseLine(
            "2023-01-01 10:00:00 INFO: Sample payload [id=" + number + "]",
            999,
            "id_partial.log");
        ASSERT_TRUE(result.has_value());
        const auto& entry = result.value();
        EXPECT_FALSE(entry.id.has_value());
        ASSERT_TRUE(entry.hasParsingErrors());
        EXPECT_EQ(entry.parsingErrors.back().code, Code::ConversionError);
    }
}

// Comprehensive Multi-line Log Entry Scenarios
// Test 1: A log file with only a single log entry (no logEntryStartPattern encountered after the first line).
TEST(LogParserTest, MultiLineSingleEntryFile) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) (\w+): ([\s\S]*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional(3), {}}
    };
    std::optional<std::string> logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})";
    auto parserResult = DefaultLogParser::create(pattern, mappings, {}, logEntryStartPattern, std::nullopt, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    std::optional<Result<LogEntry>> res1 = parser->processLine("2023-01-01 10:00:00 INFO: First line", 1, "single_entry.log");
    ASSERT_FALSE(res1.has_value()); // Should buffer

    std::optional<Result<LogEntry>> res2 = parser->processLine("  Second line, part of first entry.", 2, "single_entry.log");
    ASSERT_FALSE(res2.has_value()); // Should buffer

    std::vector<Result<LogEntry>> flushed = parser->flushRemaining(); // No new entry starts, so flush
    ASSERT_EQ(flushed.size(), 1);
    ASSERT_TRUE(flushed[0].has_value());
    ASSERT_EQ(flushed[0].value().level, LogLevel::INFO);
    ASSERT_EQ(flushed[0].value().message, "First line\n  Second line, part of first entry.");
    ASSERT_EQ(flushed[0].value().sourceLineNumber, 1);
    ASSERT_EQ(flushed[0].value().sourceFile, "single_entry.log");
}

TEST(LogParserTest, TheLetterCaseSettingAppliesToTheStartPattern) {
    for (const std::optional<bool> setting : {std::optional(false), std::optional(true), std::optional<bool>()}) {
        const bool caseSensitive = setting.value_or(true);
        auto parser = DefaultLogParser::create(
            R"(^entry ([\s\S]*)$)", {{LogEntryField::MESSAGE, std::make_optional(1)}}, {}, "^entry ", setting,
            ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
        ASSERT_TRUE(parser);
        EXPECT_FALSE((*parser)->processLine("entry one", 1, "app.log"));
        const auto first = (*parser)->processLine("ENTRY two", 2, "app.log");
        const auto rest = (*parser)->flushRemaining();
        ASSERT_EQ(first.has_value(), !caseSensitive);
        if (first) EXPECT_EQ(first->value().message, "one");
        ASSERT_EQ(rest.size(), 1u);
        EXPECT_EQ(rest[0].value().message, caseSensitive ? "one\nENTRY two" : "two");
    }
}

// Test 3: Multi-line entries containing blank lines or lines that might look like a logEntryStartPattern but aren't
TEST(LogParserTest, MultiLineWithBlankAndAmbiguousLines) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) (\w+): ([\s\S]*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional(3), {}}
    };
    std::optional<std::string> logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2} \w+:)"; // More specific start pattern

    auto parserResult = DefaultLogParser::create(pattern, mappings, {}, logEntryStartPattern, std::nullopt, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    std::optional<Result<LogEntry>> res;

    // Line 1: Starts a new entry
    res = parser->processLine("2023-01-01 10:00:00 INFO: First actual entry.", 1, "multi_line_complex.log");
    ASSERT_FALSE(res.has_value());

    // Line 2: Blank line, should be part of the current entry
    res = parser->processLine("", 2, "multi_line_complex.log");
    ASSERT_FALSE(res.has_value());

    // Line 3: Looks like a timestamp but no level, so not a new entry
    res = parser->processLine("2023-01-01 10:00:00 This is a continuation.", 3, "multi_line_complex.log");
    ASSERT_FALSE(res.has_value());

    // Line 4: New entry starts
    res = parser->processLine("2023-01-01 10:00:01 DEBUG: Second entry starts here.", 4, "multi_line_complex.log");
    ASSERT_TRUE(res.has_value());
    ASSERT_TRUE(res.value().has_value());
    ASSERT_EQ(res.value().value().level, LogLevel::INFO);
    ASSERT_EQ(res.value().value().message, "First actual entry.\n\n2023-01-01 10:00:00 This is a continuation.");
    ASSERT_EQ(res.value().value().sourceLineNumber, 1);
    ASSERT_EQ(res.value().value().sourceFile, "multi_line_complex.log");

    // Line 5: Another continuation
    res = parser->processLine("  Further details for second entry.", 5, "multi_line_complex.log");
    ASSERT_FALSE(res.has_value());

    // Flush remaining
    std::vector<Result<LogEntry>> flushed = parser->flushRemaining();
    ASSERT_EQ(flushed.size(), 1);
    ASSERT_TRUE(flushed[0].has_value());
    ASSERT_EQ(flushed[0].value().level, LogLevel::DEBUG);
    ASSERT_EQ(flushed[0].value().message, "Second entry starts here.\n  Further details for second entry.");
    ASSERT_EQ(flushed[0].value().sourceLineNumber, 4);
    ASSERT_EQ(flushed[0].value().sourceFile, "multi_line_complex.log");
}

// Test 4: Interleaving of single-line and multi-line entries (partially covered by MultiLineBasic, adding more explicit case)
TEST(LogParserTest, MultiLineInterleaving) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) (\w+): ([\s\S]*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional(3), {}}
    };
    std::optional<std::string> logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2} \w+:)";

    auto parserResult = DefaultLogParser::create(pattern, mappings, {}, logEntryStartPattern, std::nullopt, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    std::optional<Result<LogEntry>> res;
    std::vector<Result<LogEntry>> parsedEntries;

    // Entry 1 (multi-line)
    res = parser->processLine("2023-01-01 09:00:00 INFO: Multi-line entry 1, line 1", 1, "interleaving.log");
    ASSERT_FALSE(res.has_value());
    res = parser->processLine("  Multi-line entry 1, line 2", 2, "interleaving.log");
    ASSERT_FALSE(res.has_value());

    // Entry 2 (single-line, ends multi-line entry 1)
    res = parser->processLine("2023-01-01 09:00:01 DEBUG: Single-line entry 2.", 3, "interleaving.log");
    ASSERT_TRUE(res.has_value());
    parsedEntries.push_back(std::move(res.value())); // Entry 1 is now available
    ASSERT_EQ(parsedEntries.back().value().message, "Multi-line entry 1, line 1\n  Multi-line entry 1, line 2");

    // Entry 3 (multi-line)
    res = parser->processLine("2023-01-01 09:00:02 WARN: Multi-line entry 3, line 1", 4, "interleaving.log");
    ASSERT_TRUE(res.has_value());
    parsedEntries.push_back(std::move(res.value())); // Entry 2 is now available
    ASSERT_EQ(parsedEntries.back().value().message, "Single-line entry 2.");

    res = parser->processLine("  Multi-line entry 3, line 2", 5, "interleaving.log");
    ASSERT_FALSE(res.has_value());

    // Flush remaining
    std::vector<Result<LogEntry>> flushed = parser->flushRemaining();
    ASSERT_EQ(flushed.size(), 1);
    parsedEntries.push_back(std::move(flushed[0])); // Entry 3 is now available

    ASSERT_EQ(parsedEntries.size(), 3);

    ASSERT_EQ(parsedEntries[0].value().level, LogLevel::INFO);
    ASSERT_EQ(parsedEntries[0].value().sourceLineNumber, 1);

    ASSERT_EQ(parsedEntries[1].value().level, LogLevel::DEBUG);
    ASSERT_EQ(parsedEntries[1].value().sourceLineNumber, 3);

    ASSERT_EQ(parsedEntries[2].value().level, LogLevel::WARNING);
    ASSERT_EQ(parsedEntries[2].value().message, "Multi-line entry 3, line 1\n  Multi-line entry 3, line 2");
    ASSERT_EQ(parsedEntries[2].value().sourceLineNumber, 4);
}

TEST(LogParserTest, CloningBlankContinuationsNeedsOnlyTheBufferedText) {
    constexpr size_t lines = 65536;
    auto parser = DefaultLogParser::create("(.*)", {{LogEntryField::MESSAGE, std::make_optional(1)}},
                                           {}, "^X", true, ParserErrorAction::Throw, lines, false);
    ASSERT_TRUE(parser);
    std::string expected(lines, '\n');
    expected.front() = 'X';
    largestAllocation = 0;
    ASSERT_FALSE((*parser)->processLine("X", 17, "first.log"));
    for (size_t i = 1; i < lines; ++i) {
        ASSERT_FALSE((*parser)->processLine("", 17 + 2 * i, "tail.log"));
    }
    auto clone = (*parser)->clone();
    const auto largest = largestAllocation;
    EXPECT_LT(largest, lines * sizeof(size_t));
    EXPECT_EQ(clone->getCurrentBufferedContent(), expected);
    EXPECT_EQ(clone->getCurrentBufferedLineCount(), lines);
    const auto entries = clone->flushRemaining();
    ASSERT_EQ(entries.size(), 1u);
    ASSERT_TRUE(entries.front());
    EXPECT_EQ(entries.front()->sourceFile, "first.log");
    EXPECT_EQ(entries.front()->sourceLineNumber, 17u);
    EXPECT_EQ(entries.front()->message, expected);
    EXPECT_TRUE(entries.front()->parsingErrors.empty());
    EXPECT_EQ(clone->getCurrentBufferedLineCount(), 0u);
    EXPECT_TRUE(clone->getCurrentBufferedContent().empty());
    EXPECT_TRUE(clone->flushRemaining().empty());
    ASSERT_FALSE((*parser)->processLine("", 17 + 2 * lines, "tail.log"));
    EXPECT_EQ((*parser)->getCurrentBufferedContent(), expected);
    EXPECT_EQ((*parser)->getCurrentBufferedLineCount(), lines);
}

TEST(LogParserTest, CloneCountsEmptyLinesAndOnlyRetainedUtf8Prefixes) {
    auto parser = DefaultLogParser::create("(.*)", {{LogEntryField::MESSAGE, std::make_optional(1)}},
                                           {}, "^X", true, ParserErrorAction::Warn, 5, false);
    ASSERT_TRUE(parser);
    ASSERT_FALSE((*parser)->processLine("", 11, "start.log"));
    EXPECT_EQ((*parser)->getCurrentBufferedLineCount(), 1u);
    ASSERT_FALSE((*parser)->processLine("", 12, "tail.log"));
    ASSERT_FALSE((*parser)->processLine("éé", 13, "tail.log"));
    auto clone = (*parser)->clone();
    ASSERT_FALSE(clone->processLine("", 14, "tail.log"));
    EXPECT_EQ(clone->getCurrentBufferedContent(), "\n\né");
    EXPECT_EQ(clone->getCurrentBufferedLineCount(), 3u);

    const auto previous = clone->processLine("Xx", 20, "next.log");
    ASSERT_TRUE(previous && *previous);
    EXPECT_EQ((*previous)->message, "\n\né");
    EXPECT_EQ((*previous)->sourceFile, "start.log");
    EXPECT_EQ((*previous)->sourceLineNumber, 11u);
    ASSERT_EQ((*previous)->parsingErrors.size(), 1u);
    EXPECT_EQ((*previous)->parsingErrors.front().code, Code::BufferLimitExceeded);
    EXPECT_EQ((*previous)->parsingErrors.front().jsonPath, "11");
    ASSERT_FALSE(clone->processLine("€", 21, "next.log"));
    ASSERT_FALSE(clone->processLine("a", 22, "next.log"));
    EXPECT_EQ(clone->getCurrentBufferedContent(), "Xx");
    EXPECT_EQ(clone->getCurrentBufferedLineCount(), 1u);
    const auto entries = clone->flushRemaining();
    ASSERT_EQ(entries.size(), 1u);
    ASSERT_TRUE(entries.front());
    EXPECT_EQ(entries.front()->sourceLineNumber, 20u);
    ASSERT_EQ(entries.front()->parsingErrors.size(), 1u);
    EXPECT_EQ(entries.front()->parsingErrors.front().jsonPath, "20");
}

// Test 5: Buffer Limit Exceeded
TEST(LogParserTest, BufferLimitExceeded) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2}) (.*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), {"%Y-%m-%d"}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(2), {}}
    };
    std::optional<std::string> logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2})";

    // Create parser with a small 22-byte buffer limit.
    auto parserResult = DefaultLogParser::create(
        pattern,
        mappings,
        {},
        logEntryStartPattern,
        std::nullopt,
        ParserErrorAction::Warn,
        22,
        false,
        std::nullopt
    );
    ASSERT_TRUE(parserResult.has_value());
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    // Line 1: 16 bytes. Buffered without truncation.
    auto res1 = parser->processLine("2023-01-01 first", 1, "buffer_test.log");
    ASSERT_FALSE(res1.has_value());

    // Line 2: UTF-8 continuation ("ab\xC3\xA9\xC3\xA9" = 6 bytes).
    // Remaining after '\n' is 22 - 16 - 1 = 5 bytes: "ab" (2) + "\xC3\xA9" (2) = 4 bytes
    // (must not split the second 2-byte character).
    auto res2 = parser->processLine("ab\xC3\xA9\xC3\xA9", 2, "buffer_test.log");
    ASSERT_FALSE(res2.has_value()); // Entry is emitted at its normal place, not prematurely.

    // Line 3: further continuation is ignored until the next start line.
    auto res3 = parser->processLine("ignored tail", 3, "buffer_test.log");
    ASSERT_FALSE(res3.has_value());

    // Line 4: a start line longer than 22 bytes flushes entry 1 and is kept whole itself.
    const std::string longStartMsg(40, 'Z');
    auto res4 = parser->processLine("2023-01-02 " + longStartMsg, 4, "buffer_test.log");
    ASSERT_TRUE(res4.has_value());
    ASSERT_TRUE(res4->has_value()) << res4->error().message;
    EXPECT_EQ(res4->value().sourceLineNumber, 1u);
    EXPECT_EQ(res4->value().message, "first\nab\xC3\xA9");
    ASSERT_EQ(res4->value().parsingErrors.size(), 1u);
    EXPECT_EQ(res4->value().parsingErrors[0].code, Code::BufferLimitExceeded);

    // Flush remaining: the long start line comes out whole with no buffer error.
    auto flushed = parser->flushRemaining();
    ASSERT_EQ(flushed.size(), 1u);
    ASSERT_TRUE(flushed[0].has_value()) << flushed[0].error().message;
    EXPECT_EQ(flushed[0]->sourceLineNumber, 4u);
    EXPECT_EQ(flushed[0]->message, longStartMsg);
    EXPECT_TRUE(flushed[0]->parsingErrors.empty());

    // The separator and all five continuation bytes fit exactly in 22 bytes.
    EXPECT_FALSE(parser->processLine("2023-01-03 first", 5, "buffer_test.log"));
    EXPECT_FALSE(parser->processLine("12345", 6, "buffer_test.log"));
    flushed = parser->flushRemaining();
    ASSERT_EQ(flushed.size(), 1u);
    ASSERT_TRUE(flushed[0]);
    EXPECT_EQ(flushed[0]->message, "first\n12345");
    EXPECT_TRUE(flushed[0]->parsingErrors.empty());
    EXPECT_EQ(parser->getCurrentBufferedLineCount(), 0u);
    EXPECT_TRUE(parser->flushRemaining().empty());

    // Not even the separator fits behind a start line of 22 bytes.
    EXPECT_FALSE(parser->processLine("2023-01-04 first line!", 7, "buffer_test.log"));
    EXPECT_FALSE(parser->processLine("more", 8, "buffer_test.log"));
    flushed = parser->flushRemaining();
    ASSERT_EQ(flushed.size(), 1u);
    ASSERT_TRUE(flushed[0]);
    EXPECT_EQ(flushed[0]->message, "first line!");
    ASSERT_EQ(flushed[0]->parsingErrors.size(), 1u);
    EXPECT_EQ(flushed[0]->parsingErrors[0].code, Code::BufferLimitExceeded);
}

TEST(LogParserTest, TruncatedEntriesFollowTheErrorAction) {
    std::vector<std::string> warnings;
    const auto flush = [&](ParserErrorAction action) {
        auto parser = DefaultLogParser::create("(.*)", {{LogEntryField::MESSAGE, std::make_optional(1)}},
                                               {}, "^X", true, action, 4, false,
                                               [&](const std::string& text) { warnings.push_back(text); });
        EXPECT_FALSE((*parser)->processLine("X", 7, "app.log"));
        EXPECT_FALSE((*parser)->processLine("longer", 8, "app.log"));
        return (*parser)->flushRemaining().at(0);
    };
    const auto refused = flush(ParserErrorAction::Throw);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code, Code::BufferLimitExceeded);
    EXPECT_EQ(refused.error().jsonPath, "7");
    EXPECT_TRUE(warnings.empty());

    const auto kept = flush(ParserErrorAction::Warn);
    ASSERT_TRUE(kept);
    EXPECT_EQ(kept->message, "X\nlo");
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_TRUE(warnings.front().contains("truncated due to buffer limit")) << warnings.front();
}

TEST(LogParserTest, MappingsWithoutAGroupAddNoField) {
    auto parser = DefaultLogParser::create("(.*)", {{LogEntryField::MESSAGE, std::make_optional<size_t>(1)},
                                                    {LogEntryField::HOST, std::nullopt},
                                                    {std::string("request"), std::nullopt}},
                                           {}, std::nullopt, true, ParserErrorAction::Ignore, 1024, false);
    ASSERT_TRUE(parser);
    const auto entry = (*parser)->parseLine("text", 1, "app.log");
    ASSERT_TRUE(entry);
    EXPECT_EQ(entry->message, "text");
    EXPECT_TRUE(entry->customFields.empty());
    ASSERT_EQ(entry->parsingErrors.size(), 1u);
    EXPECT_EQ(entry->parsingErrors.front().message, "No regex group index specified for HOST (Line: 1)");
}

TEST(LogParserTest, StrayContinuationByteBeyondLimitKeepsLastDigit) {
    auto parser = DefaultLogParser::create("(.*)", {{LogEntryField::MESSAGE, std::make_optional(1)}},
                                           {}, "^X", true, ParserErrorAction::Warn, 10, true);
    ASSERT_TRUE(parser);
    for (int byte = 0x80; byte <= 0xBF; ++byte) {
        SCOPED_TRACE(byte);
        const auto line = std::string("code=500") + static_cast<char>(byte);
        ASSERT_FALSE((*parser)->processLine("X", 1, "app.log"));
        ASSERT_FALSE((*parser)->processLine(line, 2, "app.log"));
        const auto entries = (*parser)->flushRemaining();
        ASSERT_EQ(entries.size(), 1u);
        ASSERT_TRUE(entries.front());
        const auto& entry = *entries.front();
        EXPECT_EQ(entry.message, "X\ncode=500");
        EXPECT_EQ(entry.customFields.at("code"), "500");
        ASSERT_EQ(entry.parsingErrors.size(), 1u);
        EXPECT_EQ(entry.parsingErrors.front().code, Code::BufferLimitExceeded);
    }
}

// Test 6: Stream Processing
TEST(LogParserTest, StreamProcessing) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2}) ([\s\S]*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional(1), {"%Y-%m-%d"}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional(2), {}}
    };
    std::optional<std::string> logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2})";

    auto parserResult = DefaultLogParser::create(pattern, mappings, {}, logEntryStartPattern, std::nullopt, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value());
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    std::stringstream ss;
    ss << "2023-01-01 Message 1\n";
    ss << "2023-01-02 Message 2 line 1\n";
    ss << "  Message 2 line 2\n";
    ss << "2023-01-03 Message 3";

    std::vector<LogEntry> entries;
    parser->processStream(ss, [&](Result<LogEntry> result) {
        if (result.has_value()) {
            entries.push_back(result.value());
        }
    });

    ASSERT_EQ(entries.size(), 3);
    ASSERT_EQ(entries[0].message, "Message 1");
    ASSERT_EQ(entries[1].message, "Message 2 line 1\n  Message 2 line 2");
    ASSERT_EQ(entries[2].message, "Message 3");
}

// Test 7: State Introspection
TEST(LogParserTest, StateIntrospectionDuringMultiLine) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2}) (.*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional(1), {"%Y-%m-%d"}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional(2), {}}
    };
    std::optional<std::string> logEntryStartPattern = R"(^\d{4}-\d{2}-\d{2})";

    auto parserResult = DefaultLogParser::create(pattern, mappings, {}, logEntryStartPattern, std::nullopt, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value());
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    // Verify initial state
    ASSERT_EQ(parser->getCurrentBufferedLineCount(), 0);
    ASSERT_TRUE(parser->getCurrentBufferedContent().empty());
    ASSERT_EQ(parser->getPatternString(), pattern);
    ASSERT_EQ(parser->getFieldMappings().size(), 2);
    ASSERT_EQ(parser->getLogEntryStartPatternString().value(), logEntryStartPattern.value());

    // Start multi-line entry
    parser->processLine("2023-01-01 Line 1", 1, "intro.log");
    ASSERT_EQ(parser->getCurrentBufferedLineCount(), 1);
    ASSERT_EQ(parser->getCurrentBufferedContent(), "2023-01-01 Line 1");

    // Add continuation line
    parser->processLine("  Line 2", 2, "intro.log");
    ASSERT_EQ(parser->getCurrentBufferedLineCount(), 2);
    ASSERT_EQ(parser->getCurrentBufferedContent(), "2023-01-01 Line 1\n  Line 2");

    // Finish entry (start new one)
    auto res = parser->processLine("2023-01-02 Next Entry", 3, "intro.log");
    ASSERT_TRUE(res.has_value());
    
    // Check state after processing (now contains new entry)
    ASSERT_EQ(parser->getCurrentBufferedLineCount(), 1);
    ASSERT_EQ(parser->getCurrentBufferedContent(), "2023-01-02 Next Entry");
}

// Test new: Complete failure where parseLineInternal returns unexpected (regex mismatch)
TEST(LogParserErrorHandling, CompleteFailureActions) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2})\s+\[(\w+)\]\s+(.*)$)"; // Pattern expecting date, level, message
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional(1), {"%Y-%m-%d"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional(3), {}}
    };
    std::string nonMatchingLogLine = "This line does not match the pattern at all.";
    size_t lineNumber = 100;
    std::string sourceFile = "non_matching.log";

    // --- Test Warn action for complete failure ---
    auto warnParserResult = DefaultLogParser::create(pattern, mappings, {}, std::nullopt, std::nullopt, ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(warnParserResult.has_value()) << warnParserResult.error().message;
    std::unique_ptr<ILogParser> warnParser = std::move(warnParserResult.value());

    std::stringstream cerrBufferWarn;
    std::streambuf* oldCerrWarn = std::cerr.rdbuf(cerrBufferWarn.rdbuf());

    // Under the Warn action, a non-matching line does not produce std::unexpected:
    // parseLine returns a partial LogEntry (UNKNOWN level, the original line in the
    // message, and the parse error captured in parsingErrors) so the stream keeps going.
    Result<LogEntry> warnEntryResult = warnParser->parseLine(nonMatchingLogLine, lineNumber, sourceFile);
    std::cerr.rdbuf(oldCerrWarn); // Restore cerr
    ASSERT_TRUE(warnEntryResult.has_value()) << "Expected parseLine to return a partial LogEntry (not unexpected) under the Warn action.";

    // Verify the partial-entry contract. This was previously unchecked: the deeper
    // assertions here were disabled invalid code that called .error() on a LogEntry value.
    const LogEntry& warnEntry = warnEntryResult.value();
    EXPECT_EQ(warnEntry.level, LogLevel::UNKNOWN);
    EXPECT_NE(warnEntry.message.find("Parse failed (warn)"), std::string::npos);
    EXPECT_NE(warnEntry.message.find(nonMatchingLogLine), std::string::npos);
    ASSERT_TRUE(warnEntry.sourceLineNumber.has_value());
    EXPECT_EQ(warnEntry.sourceLineNumber.value(), lineNumber);
    EXPECT_EQ(warnEntry.sourceFile, sourceFile);
    ASSERT_FALSE(warnEntry.parsingErrors.empty());
    EXPECT_EQ(warnEntry.parsingErrors.front().code, Code::MalformedLogEntry);
    EXPECT_NE(warnEntry.parsingErrors.front().message.find("does not match log pattern"), std::string::npos);

    const std::string warnOutput = cerrBufferWarn.str();
    EXPECT_EQ(warnOutput, "Warning: Failed to parse line 100 in non_matching.log: " +
                          warnEntry.parsingErrors.front().message + "\n");
    EXPECT_NE(warnOutput.find(sourceFile), std::string::npos);
    EXPECT_NE(warnOutput.find(std::to_string(lineNumber)), std::string::npos);


    // --- Test Throw action for complete failure ---
    auto throwParserResult = DefaultLogParser::create(pattern, mappings, {}, std::nullopt, std::nullopt, ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(throwParserResult.has_value()) << throwParserResult.error().message;
    std::unique_ptr<ILogParser> throwParser = std::move(throwParserResult.value());

    auto throwEntryResult = throwParser->parseLine(nonMatchingLogLine, lineNumber, sourceFile);
    ASSERT_FALSE(throwEntryResult.has_value());
    ASSERT_EQ(throwEntryResult.error().code, Code::MalformedLogEntry);

    // --- Test Ignore action for complete failure ---
    auto ignoreParserResult = DefaultLogParser::create(pattern, mappings, {}, std::nullopt, std::nullopt, ParserErrorAction::Ignore, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(ignoreParserResult.has_value()) << ignoreParserResult.error().message;
    std::unique_ptr<ILogParser> ignoreParser = std::move(ignoreParserResult.value());

    std::stringstream cerrBufferIgnore;
    std::streambuf* oldCerrIgnore = std::cerr.rdbuf(cerrBufferIgnore.rdbuf());

    Result<LogEntry> ignoreEntryResult = ignoreParser->parseLine(nonMatchingLogLine, lineNumber, sourceFile);
    std::cerr.rdbuf(oldCerrIgnore); // Restore cerr
    ASSERT_TRUE(ignoreEntryResult.has_value()); // Should return a LogEntry
    LogEntry ignoreEntry = ignoreEntryResult.value();
    ASSERT_EQ(ignoreEntry.sourceLineNumber, lineNumber);
    ASSERT_EQ(ignoreEntry.sourceFile, sourceFile);
    ASSERT_EQ(ignoreEntry.level, LogLevel::UNKNOWN);
    ASSERT_EQ(ignoreEntry.message, "Parse ignored: " + nonMatchingLogLine);
    ASSERT_TRUE(ignoreEntry.hasParsingErrors());
    ASSERT_EQ(ignoreEntry.parsingErrors.size(), 1);
    ASSERT_EQ(ignoreEntry.parsingErrors[0].code, Code::MalformedLogEntry);
    ASSERT_EQ(cerrBufferIgnore.str().find("Warning (LogParser)"), std::string::npos); // No warning logged
    EXPECT_TRUE(cerrBufferIgnore.str().empty());
}

TEST(LogParserTest, TimestampUsesMappingFormatsWithFallbackAndSkipsBlankFirstFormat) {
    std::string pattern = R"(^\[([^\]]+)\] (\w+) (.*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), {"   ", "%d/%b/%Y:%H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional<size_t>(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(3), {}}
    };

    auto parserResult = DefaultLogParser::create(
        pattern, mappings, {}, std::nullopt, std::nullopt,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    auto customRes = parser->parseLine("[27/Oct/2023:10:00:00] ERROR boom", 1, "test.log");
    ASSERT_TRUE(customRes.has_value());
    ASSERT_TRUE(customRes->timestamp.has_value());
    EXPECT_EQ(Utils::formatTimestamp(*customRes->timestamp), "2023-10-27 10:00:00");
    EXPECT_EQ(customRes->level, LogLevel::ERROR);
    EXPECT_EQ(customRes->message, "boom");

    auto isoRes = parser->parseLine("[2023-10-27T10:00:00Z] INFO fallback", 2, "test.log");
    ASSERT_TRUE(isoRes.has_value());
    ASSERT_TRUE(isoRes->timestamp.has_value());
    EXPECT_EQ(isoRes->level, LogLevel::INFO);
    EXPECT_EQ(isoRes->message, "fallback");
}

TEST(LogParserTest, StructuredFieldSkipsBlankFirstFormat) {
    std::string pattern = R"(^LOG:\s*(.*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping(LogEntryField::STRUCTURED_FIELD, std::make_optional<size_t>(1),
                     std::vector<std::string>{"   \t ", "\v", "([\\w.-]+)\\s*:\\s*([^\\s,]+)"})
    };

    auto parserResult = DefaultLogParser::create(
        pattern, mappings, {}, std::nullopt, std::nullopt,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    auto res = parser->parseLine("LOG: user:alice, role:admin", 1, "test.log");
    ASSERT_TRUE(res.has_value());
    ASSERT_EQ(res->customFields.size(), 2u);
    EXPECT_EQ(res->customFields["user"], "alice");
    EXPECT_EQ(res->customFields["role"], "admin");
}

TEST(LogParserTest, StructuredPatternsStopAtTheFirstPairEvenWhenReplacingAKey) {
    for (bool reverse : {false, true}) {
        std::vector<std::string> formats{"(a)=..", "(x)?a=(..)", " ", "(a)=(.)", "(a)=.(.)"};
        if (reverse) std::swap(formats[3], formats[4]);
        auto parser = DefaultLogParser::create(
            R"((.*)\|(.*))", {{LogEntryField::STRUCTURED_FIELD, std::make_optional(1), formats},
                               {LogEntryField::STRUCTURED_FIELD, std::make_optional(2), formats}},
            {}, std::nullopt, true, ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
        ASSERT_TRUE(parser);
        const auto entry = (*parser)->parseLine("a=old|a=12", 1, "app.log");
        ASSERT_TRUE(entry);
        EXPECT_EQ(entry->customFields.at("a"), reverse ? "2" : "1");
        EXPECT_EQ(entry->structuredData, "a=12");
    }
}

TEST(LogParserTest, StructuredFieldWithEmptyFormatsKeepsOnlyItsPrecompiledPattern) {
    auto mapping = nlohmann::json::parse(
        R"json({"field":"structured_field","groupIndex":1,"formats":["(a)=(.)","(a):(.)"]})json").get<FieldMapping>();
    mapping.formats.clear();
    const auto precompiled = mapping.compileKvPattern();
    ASSERT_TRUE(precompiled);
    EXPECT_EQ(*precompiled, mapping.compiledKvPattern);
    auto parser = DefaultLogParser::create("(.*)", {mapping}, {}, std::nullopt, true,
        ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false);
    ASSERT_TRUE(parser);
    const auto first = (*parser)->parseLine("a=1", 1, "app.log");
    ASSERT_TRUE(first);
    EXPECT_EQ(first->customFields.at("a"), "1");
    const auto second = (*parser)->parseLine("a:2", 2, "app.log");
    ASSERT_TRUE(second);
    EXPECT_TRUE(second->customFields.empty());
}

TEST(LogParserTest, DefaultLevelIsUnknownWhenUnmapped) {
    LogEntry defaultEntry;
    EXPECT_EQ(defaultEntry.level, LogLevel::UNKNOWN);

    std::string pattern = R"(^(.*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(1), {}}
    };

    auto parserResult = DefaultLogParser::create(
        pattern, mappings, {}, std::nullopt, std::nullopt,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    auto res = parser->parseLine("plain message without level", 1, "test.log");
    ASSERT_TRUE(res.has_value());
    EXPECT_EQ(res->level, LogLevel::UNKNOWN);
    EXPECT_EQ(res->message, "plain message without level");
}

TEST(LogParserTest, WithoutStartPatternProcessesImmediatelyAndDoesNotBuffer) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): (.*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional<size_t>(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(3), {}}
    };
    auto parserResult = DefaultLogParser::create(
        pattern, mappings, {}, std::nullopt, std::nullopt,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value());
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    auto res1 = parser->processLine("2023-10-27 10:00:00 INFO: one", 1, "app.log");
    ASSERT_TRUE(res1.has_value());
    ASSERT_TRUE(res1->has_value());
    EXPECT_EQ(res1->value().message, "one");
    EXPECT_EQ(parser->getCurrentBufferedLineCount(), 0u);

    auto res2 = parser->processLine("garbage", 2, "app.log");
    ASSERT_TRUE(res2.has_value());
    ASSERT_FALSE(res2->has_value());
    EXPECT_EQ(res2->error().code, Code::MalformedLogEntry);
    EXPECT_EQ(res2->error().jsonPath, "2");
    EXPECT_TRUE(parser->flushRemaining().empty());
}

TEST(LogParserTest, AnEmptyStartPatternMeansNone) {
    auto parser = DefaultLogParser::create("(.*)", {FieldMapping{LogEntryField::MESSAGE, std::optional<size_t>(1)}}, {}, "", std::nullopt,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false).value();
    const auto entry = parser->processLine("one", 1, "app.log");
    ASSERT_TRUE(entry && *entry);
    EXPECT_EQ((**entry).message, "one");
}

TEST(LogParserTest, MultiLineDefaultDotStarAppendsContinuationsAndFlushReturnsError) {
    std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): (.*)$)";
    std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional<size_t>(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(3), {}},
        FieldMapping{"first", 3}
    };
    auto parserResult = DefaultLogParser::create(
        pattern, mappings, {}, std::make_optional<std::string>(R"(^\d{4}-)"), std::nullopt,
        ParserErrorAction::Ignore, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value());
    std::unique_ptr<ILogParser> parser = std::move(parserResult.value());

    EXPECT_FALSE(parser->processLine("2023-10-27 10:00:00 ERROR: boom", 1, "app.log").has_value());
    EXPECT_FALSE(parser->processLine("  at foo()", 2, "app.log").has_value());
    auto res3 = parser->processLine("2023-bad-start", 3, "app.log");
    ASSERT_TRUE(res3.has_value());
    ASSERT_TRUE(res3->has_value());
    EXPECT_EQ(res3->value().level, LogLevel::ERROR);
    EXPECT_EQ(res3->value().message, "boom\n  at foo()");
    EXPECT_EQ(res3->value().customFields.at("first"), "boom");
    EXPECT_EQ(res3->value().sourceLineNumber, 1u);

    auto flushed = parser->flushRemaining();
    ASSERT_EQ(flushed.size(), 1u);
    ASSERT_FALSE(flushed[0].has_value());
    EXPECT_EQ(flushed[0].error().code, Code::MalformedLogEntry);
    EXPECT_EQ(flushed[0].error().jsonPath, "3");
}

TEST(LogParserTest, ContinuationLinesAreTheMessageWhenNoGroupIsMappedToIt) {
    auto parser = DefaultLogParser::create(R"(^(\w+) web$)", {{LogEntryField::LEVEL, std::make_optional(1)}},
                                           {}, "^[A-Z]", true, ParserErrorAction::Ignore, 1024, true);
    ASSERT_TRUE(parser);
    EXPECT_FALSE((*parser)->processLine("ERROR web", 1, "app.log"));
    EXPECT_FALSE((*parser)->processLine("  cause=timeout", 2, "app.log"));
    const auto entries = (*parser)->flushRemaining();
    ASSERT_EQ(entries.size(), 1u);
    ASSERT_TRUE(entries.front());
    EXPECT_EQ(entries.front()->message, "\n  cause=timeout");
    EXPECT_EQ(entries.front()->customFields.at("cause"), "timeout");
}

TEST(LogParserTest, NamedCapturesWinInMappingOrderOverMessagePairs) {
    for (bool messageFirst : {false, true}) {
        SCOPED_TRACE(messageFirst);
        std::vector<FieldMapping> mappings{{"a", 3}, {"a", 2}, {"a", 4}};
        mappings.insert(messageFirst ? mappings.begin() : mappings.end(),
                        FieldMapping{LogEntryField::MESSAGE, std::make_optional(1)});
        auto parser = DefaultLogParser::create(
            R"((.*)\|(\d)\|(\d)(?:\|(\d*))?)", mappings, {}, std::nullopt, true,
            ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
        ASSERT_TRUE(parser);
        const auto entry = (*parser)->parseLine("a=1 b=old b=new|2|3", 1, "app.log");
        ASSERT_TRUE(entry);
        EXPECT_EQ(entry->customFields.at("a"), "2");
        EXPECT_EQ(entry->customFields.at("b"), "new");

        const auto empty = (*parser)->parseLine("a=1|2|3|", 2, "app.log");
        ASSERT_TRUE(empty);
        EXPECT_EQ(empty->customFields.at("a"), "");
    }
}

TEST(LogParserTest, ContinuationsRespectOnlyParticipatingNamedCaptures) {
    auto parser = DefaultLogParser::create(
        R"(^X ([^|\n]*)(?:\|(\d))?$)", {{LogEntryField::MESSAGE, std::make_optional(1)}, {"a", 2}},
        {}, "^X ", true, ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
    ASSERT_TRUE(parser);
    std::istringstream input("X a=1 b=old|2\n a=3 b=new\nX a=1\n a=4\n");
    std::vector<LogEntry> entries;
    (*parser)->processStream(input, [&](Result<LogEntry> result) {
        ASSERT_TRUE(result);
        entries.push_back(std::move(*result));
    }, "app.log");
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].customFields.at("a"), "2");
    EXPECT_EQ(entries[0].customFields.at("b"), "new");
    EXPECT_EQ(entries[1].customFields.at("a"), "4");
}

TEST(LogParserTest, MessagePairsIncludeContinuationsAndUseLastValue) {
    for (const bool enabled : {true, false}) {
        SCOPED_TRACE(enabled);
        auto parser = DefaultLogParser::create(
            R"(^\d{4}-\S+ ERROR: (.*)$)", {{LogEntryField::MESSAGE, std::make_optional(1)}},
            {}, R"(^\d{4}-)", true, ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, enabled);
        ASSERT_TRUE(parser);
        std::istringstream input(
            "2026-01-01 ERROR: req failed a=1 status=400\n"
            "  user=alice status=500\n"
            "  detail='not found'\n"
            "2026-01-02 ERROR: next a=2\n");
        std::vector<LogEntry> entries;
        (*parser)->processStream(input, [&](Result<LogEntry> result) {
            ASSERT_TRUE(result);
            entries.push_back(std::move(*result));
        }, "app.log");
        ASSERT_EQ(entries.size(), 2u);
        EXPECT_EQ(entries[0].message, "req failed a=1 status=400\n  user=alice status=500\n  detail='not found'");
        EXPECT_EQ(entries[1].message, "next a=2");
        if (enabled) {
            EXPECT_EQ(entries[0].customFields, (std::map<std::string, std::string>{
                {"a", "1"}, {"user", "alice"}, {"status", "500"}, {"detail", "not found"}}));
            EXPECT_EQ(entries[1].customFields, (std::map<std::string, std::string>{{"a", "2"}}));
        } else {
            EXPECT_TRUE(entries[0].customFields.empty());
            EXPECT_TRUE(entries[1].customFields.empty());
        }
    }
}

TEST(LogParserTest, ContinuationsAreReadTogetherWithTheMessage) {
    const auto read = [](std::string pattern, std::vector<FieldMapping> mappings, const std::string& text) {
        auto parser = DefaultLogParser::create(std::move(pattern), std::move(mappings), {}, "^X ", true,
                                               ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, true);
        std::istringstream input(text);
        LogEntry entry;
        parser.value()->processStream(input, [&](Result<LogEntry> result) { entry = std::move(result).value(); }, "app.log");
        return entry;
    };
    using Fields = std::map<std::string, std::string>;
    const FieldMapping message{LogEntryField::MESSAGE, std::make_optional<size_t>(1)};

    // A quoted value can end on a later line, and its text holds no pair of its own.
    const auto quoted = read("^X (.*)$", {message}, "X note=\"line1\nuser=fake\" real=ok\n");
    EXPECT_EQ(quoted.message, "note=\"line1\nuser=fake\" real=ok");
    EXPECT_EQ(quoted.customFields, (Fields{{"note", "line1\nuser=fake"}, {"real", "ok"}}));

    // The pairs of a mapped field win over every pair of the message, wherever the mapping stands.
    const FieldMapping structured{LogEntryField::STRUCTURED_FIELD, std::make_optional<size_t>(2), {R"((\w+)=(\w+))"}};
    for (const auto& mappings : {std::vector{message, structured}, std::vector{structured, message}}) {
        const auto mapped = read(R"(^X (.*)\|(.*)$)", mappings, "X k=message m=1|k=field\n k=later\n");
        EXPECT_EQ(mapped.message, "k=message m=1\n k=later");
        EXPECT_EQ(mapped.customFields, (Fields{{"k", "field"}, {"m", "1"}}));
    }

    // Without a message mapping the later lines are still kept.
    const auto unmapped = read("^X (.*)$", {{"first", 1}}, "X a\n b=2\n");
    EXPECT_EQ(unmapped.message, "\n b=2");
    EXPECT_EQ(unmapped.customFields, (Fields{{"b", "2"}, {"first", "a"}}));
}

TEST(LogParserTest, ClonedParserProducesSameEntries) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    const std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([a-z]+): ([^|]+) \| ([\s\S]*)$)";
    const std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional<size_t>(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(3), {}},
        FieldMapping{LogEntryField::STRUCTURED_FIELD, std::make_optional<size_t>(4),
                     {R"kv(([\w.-]+)\s*=\s*(?:"([^"]*)"|([^\s,]+)))kv"}}
    };
    const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> customLevels = {
        {"NOTICE", LogLevel::INFO}
    };
    const std::optional<std::string> startPattern = R"(^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})";

    auto parserResult = DefaultLogParser::create(
        pattern, mappings, customLevels, startPattern, /*caseSensitive=*/false,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;
    std::unique_ptr<ILogParser> original = std::move(*parserResult);
    std::unique_ptr<ILogParser> cloned = original->clone();
    ASSERT_NE(cloned, nullptr);

    const std::string input =
        "2023-10-27 10:00:00 NOTICE: started | user=\"alice\", retries=2\n"
        "  detail=continued\n"
        "2023-10-27 10:00:01 ERROR: failed | code=500\n";

    auto parseAll = [&](ILogParser& parser) {
        std::vector<LogEntry> entries;
        std::istringstream iss(input);
        parser.processStream(iss, [&](Result<LogEntry> res) {
            ASSERT_TRUE(res.has_value()) << res.error().message;
            entries.push_back(std::move(*res));
        }, "clone_test.log");
        return entries;
    };

    const auto origEntries = parseAll(*original);
    const auto clonedEntries = parseAll(*cloned);
    ASSERT_EQ(origEntries.size(), 2u);
    EXPECT_EQ(clonedEntries, origEntries);
    EXPECT_EQ(clonedEntries[0].level, LogLevel::INFO);
    EXPECT_EQ(clonedEntries[0].customFields.at("user"), "alice");
    EXPECT_EQ(clonedEntries[0].customFields.at("retries"), "2");
    EXPECT_EQ(clonedEntries[0].customFields.at("detail"), "continued");
    EXPECT_EQ(clonedEntries[1].level, LogLevel::ERROR);
    EXPECT_EQ(clonedEntries[1].customFields.at("code"), "500");
}

TEST(LogParserTest, StreamAfterAnExceptionInTheCallbackStartsEmpty) {
    const LogAnalyzerSettings settings;
    std::vector<std::string> warnings;
    auto parser = DefaultLogParser::create(settings.lineParsePattern, settings.fieldMappings, {}, R"(^\d{4}-)", true,
                                           ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false,
                                           [&](const std::string& warning) { warnings.push_back(warning); });
    ASSERT_TRUE(parser) << parser.error().message;
    std::istringstream first("2026-01-01 10:00:00 INFO: a\n2026-01-01 10:00:01 OTHER: b\n2026-01-01 10:00:02 INFO: c\n");
    EXPECT_THROW((*parser)->processStream(first, [](const auto&) { throw std::runtime_error("enough"); }, "first.log"), std::runtime_error);
    EXPECT_TRUE(warnings.empty());
    EXPECT_TRUE((*parser)->getCurrentBufferedContent().empty());

    std::istringstream second("2026-01-02 10:00:00 INFO: d\n");
    std::vector<std::string> messages;
    (*parser)->processStream(second, [&](const auto& entry) { messages.push_back(entry.value().message); }, "second.log");
    EXPECT_EQ(messages, std::vector<std::string>{"d"});
}

TEST(LogParserTest, AcceptedBlankLinesCanStillHaveFieldErrors) {
    for (const char* start : {"", "^X"}) {
        SCOPED_TRACE(start);
        auto parser = DefaultLogParser::create("^(\\w*)$", {{LogEntryField::LEVEL, std::make_optional(1)}}, {}, start, true,
                                               ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false);
        ASSERT_TRUE(parser) << parser.error().message;
        const auto errors = [&](const std::string& text) {
            std::istringstream input(text);
            std::vector<std::string> messages;
            (*parser)->processStream(input, [&](const auto& entry) { messages.push_back(entry ? "no error" : entry.error().message); }, "app.log");
            return messages;
        };
        EXPECT_EQ(errors(" \n"), std::vector<std::string>{});
        EXPECT_EQ(errors("\n \n"), std::vector<std::string>{"Unknown log level:  (Line: 1)"});
    }
}

TEST(LogParserTest, ReadErrorsReachTheCallbackOfProcessStream) {
    // Breaks off like a failing device.
    struct BrokenBuffer : std::stringbuf {
        using std::stringbuf::stringbuf;
        int_type underflow() override {
            const auto next = std::stringbuf::underflow();
            if (traits_type::eq_int_type(next, traits_type::eof())) throw std::runtime_error("read error");
            return next;
        }
    };
    const LogAnalyzerSettings settings;
    auto text = DefaultLogParser::create(settings.lineParsePattern, settings.fieldMappings, {}, R"(^\d{4}-)", true,
                                         ParserErrorAction::Ignore, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(text) << text.error().message;
    JsonLogParser json({}, ParserErrorAction::Ignore);
    const auto check = [](ILogParser& parser, const std::string& input) {
        BrokenBuffer buffer(input);
        std::istream stream(&buffer);
        std::vector<Result<LogEntry>> results;
        parser.processStream(stream, [&](Result<LogEntry> result) { results.push_back(std::move(result)); }, "app.log");
        ASSERT_EQ(results.size(), 2u);
        ASSERT_TRUE(results[0]) << results[0].error().message;
        EXPECT_EQ(results[0]->message, "first");
        ASSERT_FALSE(results[1]);
        EXPECT_EQ(results[1].error().code, Code::FileNotReadable);
    };
    check(**text, "2026-01-01 10:00:00 INFO: first\n2026-01-01 10:00:01 INFO: cut\n more");
    check(json, "{\"message\":\"first\"}\n{\"message\":");
}

TEST(LogParserTest, ChangedStructuredFormatIsUsedAfterLoadingTheMapping) {
    auto mapping = nlohmann::json::parse(
        R"json({"field": "STRUCTURED_FIELD", "groupIndex": 1, "formats": ["(a)=(.*)"]})json").get<FieldMapping>();
    mapping.formats = {"(b)=(.*)"};

    auto parser = DefaultLogParser::create(
        "^(.*)$", {mapping}, {}, std::nullopt, true,
        ParserErrorAction::Warn, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parser.has_value()) << parser.error().message;
    const auto entry = (*parser)->parseLine("b=1", 1, "app.log");
    ASSERT_TRUE(entry.has_value()) << entry.error().message;
    EXPECT_EQ(entry->customFields, (std::map<std::string, std::string>{{"b", "1"}}));
}

TEST(LogParserTest, ParseLineHandlesSubSliceStringViewWithoutNullTermination) {
    ::setenv("TZ", "UTC0", 1);
    ::tzset();
    const std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): (.*)$)";
    const std::vector<FieldMapping> mappings = {
        FieldMapping{LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), {"%Y-%m-%d %H:%M:%S"}},
        FieldMapping{LogEntryField::LEVEL, std::make_optional<size_t>(2), {}},
        FieldMapping{LogEntryField::MESSAGE, std::make_optional<size_t>(3), {}}
    };
    auto parserResult = DefaultLogParser::create(
        pattern, mappings, {}, std::nullopt, true,
        ParserErrorAction::Throw, DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE, false, std::nullopt);
    ASSERT_TRUE(parserResult.has_value()) << parserResult.error().message;

    const std::string buffer = "PREFIX|2023-10-27 10:00:00 INFO: sliced message|SUFFIX";
    const std::string_view slice(buffer.data() + 7, 40);
    auto result = (*parserResult)->parseLine(slice, 1, "slice.log");
    ASSERT_TRUE(result.has_value()) << result.error().message;
    EXPECT_EQ(result->level, LogLevel::INFO);
    EXPECT_EQ(result->message, "sliced message");
}

TEST(LogParserTest, MessageKvParsingSingleArgOverloadRemainsAddressable) {
    auto parser = DefaultLogParser::create(LogAnalyzerSettings{}).value();
    void (DefaultLogParser::*toggle)(bool) = &DefaultLogParser::setMessageKvParsing;
    (parser.get()->*toggle)(false);
    const auto off = parser->parseLine("2026-12-29 13:07:05 INFO: a=1", 1, "app.log");
    ASSERT_TRUE(off);
    EXPECT_TRUE(off->customFields.empty());
    (parser.get()->*toggle)(true);
    const auto on = parser->parseLine("2026-12-29 13:07:05 INFO: a=1", 2, "app.log");
    ASSERT_TRUE(on);
    EXPECT_EQ(on->customFields.at("a"), "1");
}
