// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "config/settings.h"
#include "filter/condition.h"
#include "filter/expression.h"
#include "stats/core.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::vector<std::string> extractJsonBlocks(const std::filesystem::path& markdownPath) {
    std::ifstream in(markdownPath);
    EXPECT_TRUE(in.is_open()) << "Could not open " << markdownPath;

    std::vector<std::string> blocks;
    std::string line;
    bool inJsonBlock = false;
    std::ostringstream current;

    while (std::getline(in, line)) {
        if (!inJsonBlock) {
            if (line == "```json" || line.rfind("```json ", 0) == 0) {
                inJsonBlock = true;
                current.str("");
                current.clear();
            }
        } else if (line == "```") {
            blocks.push_back(current.str());
            inJsonBlock = false;
        } else {
            current << line << '\n';
        }
    }
    EXPECT_FALSE(inJsonBlock) << "Unclosed ```json block in " << markdownPath;
    return blocks;
}

bool isWholeConfigDocument(const nlohmann::json& j) {
    if (!j.is_object()) {
        return false;
    }
    static constexpr const char* kTopLevelKeys[] = {
        "version",
        "includes",
        "lineParsePattern",
        "fieldMappings",
        "customLogLevelMappings",
        "logEntryStartPattern",
        "maxMultilineBufferSize",
        "caseSensitiveParsing",
        "parserErrorAction",
        "filterRules",
        "rootFilterExpression",
        "exportSettings",
        "statisticConfigs",
    };
    return std::any_of(std::begin(kTopLevelKeys), std::end(kTopLevelKeys),
                       [&](const char* key) { return j.contains(key); });
}

bool isCompleteExample(const nlohmann::json& j) {
    return j.is_object() &&
           j.contains("lineParsePattern") &&
           j.contains("fieldMappings") &&
           j.contains("filterRules") &&
           j.contains("exportSettings") &&
           j.contains("statisticConfigs");
}

filter::FilterExpression buildRulesExpression(const std::vector<filter::FilterRule>& rules) {
    std::vector<filter::FilterExpression> exprs;
    for (const auto& rule : rules) {
        ErrorCode::Result<filter::FilterCondition> cond =
            filter::detail::isRelationalOperator(rule.op) && rule.field == LogEntryField::LEVEL
                ? filter::FilterCondition::createTyped(
                      rule.field, rule.op, rule.value, filter::FilterValueType::LOG_LEVEL, rule.caseSensitive)
                : filter::FilterCondition::createString(rule.field, rule.op, rule.value, rule.caseSensitive);
        EXPECT_TRUE(cond.has_value());
        if (cond) {
            exprs.emplace_back(std::move(*cond));
        }
    }
    return filter::FilterExpression(filter::FilterLogicalOperator::AND, std::move(exprs));
}

std::filesystem::path configDocPath() {
    return std::filesystem::path(LOGANALYZER_SOURCE_DIR) / "docs" / "configuration.md";
}

} // namespace

