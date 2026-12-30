// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include <gmock/gmock.h>
#include "config/settings.h" // Use direct include
#include "core/log/types.h"
#include "filter/types.h"
#include "filter/legacy.h"
#include <string>
#include <vector>
#include <map>
#include <optional>
#include <regex> // For std::regex

using namespace filter;

// Consolidated test fixture for all validation tests
struct ConfigValidationTest : public ::testing::Test {
    LogAnalyzerSettings settings;
    std::vector<std::string> errors;

    void SetUp() override {
        // Start with a known valid state for each test.
        settings = LogAnalyzerSettings::createDefault();
    }
};

TEST_F(ConfigValidationTest, DefaultRegexPatternCompiles) {
    ASSERT_NO_THROW({
        std::regex re(settings.lineParsePattern);
    });
}

TEST_F(ConfigValidationTest, VersionAndLevelKeysRejectBlanksButAllowAnEmptyLevelKey) {
    settings.customLogLevelMappings[""] = LogLevel::INFO;
    EXPECT_TRUE(settings.validate().empty());
    EXPECT_TRUE(LogAnalyzerSettings::fromJson(settings.toJson()));

    for (const auto* version : {"", " \t\n"}) {
        settings.version = version;
        EXPECT_THAT(settings.validate(), testing::ElementsAre(testing::HasSubstr("version")));
        EXPECT_FALSE(LogAnalyzerSettings::fromJson(settings.toJson()));
    }
    settings.version = "1.0";
    settings.customLogLevelMappings[" \t"] = LogLevel::WARNING;
    EXPECT_THAT(settings.validate(), testing::ElementsAre(testing::HasSubstr("customLogLevelMappings")));
    EXPECT_FALSE(LogAnalyzerSettings::fromJson(settings.toJson()));
}

TEST_F(ConfigValidationTest, ExportValuesMustPassTheSameChecksAsJson) {
    auto& output = settings.exportSettings;
    output.format = ExportFormat::CSV;
    const auto rejected = [&](const char* key) {
        EXPECT_THAT(settings.validate(), testing::ElementsAre(testing::HasSubstr(key)));
        EXPECT_FALSE(LogAnalyzerSettings::fromJson(settings.toJson()));
    };
    for (const char separator : {'"', '\r', '\n', '\0'}) {
        output.separator = separator;
        rejected("separator");
    }
    output.separator = '\t';
    output.outputPath = "";
    rejected("outputPath");
    output.outputPath = std::string("a\0b", 3);
    rejected("outputPath");
    output.outputPath.reset();
    output.format = ExportFormat::UNKNOWN;
    rejected("format");
    output.format = ExportFormat::CSV;
    output.jsonIndent = -1;
    for (const auto* name : {"", " \t"}) {
        output.fieldsToExport = {{name}};
        rejected("field");
    }
    output.fieldsToExport = {{LogEntryField::TIMESTAMP, "time", "%Y"}};
    EXPECT_TRUE(settings.validate().empty());
    EXPECT_TRUE(LogAnalyzerSettings::fromJson(settings.toJson()));

    for (const ExportFieldMapping& field : {ExportFieldMapping(LogEntryField::TIMESTAMP, "", " \t"),
                                            ExportFieldMapping(LogEntryField::TIMESTAMP, "", ""),
                                            ExportFieldMapping(LogEntryField::LEVEL, "", "%Y"),
                                            ExportFieldMapping("ms", "", "%Y")}) {
        output.fieldsToExport = {field};
        rejected("datetimeFormat");
    }
}

TEST_F(ConfigValidationTest, CustomFieldTypeCannotBeBlank) {
    settings.fieldMappings = {{"duration", 1}};
    for (const auto* hint : {"", " \t"}) {
        settings.fieldMappings.front().customFieldType = hint;
        EXPECT_THAT(settings.validate(), testing::ElementsAre(testing::HasSubstr("customFieldType")));
        EXPECT_FALSE(LogAnalyzerSettings::fromJson(settings.toJson()));
    }
    settings.fieldMappings.front().customFieldType = "int";
    EXPECT_TRUE(settings.validate().empty());
}

