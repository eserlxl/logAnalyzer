// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "cli_helper.h"
#include "analyzer/core.h"
#include "filter/types.h"
#include "utils/time.h"
#include <limits>

using filter::SortOrder;

TEST_F(CLIConfigTest, EnabledStatistics) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "unique_messages", "--stats", "top_messages:5"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second; 
    ASSERT_EQ(options.enabledStatistics.size(), 2);
    ASSERT_EQ(options.enabledStatistics[0], "unique_messages");
    ASSERT_EQ(options.enabledStatistics[1], "top_messages:5");
}

TEST_F(CLIConfigTest, TopMessagesBareName) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "top_messages"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TOP_MESSAGES);
    ASSERT_FALSE(settings.statisticConfigs[0].params.contains("top_n"));
}

TEST_F(CLIConfigTest, LegacyTopMessagesWithWhitespaceValue) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "top_messages: 7 "});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TOP_MESSAGES);
    ASSERT_EQ(settings.statisticConfigs[0].params.at("top_n"), "7");
}

TEST_F(CLIConfigTest, LegacyTopMessagesCaseInsensitivePrefix) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "TOP_MESSAGES:9"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TOP_MESSAGES);
    ASSERT_EQ(settings.statisticConfigs[0].params.at("top_n"), "9");
}

TEST_F(CLIConfigTest, StatisticConfigWithWhitespace) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", " type = top_messages , top_n = 7 "});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(options.enabledStatistics.size(), 1);
    ASSERT_EQ(settings.statisticConfigs.size(), 1);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TOP_MESSAGES);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("top_n"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("top_n"), "7");
}

TEST_F(CLIConfigTest, StatisticConfigKeysAreCaseInsensitive) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", " TYPE = TOP_MESSAGES , TOP_N = 7 "});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TOP_MESSAGES);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("top_n"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("top_n"), "7");
}

TEST_F(CLIConfigTest, StatisticConfigRejectsUnknownBareToken) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "type=top_messages,bogus"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, StatisticConfigRejectsEmptyParamKey) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "type=top_messages,=7"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, StatisticConfigRejectsDuplicateTypeDeclaration) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "type=top_messages,entry_rate"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, StatisticConfigRejectsInvalidLegacyTopMessagesValue) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "top_messages:not_a_number"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, TopMessagesCount) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "top_messages", "--top-n", "20"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(options.topMessagesCount, 20);
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].params.at("top_n"), "20");
}

TEST_F(CLIConfigTest, ExplicitTopNIsRecordedEvenWithoutCommandLineCollectors) {
    const auto implicit = parse({"log_analyzer", "-", "--config", "app.json"});
    ASSERT_TRUE(implicit) << implicit.error().message;
    EXPECT_FALSE(implicit->second.topMessagesCountSpecified);

    const auto explicitDefault = parse({"log_analyzer", "-", "--config", "app.json", "--top-n=10"});
    ASSERT_TRUE(explicitDefault) << explicitDefault.error().message;
    EXPECT_TRUE(explicitDefault->second.topMessagesCountSpecified);
    EXPECT_TRUE(explicitDefault->first.statisticConfigs.empty());
}

TEST_F(CLIConfigTest, TopNOnlyFillsMissingTopMessageSizes) {
    const auto result = parse({"log_analyzer", "-", "--top-n", "1", "--stats", "top_messages:2",
                               "--stats", "top_messages", "--stats", "unique_messages"});
    ASSERT_TRUE(result) << result.error().message;
    const auto& configs = result->first.statisticConfigs;
    ASSERT_EQ(configs.size(), 3u);
    EXPECT_EQ(configs[0].params.at("top_n"), "2");
    EXPECT_EQ(configs[1].params.at("top_n"), "1");
    EXPECT_TRUE(configs[2].params.empty());
}

TEST_F(CLIConfigTest, StatsWindow) {
    testing::internal::CaptureStderr();
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats-window", "300"});
    const auto stderrOutput = testing::internal::GetCapturedStderr();
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TIME_BUCKET_HISTOGRAM);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("bucket"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("bucket"), "300");
    EXPECT_NE(stderrOutput.find("Warning: --stats-window is deprecated. Use --stats time_bucket_histogram:300 instead."),
              std::string::npos);
}

TEST_F(CLIConfigTest, StatsWindowReportsSixtySecondBuckets) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats-window", "60"});
    ASSERT_TRUE(result.has_value());
    LogAnalyzerSettings settings;
    settings.merge(result->first);
    ASSERT_TRUE(settings.validate().empty());
    LogAnalyzer analyzer(settings);
    for (const char* text : {"1969-12-31T23:59:59Z", "1970-01-01T00:00:00Z",
                             "1970-01-01T00:00:59Z", "1970-01-01T00:01:00Z"}) {
        const auto timestamp = Utils::parseTime(text);
        ASSERT_TRUE(timestamp.has_value()) << text;
        LogEntry entry;
        entry.timestamp = *timestamp;
        analyzer.processEntryForStatistics(entry);
    }

    const auto reports = analyzer.getAllStatisticReports();
    ASSERT_TRUE(reports.contains("time_bucket_histogram"));
    const auto& report = reports.at("time_bucket_histogram");
    EXPECT_EQ(report["name"], "time_bucket_histogram");
    EXPECT_EQ(report["bucket_seconds"], 60);
    const json expectedBuckets = {
        {{"start_time", -60}, {"count", 1}},
        {{"start_time", 0}, {"count", 2}},
        {{"start_time", 60}, {"count", 1}},
    };
    EXPECT_EQ(report["buckets"], expectedBuckets);
}

