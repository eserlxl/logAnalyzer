// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "cli_helper.h"
#include "filter/types.h"
#include "core/log/types.h" // For LogLevel
#include "utils/time.h" // For Utils::parseTime
#include <limits>

using namespace filter;

TEST_F(CLIConfigTest, ParseLogLevel) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--level", "INFO"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(options.filterLevels.size(), 1);
    ASSERT_EQ(options.filterLevels[0], LogLevel::INFO);
}

TEST_F(CLIConfigTest, ParseMultipleLogLevels) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--level", "INFO", "--level", "DEBUG"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_EQ(options.filterLevels.size(), 2);
    ASSERT_EQ(options.filterLevels[0], LogLevel::INFO);
    ASSERT_EQ(options.filterLevels[1], LogLevel::DEBUG);
}

TEST_F(CLIConfigTest, FilterKeyword) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--keyword", "error"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_EQ(options.filterKeywords.size(), 1);
    ASSERT_EQ(options.filterKeywords[0], "error");
}

TEST_F(CLIConfigTest, FilterMultipleKeywords) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--keyword", "error", "--keyword", "warn"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_EQ(options.filterKeywords.size(), 2);
    ASSERT_EQ(options.filterKeywords[0], "error");
    ASSERT_EQ(options.filterKeywords[1], "warn");
}

TEST_F(CLIConfigTest, ExcludeKeyword) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--exclude-keyword", "debug"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_EQ(options.excludeKeywords.size(), 1);
    ASSERT_EQ(options.excludeKeywords[0], "debug");
}

TEST_F(CLIConfigTest, KeywordCaseSensitive) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--keyword", "error", "--case-sensitive"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.keywordCaseSensitive);
}

TEST_F(CLIConfigTest, FilterRegex) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--regex", ".*ERROR.*"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_EQ(options.regexPatterns.size(), 1);
    ASSERT_EQ(options.regexPatterns[0], ".*ERROR.*");
}

TEST_F(CLIConfigTest, ExcludeRegex) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--exclude-regex", ".*DEBUG.*"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_EQ(options.excludeRegexPatterns.size(), 1);
    ASSERT_EQ(options.excludeRegexPatterns[0], ".*DEBUG.*");
}

TEST_F(CLIConfigTest, FilterLogic) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--logic", "OR"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.filterLogic.has_value());
    ASSERT_EQ(options.filterLogic.value(), FilterLogicalOperator::OR);
}

TEST_F(CLIConfigTest, ComplexFilterExpression) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--expression", "level == INFO AND message contains 'user'"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(options.complexFilterExpression, "level == INFO AND message contains 'user'");
}

TEST_F(CLIConfigTest, FilterStartTimeISO) {
    std::string time_str = "2023-01-01 10:00:00";
    auto expectedTime = Utils::parseTime(time_str).value();
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--start", time_str});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.startTime.has_value());
    ASSERT_EQ(options.startTime.value(), expectedTime);
}

TEST_F(CLIConfigTest, FilterEndTimeRelative) {
    std::string time_str = "1 hour ago";
    const auto before = std::chrono::system_clock::now();
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--end", time_str});
    const auto after = std::chrono::system_clock::now();
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.endTime.has_value());
    EXPECT_GE(*options.endTime, before - std::chrono::hours(1));
    EXPECT_LE(*options.endTime, after - std::chrono::hours(1));
}

TEST_F(CLIConfigTest, FilterDurationWithStartTime) {
    std::string start_time_str = "2023-01-01 00:00:00";
    std::string duration_str = "1h";
    auto expectedStartTime = Utils::parseTime(start_time_str).value();
    auto expectedEndTime = expectedStartTime + std::chrono::hours(1);

    auto result = parse({"log_analyzer", "dummy_log_file.log", "--start", start_time_str, "--duration", duration_str});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    
    ASSERT_TRUE(options.startTime.has_value());
    ASSERT_EQ(options.startTime.value(), expectedStartTime);
    ASSERT_TRUE(options.endTime.has_value());
    ASSERT_EQ(options.endTime.value(), expectedEndTime);
}