TEST_F(ConfigValidationTest, Validate_InvalidRegexPattern) {
    settings.lineParsePattern = "[invalid regex";
    settings.logEntryStartPattern = "*start";
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 2);
    EXPECT_THAT(errors[0], testing::HasSubstr("Invalid regex pattern for 'lineParsePattern' (--pattern): '[invalid regex': "));
    EXPECT_THAT(errors[1], testing::HasSubstr("Invalid regex pattern for 'logEntryStartPattern' (--multiline-start-pattern): '*start': "));
}

TEST_F(ConfigValidationTest, RejectsInvalidMultilinePatternAndMissingMappings) {
    settings.logEntryStartPattern = "[";
    settings.fieldMappings.clear();
    errors = settings.validate();
    EXPECT_THAT(errors, testing::Contains(testing::HasSubstr("logEntryStartPattern")));
    EXPECT_THAT(errors, testing::Contains(testing::HasSubstr("fieldMappings")));
}

TEST_F(ConfigValidationTest, Validate_FieldMappingMissingGroupIndex) {
    settings.fieldMappings = {
        FieldMapping(LogEntryField::TIMESTAMP) // Missing groupIndex
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("FieldMapping is missing required 'groupIndex'."));
}

TEST_F(ConfigValidationTest, Validate_FieldMappingWithAKeyNeedsNoGroupIndex) {
    settings.fieldMappings = {FieldMapping(LogEntryField::MESSAGE)};
    settings.fieldMappings[0].key = "log";
    EXPECT_TRUE(settings.validate().empty());
    settings.fieldMappings[0].groupIndex = 9;
    EXPECT_THAT(settings.validate(), testing::ElementsAre(testing::AllOf(
        testing::HasSubstr("invalid group 9"), testing::HasSubstr("'lineParsePattern' (--pattern) has"))));
    settings.fieldMappings = {FieldMapping(LogEntryField::MESSAGE)};
    settings.fieldMappings[0].key = "";
    EXPECT_THAT(settings.validate(), testing::ElementsAre("FieldMapping 'key' must not be empty."));
}

TEST_F(ConfigValidationTest, Validate_FieldMappingGroupIndexZeroRejected) {
    settings.fieldMappings = {
        FieldMapping(LogEntryField::TIMESTAMP, std::make_optional<size_t>(0))
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_THAT(errors[0], testing::HasSubstr("start at 1"));
    EXPECT_THAT(errors[0], testing::HasSubstr("TIMESTAMP"));
    EXPECT_THAT(errors[0], testing::HasSubstr("group 0"));
    EXPECT_THAT(errors[0], testing::HasSubstr("3 capture groups"));
}

TEST_F(ConfigValidationTest, FromJson_FieldMappingGroupIndexZeroRejected) {
    const std::string configJson = R"({
        "lineParsePattern": "^(.*)$",
        "fieldMappings": [
            { "field": "message", "groupIndex": 0 }
        ]
    })";
    auto parsed = LogAnalyzerSettings::fromJson(configJson);
    ASSERT_FALSE(parsed.has_value());
    EXPECT_THAT(parsed.error(), testing::Contains(testing::HasSubstr("start at 1")));
}

TEST_F(ConfigValidationTest, FieldMappingsMustReferToExistingCaptureGroups) {
    settings.lineParsePattern = R"(^(?:prefix )?(\w+) (.*)$)";
    settings.fieldMappings = {
        {LogEntryField::MESSAGE, std::make_optional(2)},
        {LogEntryField::HOST, std::make_optional(4)},
        {"user", 3}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 2u);
    EXPECT_THAT(errors[0], testing::AllOf(testing::HasSubstr("HOST"), testing::HasSubstr("group 4"),
                                          testing::HasSubstr("2 capture groups")));
    EXPECT_THAT(errors[1], testing::AllOf(testing::HasSubstr("user"), testing::HasSubstr("group 3"),
                                          testing::HasSubstr("2 capture groups")));

    settings.lineParsePattern = ".*";
    settings.fieldMappings = {{"user", 1}};
    EXPECT_THAT(settings.validate(), testing::ElementsAre(testing::HasSubstr("0 capture groups")));
}

