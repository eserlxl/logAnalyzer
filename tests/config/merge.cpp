// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "config/settings.h"
#include "export/core.h"
#include "export/core.h"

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