TEST_F(CLIConfigTest, FilterDurationWithEndTime) {
    std::string end_time_str = "2023-01-01 12:00:00";
    std::string duration_str = "2h";
    auto expectedEndTime = Utils::parseTime(end_time_str).value();
    auto expectedStartTime = expectedEndTime - std::chrono::hours(2);

    auto result = parse({"log_analyzer", "dummy_log_file.log", "--end", end_time_str, "--duration", duration_str});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;

    ASSERT_TRUE(options.startTime.has_value());
    ASSERT_EQ(options.startTime.value(), expectedStartTime);
    ASSERT_TRUE(options.endTime.has_value());
    ASSERT_EQ(options.endTime.value(), expectedEndTime);
}

TEST_F(CLIConfigTest, LogLevelCaseInsensitivity) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--level", "debug", "--level", "WARNING"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_EQ(options.filterLevels.size(), 2);
    ASSERT_EQ(options.filterLevels[0], LogLevel::DEBUG);
    ASSERT_EQ(options.filterLevels[1], LogLevel::WARNING);
}

TEST_F(CLIConfigTest, CustomLogLevelMapping) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--map-level", "CRITICAL=FATAL", "--map-level", "VERBOSE=DEBUG"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.customLogLevelMappings.size(), 2);
    ASSERT_EQ(settings.customLogLevelMappings.at("CRITICAL"), LogLevel::FATAL);
    ASSERT_EQ(settings.customLogLevelMappings.at("VERBOSE"), LogLevel::DEBUG);
    EXPECT_FALSE(parse({"log_analyzer", "dummy_log_file.log", "--map-level", "NOTICE=WARNNING"}).has_value());
}

TEST_F(CLIConfigTest, CustomLogLevelMappingTrimsWhitespace) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--map-level", "  CRITICAL  =  fatal  "});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.customLogLevelMappings.size(), 1);
    ASSERT_EQ(settings.customLogLevelMappings.at("CRITICAL"), LogLevel::FATAL);
}

TEST_F(CLIConfigTest, OnlyAnExplicitEmptyLevelNameCanBeMapped) {
    const auto result = parse({"log_analyzer", "dummy_log_file.log", "--map-level", "=info"});
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().first.customLogLevelMappings.at(""), LogLevel::INFO);
    for (const auto* mapping : {" =INFO", "=", "WRN="}) {
        EXPECT_FALSE(parse({"log_analyzer", "dummy_log_file.log", "--map-level", mapping}).has_value()) << mapping;
    }
}

TEST_F(CLIConfigTest, LimitOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--limit", "2"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.limit.has_value());
    ASSERT_EQ(*options.limit, 2u);
}

TEST_F(CLIConfigTest, OffsetOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--offset", "5"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.offset.has_value());
    ASSERT_EQ(*options.offset, 5u);
}

TEST_F(CLIConfigTest, OffsetZeroIsValid) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--offset", "0"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.offset.has_value());
    ASSERT_EQ(*options.offset, 0u);
}

TEST_F(CLIConfigTest, LastConflictsWithOtherPagingOptions) {
    for (const std::string option : {"--limit", "--offset"}) {
        SCOPED_TRACE(option);
        const auto result = parse({"log_analyzer", "-", "--last", "2", option, option == "--offset" ? "0" : "1"});
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, Code::InvalidCLIOption);
        EXPECT_TRUE(result.error().message.contains("--last")) << result.error().message;
        EXPECT_TRUE(result.error().message.contains(option)) << result.error().message;
    }
}

TEST_F(CLIConfigTest, PageSizesUseWholeDecimalTokens) {
    const auto padded = parse({"log_analyzer", "-", "--limit=08", "--offset", "010"});
    ASSERT_TRUE(padded) << padded.error().message;
    EXPECT_EQ(padded->second.limit, 8u);
    EXPECT_EQ(padded->second.offset, 10u);

    const auto maximum = std::to_string(std::numeric_limits<std::size_t>::max());
    const auto bounds = parse({"log_analyzer", "-", "--limit", maximum, "--offset", "000"});
    ASSERT_TRUE(bounds) << bounds.error().message;
    EXPECT_EQ(bounds->second.limit, std::numeric_limits<std::size_t>::max());
    EXPECT_EQ(bounds->second.offset, 0u);
    EXPECT_FALSE(parse({"log_analyzer", "-", "--limit", "000"}));
    EXPECT_FALSE(parse({"log_analyzer", "-", "--last", "0"}));
    for (const auto* option : {"--limit", "--offset", "--last"}) {
        SCOPED_TRACE(option);
        for (const auto* value : {"-1", " -1", "+1 ", "1 ", "2x", "0x10", "1.5"}) {
            EXPECT_FALSE(parse({"log_analyzer", "-", option, value})) << value;
        }
        EXPECT_FALSE(parse({"log_analyzer", "-", option, maximum + "0"}));
    }
}