TEST_F(ConfigValidationTest, StructuredFieldAllowsOmittedFormatsButRejectsBlankPatterns) {
    settings.fieldMappings = {{LogEntryField::STRUCTURED_FIELD, std::make_optional(3)}};
    EXPECT_TRUE(settings.validate().empty());
    const auto restored = LogAnalyzerSettings::fromJson(settings.toJson());
    ASSERT_TRUE(restored) << restored.error().front();
    EXPECT_TRUE(restored->fieldMappings.at(0).formats.empty());

    const auto blank = LogAnalyzerSettings::fromJson(
        R"({"fieldMappings":[{"field":"structured_field","groupIndex":3,"formats":[" "]}]})");
    ASSERT_FALSE(blank);
    EXPECT_THAT(blank.error(), testing::ElementsAre(testing::HasSubstr("non-empty regex format")));
}

TEST_F(ConfigValidationTest, StructuredFieldRequiresEveryNonblankPatternToBeValid) {
    settings.fieldMappings = {
        {LogEntryField::STRUCTURED_FIELD, std::make_optional(3), {" ", "[invalid", "(a)=(.*)"}}
    };
    EXPECT_THAT(settings.validate(), testing::ElementsAre(testing::HasSubstr("Invalid regex pattern for STRUCTURED_FIELD")));
    settings.fieldMappings[0].formats = {"", "\t"};
    EXPECT_THAT(settings.validate(), testing::ElementsAre(testing::HasSubstr("STRUCTURED_FIELD")));
    settings.fieldMappings[0].formats = {" ", "(a)=(.*)", "[invalid"};
    EXPECT_THAT(settings.validate(), testing::ElementsAre(testing::HasSubstr("Invalid regex pattern for STRUCTURED_FIELD")));
    settings.fieldMappings[0].formats = {" ", "(a)=(.*)", "(a):(.*)"};
    EXPECT_TRUE(settings.validate().empty());
}

TEST_F(ConfigValidationTest, Validate_FilterRuleWithUnknownField) {
    settings.filterRules = {
        FilterRule{LogEntryField::UNKNOWN, FilterOperator::EQUALS, "ERROR"}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("FilterRule has an unrecognized field."));
}

TEST_F(ConfigValidationTest, Validate_StatisticConfigWithUnknownType) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::UNKNOWN, {}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("StatisticConfig has an unrecognized type."));
}

TEST_F(ConfigValidationTest, Validate_MultipleErrors) {
    settings.lineParsePattern = "[invalid regex";
    settings.fieldMappings = { FieldMapping{LogEntryField::TIMESTAMP, std::nullopt} };
    settings.filterRules = { FilterRule{LogEntryField::UNKNOWN, FilterOperator::EQUALS, "VAL"} };
    settings.statisticConfigs = { StatisticConfig{StatisticType::UNKNOWN, {}} };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 4);
    EXPECT_THAT(errors, testing::Contains(testing::HasSubstr("Invalid regex pattern")));
    EXPECT_THAT(errors, testing::Contains(testing::HasSubstr("FieldMapping is missing required 'groupIndex'.")));
    EXPECT_THAT(errors, testing::Contains(testing::HasSubstr("FilterRule has an unrecognized field.")));
    EXPECT_THAT(errors, testing::Contains(testing::HasSubstr("StatisticConfig has an unrecognized type.")));
}

bool parseStartupOptions();

namespace {
const bool startupOptionsParsed = parseStartupOptions();
const auto startupSettings = LogAnalyzerSettings::fromJson(R"({
    "statisticConfigs":[{"type":"TOP_MESSAGES","params":{"top_n":2}}],
    "customLogLevelMappings":{"failure":"ERROR"},
    "parserErrorAction":"fail",
    "exportSettings":{"sortBy":"msg","sortOrder":"desc"}
})");
}