TEST(DocumentedConfigurationTest, AllJsonBlocksParseAndWholeDocumentsLoad) {
    const auto blocks = extractJsonBlocks(configDocPath());
    ASSERT_GE(blocks.size(), 2u);

    size_t wholeDocCount = 0;
    size_t completeExampleCount = 0;

    for (size_t i = 0; i < blocks.size(); ++i) {
        SCOPED_TRACE("JSON block #" + std::to_string(i));
        nlohmann::json parsed;
        ASSERT_NO_THROW(parsed = nlohmann::json::parse(blocks[i])) << blocks[i];

        if (isWholeConfigDocument(parsed)) {
            ++wholeDocCount;
            auto loaded = LogAnalyzerSettings::fromJson(blocks[i]);
            if (parsed.contains("includes")) {
                ASSERT_FALSE(loaded);
                const auto dir = std::filesystem::temp_directory_path() /
                    ("log_analyzer_guide_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
                ASSERT_TRUE(std::filesystem::create_directory(dir));
                std::ofstream(dir / "common_filters.json") << R"({"filterRules": []})";
                std::ofstream(dir / "output_settings.json") << R"({"exportSettings": {"format": "csv"}})";
                std::ofstream(dir / "config.json") << blocks[i];
                loaded = LogAnalyzerSettings::fromFile(dir / "config.json");
                std::filesystem::remove_all(dir);
            }
            ASSERT_TRUE(loaded.has_value())
                << (loaded ? "" : loaded.error().front());
            EXPECT_TRUE(loaded->validate().empty());
            if (parsed.contains("includes")) {
                EXPECT_EQ(loaded->exportSettings.format, ExportFormat::CSV);
            }

            if (isCompleteExample(parsed)) {
                ++completeExampleCount;
            }
        } else if (parsed.is_object() && (parsed.contains("condition") || parsed.contains("operator"))) {
            filter::FilterExpression expr;
            auto res = filter::from_json(parsed, expr);
            ASSERT_TRUE(res.has_value()) << (res ? "" : res.error().message);
        }
    }

    EXPECT_GE(wholeDocCount, 2u);
    EXPECT_EQ(completeExampleCount, 1u);
}

TEST(DocumentedConfigurationTest, CompleteExampleLoadsExactValuesAndFiltersLogs) {
    const auto blocks = extractJsonBlocks(configDocPath());
    std::string completeBlock;
    for (const auto& block : blocks) {
        const auto parsed = nlohmann::json::parse(block);
        if (isCompleteExample(parsed)) {
            completeBlock = block;
            break;
        }
    }
    ASSERT_FALSE(completeBlock.empty()) << "Complete example block not found in docs/configuration.md";

    const auto loaded = LogAnalyzerSettings::fromJson(completeBlock);
    ASSERT_TRUE(loaded.has_value()) << (loaded ? "" : loaded.error().front());
    const LogAnalyzerSettings& settings = *loaded;
    ASSERT_TRUE(settings.validate().empty());

    // Assert export settings (catches wrong keys such as outputFile or indent).
    ASSERT_TRUE(settings.exportSettings.format.has_value());
    EXPECT_EQ(*settings.exportSettings.format, ExportFormat::JSON);
    ASSERT_TRUE(settings.exportSettings.outputPath.has_value());
    EXPECT_EQ(*settings.exportSettings.outputPath, "error_report.json");
    ASSERT_TRUE(settings.exportSettings.jsonIndent.has_value());
    EXPECT_EQ(*settings.exportSettings.jsonIndent, 2);
    ASSERT_EQ(settings.exportSettings.fieldsToExport.size(), 4u);
    EXPECT_EQ(std::get<LogEntryField>(settings.exportSettings.fieldsToExport[0].field), LogEntryField::TIMESTAMP);
    EXPECT_EQ(std::get<LogEntryField>(settings.exportSettings.fieldsToExport[1].field), LogEntryField::LEVEL);
    EXPECT_EQ(std::get<LogEntryField>(settings.exportSettings.fieldsToExport[2].field), LogEntryField::MESSAGE);
    ASSERT_TRUE(std::holds_alternative<std::string>(settings.exportSettings.fieldsToExport[3].field));
    EXPECT_EQ(std::get<std::string>(settings.exportSettings.fieldsToExport[3].field), "session");

    // Assert field mappings, including custom field name directly on "field".
    ASSERT_EQ(settings.fieldMappings.size(), 5u);
    EXPECT_EQ(std::get<LogEntryField>(settings.fieldMappings[0].field), LogEntryField::TIMESTAMP);
    EXPECT_EQ(settings.fieldMappings[0].groupIndex, std::optional<size_t>(1));
    EXPECT_EQ(std::get<LogEntryField>(settings.fieldMappings[1].field), LogEntryField::LEVEL);
    EXPECT_EQ(settings.fieldMappings[1].groupIndex, std::optional<size_t>(2));
    EXPECT_EQ(std::get<LogEntryField>(settings.fieldMappings[2].field), LogEntryField::THREAD_ID);
    EXPECT_EQ(settings.fieldMappings[2].groupIndex, std::optional<size_t>(3));
    EXPECT_EQ(std::get<LogEntryField>(settings.fieldMappings[3].field), LogEntryField::MESSAGE);
    EXPECT_EQ(settings.fieldMappings[3].groupIndex, std::optional<size_t>(4));
    ASSERT_TRUE(std::holds_alternative<std::string>(settings.fieldMappings[4].field));
    EXPECT_EQ(std::get<std::string>(settings.fieldMappings[4].field), "session");
    EXPECT_EQ(settings.fieldMappings[4].groupIndex, std::optional<size_t>(5));

    // Assert custom level mappings.
    ASSERT_EQ(settings.customLogLevelMappings.size(), 2u);
    ASSERT_TRUE(settings.customLogLevelMappings.contains("db_trace"));
    EXPECT_EQ(settings.customLogLevelMappings.at("db_trace"), LogLevel::TRACE);
    ASSERT_TRUE(settings.customLogLevelMappings.contains("warn"));
    EXPECT_EQ(settings.customLogLevelMappings.at("warn"), LogLevel::WARNING);

    // Assert filter rules.
    ASSERT_EQ(settings.filterRules.size(), 2u);
    EXPECT_EQ(settings.filterRules[0].field, LogEntryField::LEVEL);
    EXPECT_EQ(settings.filterRules[0].op, filter::FilterOperator::EQUALS);
    EXPECT_EQ(settings.filterRules[0].value, "ERROR");
    EXPECT_EQ(settings.filterRules[1].field, LogEntryField::MESSAGE);
    EXPECT_EQ(settings.filterRules[1].op, filter::FilterOperator::REGEX);
    EXPECT_EQ(settings.filterRules[1].value, "database connection failed");

    // Assert statistic configs and that each builds a working collector.
    ASSERT_EQ(settings.statisticConfigs.size(), 3u);
    EXPECT_EQ(settings.statisticConfigs[0].type, StatisticType::TOP_MESSAGES);
    EXPECT_EQ(settings.statisticConfigs[0].params.at("top_n"), "5");
    EXPECT_EQ(settings.statisticConfigs[1].type, StatisticType::TOP_N_FIELD_VALUES);
    EXPECT_EQ(settings.statisticConfigs[1].params.at("target_field"), "customFields");
    EXPECT_EQ(settings.statisticConfigs[1].params.at("custom_field_key"), "session");
    EXPECT_EQ(settings.statisticConfigs[1].params.at("top_n"), "10");
    EXPECT_EQ(settings.statisticConfigs[2].type, StatisticType::FIELD_VALUE_COUNT);
    EXPECT_EQ(settings.statisticConfigs[2].params.at("target_field"), "level");
    for (const auto& sc : settings.statisticConfigs) {
        EXPECT_NE(Statistics::createCollector(sc), nullptr);
    }

    // Verify parsing and filtering against sample lines matching the documented pattern.
    LogAnalyzer analyzer(settings);
    std::istringstream input(
        "2026-01-15 10:00:01 [ERROR] (tid:42) database connection failed on primary session=abc-123\n"
        "2026-01-15 10:00:02 [ERROR] (tid:42) cache miss on key user_1 session=abc-123\n"
        "2026-01-15 10:00:03 [warn] (tid:43) database connection failed on replica session=def-456\n"
        "2026-01-15 10:00:04 [db_trace] (tid:44) query ok session=cafe-789\n");

    const auto report = analyzer.streamIn(input, "sample.log", ParserErrorAction::Throw);
    ASSERT_TRUE(report.has_value()) << (report ? "" : report.error().message);
    EXPECT_EQ(report->successfulParses, 4u);
    EXPECT_TRUE(report->parseErrors.empty());

    const auto entries = analyzer.getEntriesView();
    ASSERT_EQ(entries.size(), 4u);
    EXPECT_EQ(entries[2].level, LogLevel::WARNING);
    EXPECT_EQ(entries[3].level, LogLevel::TRACE);
    ASSERT_TRUE(entries[0].threadId.has_value());
    EXPECT_EQ(*entries[0].threadId, "42");
    ASSERT_TRUE(entries[0].customFields.contains("session"));
    EXPECT_EQ(entries[0].customFields.at("session"), "abc-123");

    const auto filtered = analyzer.getFilteredEntries(buildRulesExpression(settings.filterRules));
    ASSERT_TRUE(filtered.has_value()) << (filtered ? "" : filtered.error().message);
    ASSERT_EQ(filtered->size(), 1u);
    EXPECT_EQ((*filtered)[0].level, LogLevel::ERROR);
    EXPECT_EQ((*filtered)[0].message, "database connection failed on primary");
    EXPECT_EQ((*filtered)[0].customFields.at("session"), "abc-123");
}