TEST_F(CLIConfigTest, FindGapsDuration) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--find-gaps", "5000"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::FIND_GAPS);
    ASSERT_EQ(settings.statisticConfigs[0].params.at("threshold_ms"), "5000");
}

TEST_F(CLIConfigTest, CountFlag) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--count"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.countOnly);
}

TEST_F(CLIConfigTest, CountWithStats) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--count", "--stats", "count_by_level"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_TRUE(options.countOnly);
    ASSERT_FALSE(settings.statisticConfigs.empty());
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::LOG_LEVEL_COUNT);
}

TEST_F(CLIConfigTest, TimeBucketHistogramStatBareName) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "time_bucket_histogram"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TIME_BUCKET_HISTOGRAM);
    ASSERT_FALSE(settings.statisticConfigs[0].params.contains("bucket"));
}

TEST_F(CLIConfigTest, TimeBucketHistogramStatKVForm) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "type=time_bucket_histogram,bucket=30"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TIME_BUCKET_HISTOGRAM);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("bucket"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("bucket"), "30");
}

TEST_F(CLIConfigTest, PercentileStatsKVFormWithStandardField) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "type=percentile_stats,field=lineNumber"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::PERCENTILE_STATS);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("field"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("field"), "lineNumber");
}

TEST_F(CLIConfigTest, PercentileStatsKVForm) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "type=percentile_stats,field=latency_ms"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::PERCENTILE_STATS);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("field"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("field"), "latency_ms");
}

TEST_F(CLIConfigTest, PercentileStatsKVFormWithPercentiles) {
    // The KV form is comma-separated, so a percentile list inside it uses ';'.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats",
                         "type=percentile_stats,field=latency_ms,percentiles=50;90;99.9"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::PERCENTILE_STATS);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("percentiles"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("percentiles"), "50;90;99.9");
}

TEST_F(CLIConfigTest, PercentileStatsBareNameProducesConfigWithoutField) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "percentile_stats"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::PERCENTILE_STATS);
    ASSERT_FALSE(settings.statisticConfigs[0].params.contains("field"));
}

TEST_F(CLIConfigTest, PercentileStatsColonShorthand) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "percentile_stats:latency_ms"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::PERCENTILE_STATS);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("field"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("field"), "latency_ms");
}

TEST_F(CLIConfigTest, PercentileStatsColonShorthandLineNumber) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "percentile_stats:lineNumber"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::PERCENTILE_STATS);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("field"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("field"), "lineNumber");
}

TEST_F(CLIConfigTest, PercentileStatsColonShorthandId) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "percentile_stats:id"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::PERCENTILE_STATS);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("field"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("field"), "id");
}

TEST_F(CLIConfigTest, PercentileStatsColonShorthandEmptyFieldFails) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "percentile_stats:"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, StatsOutputPath) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "unique_messages", "--stats-output", "stats.json"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_EQ(options.statsOutputPath, "stats.json");
}

TEST_F(CLIConfigTest, MovingAverageRateStatBareName) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "moving_average_rate"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::MOVING_AVERAGE_RATE);
    ASSERT_FALSE(settings.statisticConfigs[0].params.contains("bucket"));
}

TEST_F(CLIConfigTest, MovingAverageRateStatKVForm) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "type=moving_average_rate,bucket=30"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::MOVING_AVERAGE_RATE);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("bucket"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("bucket"), "30");
}

TEST_F(CLIConfigTest, MovingAverageRateColonShorthand) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "moving_average_rate:30"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::MOVING_AVERAGE_RATE);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("bucket"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("bucket"), "30");
}

TEST_F(CLIConfigTest, MovingAverageRateColonShorthandEmptyBucketFails) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "moving_average_rate:"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, FindGapsColonShorthand) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "find_gaps:2000"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::FIND_GAPS);
    ASSERT_EQ(settings.statisticConfigs[0].params.at("threshold_ms"), "2000");
}

TEST_F(CLIConfigTest, FindGapsColonShorthandEmptyThresholdFails) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "find_gaps:"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, StreamWithSortByParsesSuccessfully) {
    // --sort-by + --stream is a runtime warning (not a parse error); parseCLI must succeed.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stream", "--sort-by", "level"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.streamMode);
    ASSERT_TRUE(options.sortBy.has_value());
}

TEST_F(CLIConfigTest, StreamWithOrderDescParsesSuccessfully) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stream", "--order", "desc"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.streamMode);
    ASSERT_TRUE(options.sortOrder.has_value());
    ASSERT_EQ(options.sortOrder.value(), SortOrder::DESCENDING);
}