TEST_F(ConfigValidationTest, CommandLineBeforeMain) {
    EXPECT_TRUE(startupOptionsParsed);
}

TEST_F(ConfigValidationTest, SettingsBeforeMain) {
    ASSERT_TRUE(startupSettings) << startupSettings.error().front();
    ASSERT_EQ(startupSettings->statisticConfigs.size(), 1u);
    EXPECT_EQ(startupSettings->statisticConfigs.front().params.at("top_n"), "2");
    EXPECT_EQ(startupSettings->customLogLevelMappings.at("failure"), LogLevel::ERROR);
    EXPECT_EQ(startupSettings->parserErrorAction, ParserErrorAction::Throw);
    EXPECT_EQ(startupSettings->exportSettings.sortBy, SortBy::MESSAGE);
    EXPECT_EQ(startupSettings->exportSettings.sortOrder, SortOrder::DESCENDING);
}

TEST_F(ConfigValidationTest, RejectsParameterValidOnlyForADifferentStatistic) {
    settings.statisticConfigs = {
        {StatisticType::TOP_MESSAGES, {{"bucket", "5"}}},
        {StatisticType::LOG_LEVEL_COUNT, {{"top_n", "5"}}},
        {StatisticType::UNIQUE_MESSAGES, {{"top_n", "5"}}},
        {StatisticType::ENTRY_RATE, {{"top_n", "5"}}},
    };
    const auto errors = settings.validate();
    ASSERT_EQ(errors.size(), 4u);
    EXPECT_THAT(errors[0], testing::HasSubstr("Unknown parameter 'bucket'"));
    EXPECT_THAT(errors[0], testing::HasSubstr("TOP_MESSAGES"));
    for (std::size_t i = 1; i < errors.size(); ++i) {
        EXPECT_THAT(errors[i], testing::HasSubstr("Unknown parameter 'top_n'"));
        EXPECT_THAT(errors[i], testing::HasSubstr(Utils::statisticTypeToString(settings.statisticConfigs[i].type)));
    }
}

TEST_F(ConfigValidationTest, FromJsonRejectsMisspeltStatisticParameter) {
    const auto result = LogAnalyzerSettings::fromJson(
        R"({"statisticConfigs": [{"type": "TOP_MESSAGES", "params": {"topn": "5"}}]})");
    ASSERT_FALSE(result);
    ASSERT_EQ(result.error().size(), 1u);
    EXPECT_THAT(result.error().front(), testing::HasSubstr("Unknown parameter 'topn'"));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TopMessages_MissingTopN) {
    // Missing top_n is now valid for TOP_MESSAGES — factory defaults to 10.
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_MESSAGES, {}}
    };
    errors = settings.validate();
    ASSERT_TRUE(errors.empty()) << "TOP_MESSAGES without top_n should use factory default";
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TopNFieldValues_MissingTopN) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {{std::string(config_keys::TARGET_FIELD), "level"}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("requires a 'top_n' parameter."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_InvalidTopN) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_MESSAGES, {{std::string(config_keys::TOP_N), "abc"}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("must be a positive integer."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_ZeroTopN) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_MESSAGES, {{std::string(config_keys::TOP_N), "0"}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("must be a positive integer."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_NegativeTopN) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_MESSAGES, {{std::string(config_keys::TOP_N), "-1"}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("must be a positive integer."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TopNRejectsTrailingCharacters) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_MESSAGES, {{std::string(config_keys::TOP_N), "5abc"}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("must be a positive integer."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_FieldValueCount_MissingTargetField) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("requires a 'target_field' parameter."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TopNFieldValues_MissingTargetField) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {{std::string(config_keys::TOP_N), "5"}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("requires a 'target_field' parameter."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_InvalidTargetField) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {{std::string(config_keys::TARGET_FIELD), "non_existent_field"}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("Invalid 'target_field' value 'non_existent_field'"));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_DeprecatedPidAliasRejected) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {{std::string(config_keys::TARGET_FIELD), "pid"}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("Invalid 'target_field' value 'pid'"));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TopNFieldValues_CaseInsensitiveTargetField) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {
            {std::string(config_keys::TARGET_FIELD), "LeVeL"},
            {std::string(config_keys::TOP_N), "5"}
        }}
    };
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << "Validation should pass with case-insensitive target_field. Error: " << (errors.empty() ? "" : errors[0]);
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TargetFieldWithOuterWhitespace) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {{std::string(config_keys::TARGET_FIELD), "  source_file  "}}}
    };
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << "Validation should trim target_field whitespace. Error: " << (errors.empty() ? "" : errors[0]);
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_FieldValueCount_MissingCustomFieldKey) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {{std::string(config_keys::TARGET_FIELD), "customFields"}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("requires a 'custom_field_key' parameter."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TopNFieldValues_MissingCustomFieldKey) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {
            {std::string(config_keys::TARGET_FIELD), "customFields"}, 
            {std::string(config_keys::TOP_N), "5"}
        }}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("requires a 'custom_field_key' parameter."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_FieldValueCount_EmptyCustomFieldKey) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {
            {std::string(config_keys::TARGET_FIELD), "customFields"},
            {std::string(config_keys::CUSTOM_FIELD_KEY), ""}
        }}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("'custom_field_key' parameter cannot be empty."));
}