TEST_F(CLIConfigTest, WholeNumberOptionsAcceptOneLeadingPlus) {
    const auto result = parse({"log_analyzer", "-", "--stream", "--offset", "+1", "--limit", "+1",
                               "--stats-interval", "+1", "--top-n", "+1", "--stats", "top_messages"});
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_EQ(result->second.offset, 1u);
    EXPECT_EQ(result->second.limit, 1u);
    EXPECT_EQ(result->second.statsInterval, 1u);
    EXPECT_EQ(result->second.topMessagesCount, 1);
    ASSERT_EQ(result->first.statisticConfigs.size(), 1u);
    EXPECT_EQ(result->first.statisticConfigs[0].params.at("top_n"), "1");

    const auto padded = parse({"log_analyzer", "dummy_log_file.log", "--offset=+0", "--limit=+010",
                               "--stats-window", "+010", "--find-gaps", "+08", "--tail", "--tail-interval=+08"});
    ASSERT_TRUE(padded) << padded.error().message;
    EXPECT_EQ(padded->second.offset, 0u);
    EXPECT_EQ(padded->second.limit, 10u);
    ASSERT_EQ(padded->first.statisticConfigs.size(), 2u);
    EXPECT_EQ(padded->first.statisticConfigs[0].type, StatisticType::TIME_BUCKET_HISTOGRAM);
    EXPECT_EQ(padded->first.statisticConfigs[0].params.at("bucket"), "10");
    EXPECT_EQ(padded->first.statisticConfigs[1].type, StatisticType::FIND_GAPS);
    EXPECT_EQ(padded->first.statisticConfigs[1].params.at("threshold_ms"), "8");
    EXPECT_TRUE(padded->second.tailMode);
}

TEST_F(CLIConfigTest, LeadingPlusPreservesIntegerRangesAndErrorText) {
    for (const std::string option : {"--offset", "--limit", "--last", "--stats-interval", "--top-n"}) {
        SCOPED_TRACE(option);
        const auto maximum = option == "--top-n" ? std::to_string(std::numeric_limits<int>::max())
                                                 : std::to_string(std::numeric_limits<std::size_t>::max());
        const auto range = (option == "--offset" ? "[0 - " : "[1 - ") + maximum + "]";
        EXPECT_TRUE(parse({"log_analyzer", "-", option, "+" + maximum}));
        const std::string invalid[] = {"+", "++1", "+-1", "-1", "+ 1", "+1x", "+0", "+" + maximum + "0"};
        for (const auto& value : invalid) {
            if (option == "--offset" && value == "+0") continue;
            SCOPED_TRACE(value);
            const auto bad = parse({"log_analyzer", "-", option, value});
            ASSERT_FALSE(bad);
            EXPECT_EQ(bad.error().code, Code::InvalidCLIOption);
            EXPECT_EQ(bad.error().message, option + ": Value " + value + " not in range " + range +
                      "\nRun with --help for more information.\n");
        }
    }
}

TEST_F(CLIConfigTest, OffsetLargeValueAccepted) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--offset", "9999999"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.offset.has_value());
    ASSERT_EQ(*options.offset, 9999999u);
}

TEST_F(CLIConfigTest, SinceOption) {
    using namespace std::chrono;
    for (const auto& [text, delta] : {std::pair{"1h", duration_cast<microseconds>(1h)},
                                      std::pair{"350ms", duration_cast<microseconds>(350ms)},
                                      std::pair{"1w", duration_cast<microseconds>(weeks(1))},
                                      std::pair{"1us", 1us}}) {
        SCOPED_TRACE(text);
        const auto before = system_clock::now();
        const auto result = parse({"log_analyzer", "dummy_log_file.log", "--since", text});
        const auto after = system_clock::now();
        ASSERT_TRUE(result.has_value()) << result.error().toString();
        const auto& options = result.value().second;
        ASSERT_TRUE(options.startTime.has_value());
        EXPECT_GE(*options.startTime, before - delta);
        EXPECT_LE(*options.startTime, after - delta);
    }
}