TEST_F(CLIConfigTest, TimeBucketHistogramColonShorthand) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "time_bucket_histogram:30"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TIME_BUCKET_HISTOGRAM);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("bucket"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("bucket"), "30");
}

TEST_F(CLIConfigTest, TimeBucketHistogramColonShorthandEmptyBucketFails) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "time_bucket_histogram:"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, FindGapsBareName) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "find_gaps"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::FIND_GAPS);
}

TEST_F(CLIConfigTest, StatsIntervalOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats-interval", "100"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.statsInterval.has_value());
    ASSERT_EQ(options.statsInterval.value(), 100u);
}

TEST_F(CLIConfigTest, StatisticsAndTailIntervalsUseDecimalIntegers) {
    const auto padded = parse({"log_analyzer", "dummy_log_file.log", "--stream", "--stats-interval", "010",
                               "--top-n", "08", "--stats-window=010", "--find-gaps", "08"});
    ASSERT_TRUE(padded) << padded.error().message;
    EXPECT_EQ(padded->second.statsInterval, 10u);
    EXPECT_EQ(padded->second.topMessagesCount, 8);
    ASSERT_EQ(padded->first.statisticConfigs.size(), 2u);
    EXPECT_EQ(padded->first.statisticConfigs[0].type, StatisticType::TIME_BUCKET_HISTOGRAM);
    EXPECT_EQ(padded->first.statisticConfigs[0].params.at("bucket"), "10");
    EXPECT_EQ(padded->first.statisticConfigs[1].type, StatisticType::FIND_GAPS);
    EXPECT_EQ(padded->first.statisticConfigs[1].params.at("threshold_ms"), "8");

    const auto tail = parse({"log_analyzer", "dummy_log_file.log", "--tail", "--tail-interval", "08"});
    ASSERT_TRUE(tail) << tail.error().message;
    EXPECT_TRUE(tail->second.tailMode);
}

TEST_F(CLIConfigTest, StatisticsAndTailIntervalsRejectInvalidOrOutOfRangeValues) {
    for (const std::string option : {"--stats-interval", "--top-n", "--stats-window", "--find-gaps", "--tail-interval"}) {
        SCOPED_TRACE(option);
        const auto maximum = option == "--stats-interval" ? std::to_string(std::numeric_limits<std::size_t>::max())
                                                          : std::to_string(std::numeric_limits<int>::max());
        EXPECT_TRUE(parse({"log_analyzer", "-", option, maximum}));
        EXPECT_FALSE(parse({"log_analyzer", "-", option, maximum + "0"}));
        for (const auto* value : {"000", " -1", "-2", "0x10", "8 ", "1.5"}) {
            EXPECT_FALSE(parse({"log_analyzer", "-", option, value})) << value;
        }
    }
}

TEST_F(CLIConfigTest, StatsIntervalZeroRejected) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats-interval", "0"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, StatsIntervalNegativeRejected) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats-interval", "-1"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, FieldValueCountBareName) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "field_value_count"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::FIELD_VALUE_COUNT);
    ASSERT_TRUE(settings.statisticConfigs[0].params.empty());
}

TEST_F(CLIConfigTest, FieldValueCountKVForm) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "type=field_value_count,target_field=level"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::FIELD_VALUE_COUNT);
    ASSERT_TRUE(settings.statisticConfigs[0].params.contains("target_field"));
    ASSERT_EQ(settings.statisticConfigs[0].params.at("target_field"), "level");
}

TEST_F(CLIConfigTest, TopNFieldValuesBareName) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "top_n_field_values"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TOP_N_FIELD_VALUES);
    ASSERT_TRUE(settings.statisticConfigs[0].params.empty());
}

TEST_F(CLIConfigTest, TopNFieldValuesKVForm) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "type=top_n_field_values,target_field=level,top_n=3"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::TOP_N_FIELD_VALUES);
    ASSERT_EQ(settings.statisticConfigs[0].params.at("target_field"), "level");
    ASSERT_EQ(settings.statisticConfigs[0].params.at("top_n"), "3");
}

TEST_F(CLIConfigTest, UniqueMessagesBareNameProducesConfig) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "unique_messages"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::UNIQUE_MESSAGES);
    ASSERT_TRUE(settings.statisticConfigs[0].params.empty());
}

TEST_F(CLIConfigTest, EntryRateBareNameProducesConfig) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "entry_rate"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::ENTRY_RATE);
    ASSERT_TRUE(settings.statisticConfigs[0].params.empty());
}

TEST_F(CLIConfigTest, LogLevelCountAliasBareNameProducesConfig) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats", "log_level_count"});
    ASSERT_TRUE(result.has_value());
    auto& settings = result.value().first;
    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    ASSERT_EQ(settings.statisticConfigs[0].type, StatisticType::LOG_LEVEL_COUNT);
    ASSERT_TRUE(settings.statisticConfigs[0].params.empty());
}