TEST_F(ConfigValidationTest, ValidateFilterRule_InvalidRegex) {
    settings.filterRules = {
        {LogEntryField::MESSAGE, FilterOperator::REGEX, "[invalid regex"}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("Invalid regex pattern in FilterRule"));
}

TEST_F(ConfigValidationTest, ValidateFilterRule_ValueTypeMismatch_GreaterThanNotANumber) {
    settings.filterRules.push_back(
        {LogEntryField::ID, FilterOperator::GREATER_THAN, "abc"}
    );
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("requires a numeric value, but got 'abc'"));
}

TEST_F(ConfigValidationTest, ValidateFilterRule_ValueTypeMismatch_TrailingCharacters) {
    settings.filterRules.push_back(
        {LogEntryField::ID, FilterOperator::GREATER_THAN, "12abc"}
    );
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1);
    EXPECT_THAT(errors[0], testing::HasSubstr("requires a numeric value, but got '12abc'"));
}

TEST_F(ConfigValidationTest, ValidateFilterRulesReportsEachInvalidValueAtItsArrayIndex) {
    settings.filterRules = {
        {LogEntryField::LEVEL, FilterOperator::IN, R"(["INFO","warn","UNKNOWN"])"},
        {LogEntryField::LEVEL, FilterOperator::IN, "ERROR,INFO"},
        {LogEntryField::LEVEL, FilterOperator::NOT_IN, R"(["INFO","EROR"])"},
        {LogEntryField::MESSAGE, FilterOperator::IN, R"({"key":"value"})"},
        {LogEntryField::MESSAGE, FilterOperator::NOT_IN, "[null]"},
        {LogEntryField::LEVEL, FilterOperator::EQUALS, "DEBG"},
        {LogEntryField::TIMESTAMP, FilterOperator::GREATER_THAN, "not-a-time"},
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 6u);
    for (size_t i = 0; i < errors.size(); ++i) {
        EXPECT_THAT(errors[i], testing::HasSubstr("filterRules[" + std::to_string(i + 1) + "]"));
        EXPECT_THAT(errors[i], testing::HasSubstr(settings.filterRules[i + 1].value));
    }
}

TEST_F(ConfigValidationTest, ValidateFilterRulesAcceptsFullUnsignedRangeForIdsAndLineNumbers) {
    for (auto field : {LogEntryField::ID, LogEntryField::LINE_NUMBER}) {
        settings.filterRules = {{field, FilterOperator::EQUALS, "18446744073709551615"}};
        EXPECT_TRUE(settings.validate().empty());
        settings.filterRules[0].value = "18446744073709551616";
        errors = settings.validate();
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_THAT(errors[0], testing::HasSubstr("18446744073709551616"));
    }
}