TEST_F(CLIConfigTest, SinceConflictsWithStart) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--since", "1h", "--start", "2023-01-01 00:00:00"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, DurationUsesSinceAsTheStartTime) {
    const auto before = std::chrono::system_clock::now();
    const auto result = parse({"log_analyzer", "dummy_log_file.log", "--since", "2h", "--duration", "30m"});
    const auto after = std::chrono::system_clock::now();
    ASSERT_TRUE(result) << result.error().toString();
    const auto& options = result->second;
    ASSERT_TRUE(options.startTime.has_value());
    ASSERT_TRUE(options.endTime.has_value());
    EXPECT_GE(*options.startTime, before - std::chrono::hours(2));
    EXPECT_LE(*options.startTime, after - std::chrono::hours(2));
    EXPECT_EQ(*options.endTime - *options.startTime, std::chrono::minutes(30));
}

TEST_F(CLIConfigTest, SinceInvalidFormat) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--since", "notaduration"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, SinceWithEndTime) {
    std::string end_time_str = "2023-01-01 12:00:00";
    auto expectedEndTime = Utils::parseTime(end_time_str).value();

    const auto before = std::chrono::system_clock::now();
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--since", "1h", "--end", end_time_str});
    const auto after = std::chrono::system_clock::now();
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.startTime.has_value());
    EXPECT_GE(*options.startTime, before - std::chrono::hours(1));
    EXPECT_LE(*options.startTime, after - std::chrono::hours(1));
    ASSERT_TRUE(options.endTime.has_value());
    ASSERT_EQ(options.endTime.value(), expectedEndTime);
}

TEST_F(CLIConfigTest, DedupFieldOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--dedup-field", "session_id"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_EQ(options.dedupField, "session_id");
    EXPECT_TRUE(options.additionalDedupFields.empty());
}

TEST_F(CLIConfigTest, RepeatedDedupFieldsPreserveOrderAndConsumeOneValueEach) {
    const auto result = parse({"log_analyzer", "--dedup-field", "host", "--dedup-field=req",
                               "--dedup-field", "custom.User", "dummy_log_file.log"});
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_EQ(result->second.dedupField, "host");
    EXPECT_EQ(result->second.additionalDedupFields, (std::vector<std::string>{"req", "custom.User"}));
    EXPECT_EQ(result->second.filePaths, (std::vector<std::string>{"dummy_log_file.log"}));
    EXPECT_FALSE(parse({"log_analyzer", "-", "--dedup-field", "host", "--dedup-field", ""}));
}

TEST_F(CLIConfigTest, MinLevel) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--min-level", "WARNING"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.minLogLevel.has_value());
    ASSERT_EQ(options.minLogLevel.value(), LogLevel::WARNING);
}

TEST_F(CLIConfigTest, MinLevelCaseInsensitive) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--min-level", "warning"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.minLogLevel.has_value());
    ASSERT_EQ(options.minLogLevel.value(), LogLevel::WARNING);
}

TEST_F(CLIConfigTest, MaxLevel) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--max-level", "WARNING"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.maxLogLevel.has_value());
    ASSERT_EQ(options.maxLogLevel.value(), LogLevel::WARNING);
}

TEST_F(CLIConfigTest, MaxLevelCaseInsensitive) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--max-level", "warning"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.maxLogLevel.has_value());
    ASSERT_EQ(options.maxLogLevel.value(), LogLevel::WARNING);
}

TEST_F(CLIConfigTest, MinLevelInvalid) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--min-level", "INVALID"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, MaxLevelInvalid) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--max-level", "INVALID"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, MinLevelMaxLevelRange) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--min-level", "INFO", "--max-level", "WARNING"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.minLogLevel.has_value());
    ASSERT_EQ(options.minLogLevel.value(), LogLevel::INFO);
    ASSERT_TRUE(options.maxLogLevel.has_value());
    ASSERT_EQ(options.maxLogLevel.value(), LogLevel::WARNING);
}
