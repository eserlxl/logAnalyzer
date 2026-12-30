// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "config/settings.h"
#include "config/utils.h"
#include "core/log/parser.h"
#include "export/core.h"
#include <sstream>

TEST(MergeTest, PartialMergeDoesNotOverwriteDefaults) {
    LogAnalyzerSettings base;
    base.setCaseSensitiveParsing(true); // Non-default
    ExportSettings es;
    es.format = ExportFormat::JSON;
    base.setExportSettings(es);

    LogAnalyzerSettings overlay; // Default constructed (partials)
    // overlay.caseSensitiveParsing is nullopt
    // overlay.exportSettings.format is nullopt

    base.merge(overlay);

    // This assertion SHOULD PASS with the fix
    ASSERT_TRUE(base.caseSensitiveParsing.has_value());
    EXPECT_TRUE(base.caseSensitiveParsing.value()); 
    
    ASSERT_TRUE(base.exportSettings.format.has_value());
    EXPECT_EQ(base.exportSettings.format.value(), ExportFormat::JSON);
}

TEST(MergeTest, AnEmptyOverlayKeepsEverySettingAndAFullOneSetsEach) {
    const auto full = LogAnalyzerSettings::fromJson(R"({
        "version": "2.1",
        "lineParsePattern": "^(.+) (.+): (.*)$", "logEntryStartPattern": "^INFO", "caseSensitiveParsing": false,
        "maxMultilineBufferSize": 4096, "parserErrorAction": "Throw", "customLogLevelMappings": {"NOTICE": "INFO"},
        "fieldMappings": [{"field": "timestamp", "groupIndex": 1, "formats": ["%F"]},
                          {"field": "level", "groupIndex": 3}, {"field": "message", "groupIndex": 2}],
        "filterRules": [{"field": "message", "op": "CONTAINS", "value": "x"}],
        "rootFilterExpression": {"condition": {"field": "level", "op": "EQUALS", "value": "INFO"}},
        "statisticConfigs": [{"type": "UNIQUE_MESSAGES"}],
        "exportSettings": {"outputPath": "a.csv", "format": "CSV", "fieldsToExport": [{"field": "level"}],
                           "includeHeader": false, "jsonIndent": 1, "separator": ";", "textFormatString": "{level}",
                           "useAnsiColors": true, "sortBy": "level", "sortOrder": "desc", "includeSummary": false}
    })").value();
    auto kept = full;
    LogAnalyzerSettings empty;
    empty.version = "3.0";
    kept.merge(empty);
    EXPECT_EQ(kept.version, "2.1");
    EXPECT_EQ(kept.toJson(), full.toJson());
    LogAnalyzerSettings filled;
    filled.merge(full);
    EXPECT_EQ(filled.version, "1.0");
    filled.version = full.version;
    EXPECT_EQ(filled.toJson(), full.toJson());
}

TEST(MergeTest, RecognitionAndOriginalTextAreIndependentOptIns) {
    LogAnalyzerSettings settings, overlay;
    overlay.recognizeFormats = true;
    settings.merge(overlay);
    const std::string line = "[WARN] low disk";
    auto parser = DefaultLogParser::create(settings).value();
    auto entry = parser->parseLine(line, 1, "in").value();
    EXPECT_EQ(entry.level, LogLevel::WARNING);
    EXPECT_FALSE(entry.raw);

    LogAnalyzerSettings keep;
    keep.exportSettings.keepRecognizedText = true;
    settings.merge(keep);
    settings.merge({});
    parser = DefaultLogParser::create(settings).value();
    entry = parser->parseLine(line, 1, "in").value();
    EXPECT_EQ(entry.raw, line);
    std::ostringstream out;
    Exporter{}.exportLogEntry(out, entry, settings.exportSettings);
    EXPECT_EQ(out.str(), line + '\n');
    EXPECT_FALSE(parser->parseLine("2026-12-20 10:00:00 INFO: ok", 2, "in").value().raw);
}

TEST(MergeTest, AnEmptyStartPatternReplacesTheInheritedOne) {
    auto settings = LogAnalyzerSettings::fromJson(R"({"logEntryStartPattern": "^INFO"})").value();
    settings.merge(LogAnalyzerSettings::fromJson(R"({"logEntryStartPattern": ""})").value());
    EXPECT_EQ(settings.logEntryStartPattern, "");
}