TEST_F(ConfigValidationTest, ValidateFilterRule_ThreadIdWithStringEqualityAccepted) {
    settings.filterRules.push_back(
        {LogEntryField::THREAD_ID, FilterOperator::EQUALS, "main-thread"}
    );
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << "THREAD_ID with string value should pass validation";
}

TEST_F(ConfigValidationTest, ValidateFilterRule_ThreadIdGreaterThanStringAccepted) {
    settings.filterRules.push_back(
        {LogEntryField::THREAD_ID, FilterOperator::GREATER_THAN, "non-numeric-tid"}
    );
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << "THREAD_ID is a string field; non-numeric values must not be rejected";
}

TEST_F(ConfigValidationTest, ValidateValidSettings) {
    // Settings are already created with createDefault() in SetUp()
    settings.exportSettings.fieldsToExport = {
        ExportFieldMapping{LogEntryField::TIMESTAMP},
        ExportFieldMapping{LogEntryField::MESSAGE}
    };
    settings.filterRules = {
        FilterRule{LogEntryField::LEVEL, FilterOperator::EQUALS, "INFO"}
    };
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::UNIQUE_MESSAGES, {}},
        StatisticConfig{StatisticType::TOP_MESSAGES, {{std::string(config_keys::TOP_N), "5"}}},
        StatisticConfig{StatisticType::ENTRY_RATE, {}},
        StatisticConfig{StatisticType::LOG_LEVEL_COUNT, {}},
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {{std::string(config_keys::TARGET_FIELD), "level"}}},
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {{std::string(config_keys::TARGET_FIELD), "message"}, {std::string(config_keys::TOP_N), "10"}}},
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {{std::string(config_keys::TARGET_FIELD), "customFields"}, {std::string(config_keys::CUSTOM_FIELD_KEY), "session"}}},
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {{std::string(config_keys::TARGET_FIELD), "customFields"}, {std::string(config_keys::CUSTOM_FIELD_KEY), "session"}, {std::string(config_keys::TOP_N), "3"}}}
    };

    errors = settings.validate();
    ASSERT_TRUE(errors.empty()) << "Validation errors: " << (errors.empty() ? "" : errors[0]);
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_PercentileStats_MissingField) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::PERCENTILE_STATS, {}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_THAT(errors[0], testing::HasSubstr("requires a 'field' parameter"));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_PercentileStats_EmptyField) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::PERCENTILE_STATS, {{"field", ""}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_THAT(errors[0], testing::HasSubstr("requires a 'field' parameter"));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_PercentileStats_WhitespaceFieldRejected) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::PERCENTILE_STATS, {{"field", "  "}}}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_THAT(errors[0], testing::HasSubstr("requires a 'field' parameter"));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_PercentileStats_Valid) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::PERCENTILE_STATS, {{"field", "latency_ms"}}}
    };
    errors = settings.validate();
    ASSERT_TRUE(errors.empty());
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_PercentileStats_CustomPercentilesValid) {
    for (const char* list : {"50,90,99.9", "50;90;99.9"}) {
        settings.statisticConfigs = {
            StatisticConfig{StatisticType::PERCENTILE_STATS,
                            {{"field", "latency_ms"}, {"percentiles", list}}}
        };
        errors = settings.validate();
        ASSERT_TRUE(errors.empty()) << list;
    }
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_PercentileStats_InvalidPercentileRejected) {
    for (const char* bad : {"150", "0", "-5", "abc", "50,,90", "50;200", ""}) {
        settings.statisticConfigs = {
            StatisticConfig{StatisticType::PERCENTILE_STATS,
                            {{"field", "latency_ms"}, {"percentiles", bad}}}
        };
        errors = settings.validate();
        EXPECT_THAT(errors, testing::ElementsAre(
            "Statistic 'PERCENTILE_STATS' has invalid 'percentiles': expected a comma- or semicolon-separated list "
            "of numbers in (0, 100]. Use semicolons with --stats.")) << bad;
    }
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_PercentileStats_LeadingTrailingWhitespaceAccepted) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::PERCENTILE_STATS, {{"field", " latency_ms "}}}
    };
    errors = settings.validate();
    ASSERT_TRUE(errors.empty()) << "Field with leading/trailing whitespace should pass (trim semantics)";
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_PercentileStats_StandardFieldAccepted) {
    for (const auto& fieldName : {"lineNumber", "id", "line_number"}) {
        settings.statisticConfigs = {
            StatisticConfig{StatisticType::PERCENTILE_STATS, {{"field", fieldName}}}
        };
        errors = settings.validate();
        EXPECT_TRUE(errors.empty()) << "Standard field '" << fieldName << "' should pass PERCENTILE_STATS validation";
    }
}

TEST_F(ConfigValidationTest, ValidateTopMessagesNoTopNAccepted) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_MESSAGES, {}}
    };
    errors = settings.validate();
    ASSERT_TRUE(errors.empty()) << "TOP_MESSAGES without top_n should use factory default of 10";
}

TEST_F(ConfigValidationTest, ValidateTopMessagesInvalidTopNStillRejected) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_MESSAGES, {{"top_n", "abc"}}}
    };
    errors = settings.validate();
    ASSERT_FALSE(errors.empty());
    EXPECT_THAT(errors[0], testing::HasSubstr("top_n"));
}

TEST_F(ConfigValidationTest, ValidateTopNFieldValuesWithoutTopNRejected) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {{std::string(config_keys::TARGET_FIELD), "level"}}}
    };
    errors = settings.validate();
    ASSERT_FALSE(errors.empty());
    EXPECT_THAT(errors[0], testing::HasSubstr("top_n"));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_FieldValueCountIdAccepted) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {{std::string(config_keys::TARGET_FIELD), "id"}}}
    };
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << "target_field=id should be valid. Error: " << (errors.empty() ? "" : errors[0]);
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_FieldValueCountIdCaseInsensitive) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {{std::string(config_keys::TARGET_FIELD), "ID"}}}
    };
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << "target_field=ID (uppercase) should be valid. Error: " << (errors.empty() ? "" : errors[0]);

    settings.statisticConfigs = {
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {{std::string(config_keys::TARGET_FIELD), "Id"}}}
    };
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << "target_field=Id (mixed case) should be valid. Error: " << (errors.empty() ? "" : errors[0]);
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TopNFieldValuesIdAccepted) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {
            {std::string(config_keys::TARGET_FIELD), "id"},
            {std::string(config_keys::TOP_N), "5"}
        }}
    };
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << "TOP_N_FIELD_VALUES target_field=id should be valid. Error: " << (errors.empty() ? "" : errors[0]);
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TopNFieldValues_NonIntegerTopNRejected) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {
            {std::string(config_keys::TARGET_FIELD), "level"},
            {std::string(config_keys::TOP_N), "abc"}
        }}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_THAT(errors[0], testing::HasSubstr("must be a positive integer."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TopNFieldValues_ZeroTopNRejected) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {
            {std::string(config_keys::TARGET_FIELD), "level"},
            {std::string(config_keys::TOP_N), "0"}
        }}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_THAT(errors[0], testing::HasSubstr("must be a positive integer."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_TopNFieldValues_NegativeTopNRejected) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::TOP_N_FIELD_VALUES, {
            {std::string(config_keys::TARGET_FIELD), "level"},
            {std::string(config_keys::TOP_N), "-1"}
        }}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_THAT(errors[0], testing::HasSubstr("must be a positive integer."));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_BucketParameter) {
    for (const StatisticType type : {StatisticType::TIME_BUCKET_HISTOGRAM, StatisticType::MOVING_AVERAGE_RATE}) {
        const std::string typeStr = Utils::statisticTypeToString(type);
        for (const char* bad : {"0", "-5", "abc", "1.5", " ", "2147483648"}) {
            SCOPED_TRACE(typeStr + " bucket=" + bad);
            settings.statisticConfigs = {StatisticConfig{type, {{"bucket", bad}}}};
            errors = settings.validate();
            ASSERT_EQ(errors.size(), 1u);
            EXPECT_THAT(errors[0], testing::HasSubstr(typeStr));
            EXPECT_THAT(errors[0], testing::HasSubstr("bucket"));
            EXPECT_THAT(errors[0], testing::HasSubstr(bad));
        }

        settings.statisticConfigs = {StatisticConfig{type, {{"bucket", "60"}}}};
        errors = settings.validate();
        EXPECT_TRUE(errors.empty()) << (errors.empty() ? "" : errors[0]);
    }
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_ThresholdMsParameter) {
    for (const char* bad : {"0", "-5", "abc", "1.5", " ", "9223372036854775808"}) {
        SCOPED_TRACE(std::string("threshold_ms=") + bad);
        settings.statisticConfigs = {StatisticConfig{StatisticType::FIND_GAPS, {{"threshold_ms", bad}}}};
        errors = settings.validate();
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_THAT(errors[0], testing::HasSubstr("FIND_GAPS"));
        EXPECT_THAT(errors[0], testing::HasSubstr("threshold_ms"));
        EXPECT_THAT(errors[0], testing::HasSubstr(bad));
    }

    settings.statisticConfigs = {StatisticConfig{StatisticType::FIND_GAPS, {{"threshold_ms", "60"}}}};
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << (errors.empty() ? "" : errors[0]);

    // Values beyond 32-bit int still fit GapDetectorCollector's long long parameter.
    settings.statisticConfigs = {StatisticConfig{StatisticType::FIND_GAPS, {{"threshold_ms", "3000000000"}}}};
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << (errors.empty() ? "" : errors[0]);
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_BlankCustomFieldKeyRejected) {
    settings.statisticConfigs = {
        StatisticConfig{StatisticType::FIELD_VALUE_COUNT, {
            {std::string(config_keys::TARGET_FIELD), "customFields"},
            {std::string(config_keys::CUSTOM_FIELD_KEY), "   \t "}
        }}
    };
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_THAT(errors[0], testing::HasSubstr("FIELD_VALUE_COUNT"));
    EXPECT_THAT(errors[0], testing::HasSubstr("custom_field_key"));
}