TEST(MergeTest, PartialMergePreservesCustomFieldMappings) {
    LogAnalyzerSettings base;
    base.clearFieldMappings()
        .addFieldMapping(LogEntryField::MESSAGE, 1)
        .addFieldMapping(LogEntryField::TIMESTAMP, 2, "%H:%M")
        .addFieldMapping("user", 3);
    LogAnalyzerSettings overlay;
    overlay.setCaseSensitiveParsing(false);

    base.merge(overlay);

    EXPECT_EQ(base.caseSensitiveParsing, false);
    ASSERT_EQ(base.fieldMappings.size(), 3u);
    EXPECT_EQ(base.fieldMappings[0].groupIndex, 1u);
    EXPECT_EQ(base.fieldMappings[1].groupIndex, 2u);
    EXPECT_EQ(base.fieldMappings[1].formats, std::vector<std::string>{"%H:%M"});
    EXPECT_EQ(std::get<std::string>(base.fieldMappings[2].field), "user");

    overlay.addFieldMapping(LogEntryField::TIMESTAMP, 1, "%F");
    base.merge(overlay);
    ASSERT_EQ(base.fieldMappings.size(), 4u);
    EXPECT_EQ(base.fieldMappings[0].groupIndex, 3u);
    EXPECT_EQ(base.fieldMappings[1].formats, std::vector<std::string>{"%F"});
    EXPECT_EQ(std::get<std::string>(base.fieldMappings[2].field), "user");
    EXPECT_EQ(std::get<LogEntryField>(base.fieldMappings[3].field), LogEntryField::LEVEL);
}

TEST(MergeTest, AKeyMakesADefaultMappingANewOne) {
    LogAnalyzerSettings base;
    LogAnalyzerSettings overlay;
    overlay.fieldMappings[2].key = "log";
    base.merge(overlay);
    EXPECT_EQ(base.fieldMappings[2].key, "log");
}

TEST(MergeTest, ReplacedFieldsKeepTheirPlaceAndNewFieldsTheirOrder) {
    std::vector<FieldMapping> base{{"a", 1}, {"b", 2}, {"a", 3}, {"c", 4}};
    ConfigUtils::mergeFieldMappings(base, {{"d", 5}, {"a", 6}, {"e", 7}, {"d", 8}, {"a", 9}});
    std::string merged;
    for (const auto& mapping : base) {
        merged += std::get<std::string>(mapping.field) + std::to_string(mapping.groupIndex.value()) + ' ';
    }
    EXPECT_EQ(merged, "a6 a9 b2 c4 d5 e7 d8 ");
}

TEST(MergeTest, AGroupAndAKeyOfOneFieldLeaveEachOtherAlone) {
    const auto names = [](const std::vector<FieldMapping>& mappings) {
        std::string text;
        for (const auto& mapping : mappings) {
            if (mapping.groupIndex) text += std::to_string(*mapping.groupIndex);
            text += mapping.key.value_or("") + ' ';
        }
        return text;
    };
    LogAnalyzerSettings settings;
    settings.merge(LogAnalyzerSettings::fromJson(R"({"fieldMappings": [{"key": "log", "field": "message"}]})").value());
    EXPECT_EQ(names(settings.fieldMappings), "1 2 3 log ");
    settings.addFieldMapping(LogEntryField::MESSAGE, 4);
    EXPECT_EQ(names(settings.fieldMappings), "1 2 4 log ");

    std::vector<FieldMapping> base{{"a", 1}, {"a", 2}};
    base[1].key = "both";
    std::vector<FieldMapping> mappings{{"a", 3}, {"a", std::nullopt}};
    mappings[1].key = "key";
    ConfigUtils::mergeFieldMappings(base, mappings);
    EXPECT_EQ(names(base), "3 key ");

    // Among the keys of one field the last one wins, so the new ones keep their order.
    base = {{"a", 1}, {"b", 2}};
    mappings = {{"a", std::nullopt}, {"a", 3}};
    mappings[0].key = "first";
    mappings[1].key = "last";
    ConfigUtils::mergeFieldMappings(base, mappings);
    EXPECT_EQ(names(base), "first 3last 2 ");
}

TEST(MergeTest, CollectionMergeIsAdditive) {
    LogAnalyzerSettings base;
    base.clearFieldMappings();
    base.addFieldMapping(LogEntryField::TIMESTAMP, 1);
    base.customLogLevelMappings["WRN"] = LogLevel::ERROR;

    LogAnalyzerSettings overlay;
    overlay.clearFieldMappings();
    overlay.addFieldMapping(LogEntryField::MESSAGE, 2);
    overlay.customLogLevelMappings["wrn"] = LogLevel::INFO;

    base.merge(overlay);

    // Should be 2, because we append now
    EXPECT_EQ(base.fieldMappings.size(), 2);
    ASSERT_EQ(base.customLogLevelMappings.size(), 1u);
    EXPECT_EQ(base.customLogLevelMappings.at("wrn"), LogLevel::INFO);
    EXPECT_EQ(base.customLogLevelMappings.at("WRN"), LogLevel::INFO);
}