TEST_F(ConfigValidationTest, ValidateStatisticConfig_CustomFieldKeyNeedsCustomFields) {
    for (const auto type : {StatisticType::FIELD_VALUE_COUNT, StatisticType::TOP_N_FIELD_VALUES}) {
        StatisticConfig config{type, {{std::string(config_keys::TARGET_FIELD), "message"},
                                      {std::string(config_keys::CUSTOM_FIELD_KEY), "user"}}};
        if (type == StatisticType::TOP_N_FIELD_VALUES) config.params[std::string(config_keys::TOP_N)] = "3";
        settings.statisticConfigs = {config};
        errors = settings.validate();
        ASSERT_EQ(errors.size(), 1u);
        EXPECT_THAT(errors[0], testing::HasSubstr("'custom_field_key' needs the target_field 'customFields', not 'message'"));
    }
}

TEST_F(ConfigValidationTest, ValidateRootFilterExpression) {
    settings.rootFilterExpression = FilterExpression(FilterLogicalOperator::AND, {});
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_THAT(errors[0], testing::HasSubstr("rootFilterExpression"));

    FilterCondition badRegex(LogEntryField::MESSAGE, FilterOperator::REGEX, std::string("[unclosed"), FilterValueType::REGEX);
    settings.rootFilterExpression = FilterExpression(badRegex);
    errors = settings.validate();
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_THAT(errors[0], testing::HasSubstr("rootFilterExpression"));

    FilterCondition validCond(LogEntryField::LEVEL, FilterOperator::EQUALS, std::string("ERROR"), FilterValueType::STRING);
    settings.rootFilterExpression = FilterExpression(validCond);
    errors = settings.validate();
    EXPECT_TRUE(errors.empty()) << (errors.empty() ? "" : errors[0]);
}
