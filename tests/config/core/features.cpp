// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include <gmock/gmock.h>
#include "config/settings.h"
#include "export/core.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <filesystem>
#include <cstdlib>
#include <ctime>
#include <limits>

using namespace filter;

namespace fs = std::filesystem;

class ConfigCoreTest : public ::testing::Test {
protected:
    void SetUp() override {
        std::string path = (fs::canonical(fs::temp_directory_path()) / "log_analyzer_tests_XXXXXX").string();
        ASSERT_NE(::mkdtemp(path.data()), nullptr);
        testDir = path;
    }

    void TearDown() override {
        if (fs::exists(testDir)) {
            fs::remove_all(testDir);
        }
    }

    static void createTestFile(const fs::path& path, const std::string& content) {
        std::ofstream ofs(path);
        ofs << content;
    }

    static void loadAndVerify(const fs::path& path, LogAnalyzerSettings& settings, bool expandEnv = true) {
        auto result = LogAnalyzerSettings::fromFile(path, expandEnv);
        if (!result.has_value()) {
            std::string allErrors;
            for (const auto& err : result.error()) {
                allErrors += err + "\n";
            }
            FAIL() << "Failed to load config from " << path << ". Errors:\n" << allErrors;
        }
        settings = result.value();
    }

    fs::path testDir;
};

TEST_F(ConfigCoreTest, CreateDefault) {
    LogAnalyzerSettings settings = LogAnalyzerSettings::createDefault();
    ASSERT_EQ(settings.lineParsePattern, DEFAULT_LOG_REGEX_PATTERN_INTERNAL);
    ASSERT_EQ(settings.fieldMappings.size(), 3);

    auto checkField = [&](size_t index, LogEntryField expected) {
        ASSERT_TRUE(std::holds_alternative<LogEntryField>(settings.fieldMappings[index].field));
        ASSERT_EQ(std::get<LogEntryField>(settings.fieldMappings[index].field), expected);
    };

    checkField(0, LogEntryField::TIMESTAMP);
    checkField(1, LogEntryField::LEVEL);
    checkField(2, LogEntryField::MESSAGE);
    ASSERT_FALSE(settings.caseSensitiveParsing.has_value());
}

TEST_F(ConfigCoreTest, Merge) {
    LogAnalyzerSettings base = LogAnalyzerSettings::createDefault();
    LogAnalyzerSettings overlay;
    overlay.setLineParsePattern("new_pattern");
    overlay.setCaseSensitiveParsing(true);
    overlay.addFilterRule({.field=LogEntryField::MESSAGE, .op=FilterOperator::CONTAINS, .value="error"});

    base.merge(overlay);

    ASSERT_EQ(base.lineParsePattern, "new_pattern");
    ASSERT_EQ(base.caseSensitiveParsing, true);
    ASSERT_EQ(base.filterRules.size(), 1);
    ASSERT_EQ(base.filterRules[0].value, "error");
}

TEST_F(ConfigCoreTest, EnvVarExpansion) {
    // Set a test environment variable
#ifdef _WIN32
    _putenv("LOG_ANALYZER_TEST_VAR=expanded_value");
#else
    setenv("LOG_ANALYZER_TEST_VAR", "expanded_value", 1);
#endif

    std::string jsonContent = R"({
        "lineParsePattern": "^${LOG_ANALYZER_TEST_VAR} (.+) ([A-Z]+): (.*)$",
        "exportSettings": {"textFormatString": "\\$LOG_ANALYZER_TEST_VAR|\\\\$LOG_ANALYZER_TEST_VAR"},
        "filterRules": [{"field": "message", "op": "CONTAINS", "value": "${LOG_ANALYZER_TEST_VAR}"}]
    })";
    auto configPath = testDir / "config.json";
    createTestFile(configPath, jsonContent);

    LogAnalyzerSettings settings;
    loadAndVerify(configPath, settings, true);
    // Before the checks, because a failed one leaves the test.
#ifdef _WIN32
    _putenv("LOG_ANALYZER_TEST_VAR=");
#else
    unsetenv("LOG_ANALYZER_TEST_VAR");
#endif
    ASSERT_EQ(settings.lineParsePattern, "^expanded_value (.+) ([A-Z]+): (.*)$");
    EXPECT_EQ(settings.exportSettings.textFormatString, R"($LOG_ANALYZER_TEST_VAR|\\expanded_value)");
    ASSERT_EQ(settings.filterRules.size(), 1u);
    EXPECT_EQ(settings.filterRules[0].value, "expanded_value");

    createTestFile(configPath, R"({"includes": ["$LOG_ANALYZER_TEST_VAR"], "exportSettings": {"textFormatString": "$LOG_ANALYZER_TEST_VAR"}})");
    createTestFile(testDir / "$LOG_ANALYZER_TEST_VAR", "{}");
    std::set<std::string> unset;
    const auto unexpanded = LogAnalyzerSettings::fromFile(configPath, false, nullptr, &unset);
    ASSERT_TRUE(unexpanded);
    EXPECT_EQ(unexpanded->exportSettings.textFormatString, "$LOG_ANALYZER_TEST_VAR");
    EXPECT_TRUE(unset.empty());
}

TEST_F(ConfigCoreTest, ADollarSignBeforeADigitIsNoVariable) {
    const std::string pattern = R"(^(\$100|$5|[$]HOME) ([A-Z]+): (.*)$)";
    const auto path = testDir / "price.json";
    createTestFile(path, nlohmann::json{{"lineParsePattern", pattern}}.dump());
    const auto settings = LogAnalyzerSettings::fromFile(path);
    ASSERT_TRUE(settings);
    EXPECT_EQ(settings->lineParsePattern, pattern);
}

TEST_F(ConfigCoreTest, EnvVarExpansionHandlesLongBackslashRuns) {
#ifdef _WIN32
    _putenv("LA_Test_9=value");
#else
    setenv("LA_Test_9", "value", 1);
#endif
    const std::string slashes(2048, '\\');
    const std::string literal = slashes + slashes + R"(\$!|\${}|)";
    const std::string input = literal + slashes + R"($LA_Test_9|)" + slashes + R"(\${LA_Test_9}|${open${$LA_Test_9$)";
    const std::string expected = literal + slashes + "value|" + slashes + R"(${LA_Test_9}|${open${value$)";
    const auto path = testDir / "escapes.json";
    createTestFile(path, nlohmann::json{{"exportSettings", {{"textFormatString", input}}}}.dump());

    const auto start = std::clock();
    const auto settings = LogAnalyzerSettings::fromFile(path);
    // Searching again from every backslash took six seconds.
    EXPECT_LT(std::clock() - start, CLOCKS_PER_SEC);
    EXPECT_TRUE(settings);
    if (settings) EXPECT_EQ(settings->exportSettings.textFormatString, expected);
#ifdef _WIN32
    _putenv("LA_Test_9=");
#else
    unsetenv("LA_Test_9");
#endif
}

TEST_F(ConfigCoreTest, FileIncludes) {
    std::string baseJson = R"({ "version": "3.0", "lineParsePattern": "^base (.+) ([A-Z]+): (.*)$" })";
    std::string rootJson = R"({ "version": "2.1", "includes": ["base.json"], "caseSensitiveParsing": true })";

    auto rootPath = testDir / "root.json";
    createTestFile(testDir / "base.json", baseJson);
    createTestFile(rootPath, rootJson);

    LogAnalyzerSettings settings;
    loadAndVerify(rootPath, settings);
    ASSERT_EQ(settings.lineParsePattern, "^base (.+) ([A-Z]+): (.*)$");
    ASSERT_EQ(settings.caseSensitiveParsing, true);
    ASSERT_EQ(settings.version, "2.1");
}

TEST_F(ConfigCoreTest, RejectsNulInIncludeBeforeLoadingTheShorterPath) {
    const auto root = testDir / "root.json";
    createTestFile(testDir / "base.json", "{}");
    createTestFile(root, R"({"includes": ["base.json\u0000.new"]})");
    std::vector<std::string> loaded;
    const auto result = LogAnalyzerSettings::fromFile(root, false, &loaded);
    EXPECT_THAT(loaded, testing::ElementsAre(fs::canonical(root).string()));
    ASSERT_FALSE(result);
    EXPECT_THAT(result.error(), testing::ElementsAre(testing::HasSubstr("includes")));
}

TEST_F(ConfigCoreTest, RejectsNulInOutputPathFromJson) {
    const auto result = LogAnalyzerSettings::fromJson(R"({"exportSettings": {"outputPath": "\u0000file"}})");
    ASSERT_FALSE(result);
    EXPECT_THAT(result.error(), testing::ElementsAre(testing::HasSubstr("outputPath")));
}

TEST_F(ConfigCoreTest, NestedIncludeRemovesEarlierValues) {
    createTestFile(testDir / "base.json", R"({
        "exportSettings": {"format": "csv", "outputPath": "report.csv"},
        "caseSensitiveParsing": true
    })");
    createTestFile(testDir / "empty.json", "{}");
    createTestFile(testDir / "override.json", R"({
        "includes": ["empty.json"], "exportSettings": {"format": null}, "caseSensitiveParsing": null
    })");
    const auto root = testDir / "root.json";
    createTestFile(root, R"({"includes": ["base.json", "override.json"]})");

    LogAnalyzerSettings settings;
    loadAndVerify(root, settings);
    EXPECT_FALSE(settings.exportSettings.format.has_value());
    EXPECT_EQ(settings.exportSettings.outputPath, "report.csv");
    EXPECT_FALSE(settings.caseSensitiveParsing.has_value());

    createTestFile(root, R"({"caseSensitiveParsing": null})");
    const auto standalone = LogAnalyzerSettings::fromFile(root);
    ASSERT_FALSE(standalone);
    EXPECT_THAT(standalone.error(), testing::Contains(testing::HasSubstr("caseSensitiveParsing")));
}

TEST_F(ConfigCoreTest, LaterFilesOverrideAndRemoveLevelNamesIgnoringCase) {
    createTestFile(testDir / "base.json", R"({
        "customLogLevelMappings": {"err": "info", "dbg": "trace", "Warning": "warn", "ok": "info"}
    })");
    createTestFile(testDir / "override.json", R"({
        "customLogLevelMappings": {"Dbg": "debug", "WARNING": null}
    })");
    const auto root = testDir / "root.json";
    createTestFile(root, R"({
        "includes": ["base.json", "override.json"], "customLogLevelMappings": {"ERR": "error"}
    })");

    LogAnalyzerSettings settings;
    loadAndVerify(root, settings);
    EXPECT_EQ(settings.customLogLevelMappings.at("err"), LogLevel::ERROR);
    EXPECT_EQ(settings.customLogLevelMappings.at("dbg"), LogLevel::DEBUG);
    EXPECT_FALSE(settings.customLogLevelMappings.contains("warning"));
    EXPECT_EQ(settings.customLogLevelMappings.at("OK"), LogLevel::INFO);
}

TEST_F(ConfigCoreTest, IncludingFileReplacesNonEmptyArraysFromIncludedFile) {
    createTestFile(testDir / "base.json", R"({
        "lineParsePattern": "^(\\S+) (\\w+) (.*)$",
        "fieldMappings": [
            {"field": "timestamp", "groupIndex": 1},
            {"field": "level", "groupIndex": 2},
            {"field": "message", "groupIndex": 3}
        ],
        "filterRules": [{"field": "level", "op": "EQUALS", "value": "ERROR"}],
        "statisticConfigs": [{"type": "COUNT_BY_LEVEL"}],
        "exportSettings": {
            "fieldsToExport": [{"field": "timestamp"}, {"field": "level"}]
        }
    })");
    const auto root = testDir / "root.json";
    createTestFile(root, R"({
        "includes": ["base.json"],
        "fieldMappings": [{"field": "message", "groupIndex": 3}],
        "filterRules": [{"field": "message", "op": "CONTAINS", "value": "ok"}],
        "statisticConfigs": [{"type": "UNIQUE_MESSAGES"}],
        "exportSettings": {
            "fieldsToExport": [{"field": "message"}]
        }
    })");

    LogAnalyzerSettings settings;
    loadAndVerify(root, settings);
    EXPECT_EQ(settings.lineParsePattern, "^(\\S+) (\\w+) (.*)$");

    ASSERT_EQ(settings.fieldMappings.size(), 1u);
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(settings.fieldMappings[0].field));
    EXPECT_EQ(std::get<LogEntryField>(settings.fieldMappings[0].field), LogEntryField::MESSAGE);
    EXPECT_EQ(settings.fieldMappings[0].groupIndex, 3u);

    ASSERT_EQ(settings.filterRules.size(), 1u);
    EXPECT_EQ(settings.filterRules[0].field, LogEntryField::MESSAGE);
    EXPECT_EQ(settings.filterRules[0].op, FilterOperator::CONTAINS);
    EXPECT_EQ(settings.filterRules[0].value, "ok");

    ASSERT_EQ(settings.statisticConfigs.size(), 1u);
    EXPECT_EQ(settings.statisticConfigs[0].type, StatisticType::UNIQUE_MESSAGES);

    ASSERT_EQ(settings.exportSettings.fieldsToExport.size(), 1u);
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(settings.exportSettings.fieldsToExport[0].field));
    EXPECT_EQ(std::get<LogEntryField>(settings.exportSettings.fieldsToExport[0].field), LogEntryField::MESSAGE);
}

TEST_F(ConfigCoreTest, RejectsUnknownKeysBeforeIncludesAreMerged) {
    const auto root = testDir / "root.json";
    const auto included = testDir / "base.json";
    createTestFile(root, R"({"includes": ["base.json"], "filterRules": []})");
    createTestFile(included, R"({
        "filterRules": [{"field": "level", "op": "EQUALS", "value": "INFO", "casesensitive": true}]
    })");
    const auto result = LogAnalyzerSettings::fromFile(root);
    ASSERT_FALSE(result);
    ASSERT_EQ(result.error().size(), 1u);
    EXPECT_EQ(result.error().front(), "Unknown key 'casesensitive' in filterRules in file: " + included.string());
}

TEST_F(ConfigCoreTest, NamesAllLoadedFilesWhenAValueIsWrong) {
    const auto root = testDir / "root.json";
    const auto included = testDir / "base.json";
    const std::string message = "Error parsing 'exportSettings': 'includeHeader' must be a boolean or null.";
    createTestFile(included, R"({"exportSettings": {"includeHeader": "false"}})");
    for (const auto* text : {R"({"includes": ["base.json"]})", R"({"includes": ["base.json", "base.json"]})"}) {
        createTestFile(root, text);
        EXPECT_EQ(LogAnalyzerSettings::fromFile(root).error(),
                  (std::vector{message, "The error can be in any of these files: " + root.string() + ", " + included.string()}));
    }
    EXPECT_EQ(LogAnalyzerSettings::fromFile(included).error(), std::vector{message});
}

TEST_F(ConfigCoreTest, RejectsUnknownKeysInEachConfigurationSection) {
    const std::pair<const char*, const char*> cases[] = {
        {R"({"filterRule": []})", "Unknown key 'filterRule'"},
        {R"({"fieldMappings": [{"field": "message", "groupIndex": 1, "format": []}]})",
         "Unknown key 'format' in fieldMappings"},
        {R"({"filterRules": [{"field": "level", "op": "EQUALS", "value": "INFO", "casesensitive": true}]})",
         "Unknown key 'casesensitive' in filterRules"},
        {R"({"exportSettings": {"outputFile": "out.json"}})", "Unknown key 'outputFile' in exportSettings"},
        {R"({"exportSettings": {"fieldsToExport": [{"field": "level", "header": "severity"}]}})",
         "Unknown key 'header' in fieldsToExport"},
        {R"({"statisticConfigs": [{"type": "TOP_MESSAGES", "parameters": {"top_n": "5"}}]})",
         "Unknown key 'parameters' in statisticConfigs"},
        {R"({"rootFilterExpression": {"condition": {
            "field": "message", "op": "CONTAINS", "value": "a", "casesensitive": true}}})",
         "Error parsing 'rootFilterExpression': Unknown key 'casesensitive' in FilterCondition."},
        // A section of the wrong type is reported as such, not by the keys in it.
        {R"({"filterRules": {"level": "ERROR"}})", "Invalid type for 'filterRules'. Expected array."},
        {R"({"exportSettings": [{"outputFile": "out.json"}]})", "Invalid type for 'exportSettings'. Expected object."},
    };
    for (const auto& [input, message] : cases) {
        const auto result = LogAnalyzerSettings::fromJson(input);
        ASSERT_FALSE(result) << input;
        EXPECT_EQ(result.error(), std::vector<std::string>{message});
    }
}

TEST_F(ConfigCoreTest, DeepNestingIsRefusedBeforeItUsesUpTheStack) {
    const auto nested = [](size_t groups) {
        const std::string group = R"({"operator":"AND","operands":[)";
        std::string text = R"({"rootFilterExpression":)";
        for (size_t i = 0; i < groups; ++i) text += group;
        text += R"({"condition":{"field":"message","op":"CONTAINS","value":"a"}})";
        for (size_t i = 0; i < groups; ++i) text += "]}";
        return text + "}";
    };
    const auto settings = LogAnalyzerSettings::fromJson(nested(50));
    ASSERT_TRUE(settings) << settings.error().front();
    EXPECT_TRUE(LogAnalyzerSettings::fromJson(settings->toJson()));

    const std::string limit = "JSON nesting exceeds the limit of 256 levels.";
    for (const size_t groups : {128, 50000}) {
        const auto text = nested(groups);
        const auto refused = LogAnalyzerSettings::fromJson(text);
        ASSERT_FALSE(refused) << groups;
        EXPECT_TRUE(refused.error().front().contains(limit)) << refused.error().front();

        createTestFile(testDir / "deep.json", text);
        createTestFile(testDir / "main.json", R"({"includes":["deep.json"]})");
        for (const auto* file : {"deep.json", "main.json"}) {
            const auto fromFile = LogAnalyzerSettings::fromFile(testDir / file);
            ASSERT_FALSE(fromFile) << file;
            EXPECT_TRUE(fromFile.error().front().contains(limit)) << fromFile.error().front();
        }
    }
}

TEST_F(ConfigCoreTest, IntegersBeyond64BitsKeepTheirDigits) {
    for (const std::string text : {
             R"({"rootFilterExpression":{"condition":{"field":"user","op":"IN","value":[109876543210987654321]}}})",
             R"({"rootFilterExpression":{"condition":{"field":"user","op":"EQUALS","value":109876543210987654321}}})"}) {
        SCOPED_TRACE(text);
        createTestFile(testDir / "main.json", text);
        for (const auto& settings : {LogAnalyzerSettings::fromJson(text), LogAnalyzerSettings::fromFile(testDir / "main.json")}) {
            ASSERT_TRUE(settings) << settings.error().front();
            LogEntry entry;
            entry.customFields["user"] = "109876543210987654321";
            EXPECT_EQ(settings->rootFilterExpression->evaluate(entry), true);
            entry.customFields["user"] = "109876543210987654322";
            EXPECT_EQ(settings->rootFilterExpression->evaluate(entry), false);
        }
    }
    for (const auto* number : {R"({"version":109876543210987654321})",
                               R"({"rootFilterExpression":{"condition":{"field":"user","op":"REGEX","value":4.5}}})"}) {
        EXPECT_FALSE(LogAnalyzerSettings::fromJson(number)) << number;
    }
}

TEST_F(ConfigCoreTest, CompactExportSettingsRoundTrip) {
    auto settings = LogAnalyzerSettings::createDefault();
    settings.exportSettings.format = ExportFormat::JSON;
    settings.exportSettings.jsonIndent = -1;
    settings.exportSettings.fieldsToExport.emplace_back("id", "custom ID");

    const auto restored = LogAnalyzerSettings::fromJson(settings.toJson());
    ASSERT_TRUE(restored) << (restored ? "" : restored.error().front());
    EXPECT_EQ(restored->exportSettings.format, ExportFormat::JSON);
    EXPECT_EQ(restored->exportSettings.jsonIndent, std::nullopt);
    ASSERT_EQ(restored->exportSettings.fieldsToExport.size(), 1u);
    EXPECT_EQ(restored->exportSettings.fieldsToExport[0].field, settings.exportSettings.fieldsToExport[0].field);
}

TEST_F(ConfigCoreTest, WrittenLevelsAndSizesCanBeReadBack) {
    LogAnalyzerSettings settings;
    settings.customLogLevelMappings = {{"", LogLevel::INFO}, {"mark", LogLevel::UNKNOWN}, {"err", LogLevel::ERROR}};
    settings.maxMultilineBufferSize = std::numeric_limits<size_t>::max();
    const auto restored = LogAnalyzerSettings::fromJson(settings.toJson());
    ASSERT_TRUE(restored.has_value()) << ::testing::PrintToString(restored.error());
    EXPECT_EQ(restored->customLogLevelMappings, settings.customLogLevelMappings);
    EXPECT_EQ(restored->maxMultilineBufferSize, settings.maxMultilineBufferSize);
}

TEST_F(ConfigCoreTest, RootOverridesInclude) {
    std::string baseJson = R"({ "lineParsePattern": "^base (.+) ([A-Z]+): (.*)$", "caseSensitiveParsing": true })";
    std::string rootJson = R"({ "includes": ["base.json"], "lineParsePattern": "^root (.+) ([A-Z]+): (.*)$" })";

    auto rootPath = testDir / "root.json";
    createTestFile(testDir / "base.json", baseJson);
    createTestFile(rootPath, rootJson);

    LogAnalyzerSettings settings;
    loadAndVerify(rootPath, settings);
    // Root value should override included value
    ASSERT_EQ(settings.lineParsePattern, "^root (.+) ([A-Z]+): (.*)$");
    // Value from base should persist if not in root
    ASSERT_EQ(settings.caseSensitiveParsing, true);
}

TEST_F(ConfigCoreTest, PartialMergePreservesValues) {
    LogAnalyzerSettings base = LogAnalyzerSettings::createDefault();
    base.setCaseSensitiveParsing(true);
    base.setLineParsePattern("base_pattern");
    
    LogAnalyzerSettings overlay;
    // overlay has default values for caseSensitiveParsing (std::nullopt) and lineParsePattern (DEFAULT)
    
    base.merge(overlay);
    
    // Values should be preserved if overlay doesn't specify them
    EXPECT_TRUE(base.caseSensitiveParsing.value_or(false));
    EXPECT_EQ(base.lineParsePattern, "base_pattern");
}

TEST_F(ConfigCoreTest, ExportSettingsMerge) {
    LogAnalyzerSettings base = LogAnalyzerSettings::createDefault();
    base.exportSettings.outputPath = "base_output.log";
    base.exportSettings.format = ExportFormat::JSON;
    base.exportSettings.fieldsToExport.emplace_back(LogEntryField::MESSAGE);
    base.exportSettings.includeHeader = true;
    
    LogAnalyzerSettings overlay;
    overlay.exportSettings.outputPath = "overlay_output.log";
    overlay.exportSettings.fieldsToExport.emplace_back(LogEntryField::LEVEL, "severity");
    overlay.exportSettings.includeHeader = false;
    overlay.exportSettings.jsonIndent = 0;
    overlay.exportSettings.separator = '|';
    overlay.exportSettings.textFormatString = "{host}";
    // overlay.exportSettings.format is nullopt
    
    base.merge(overlay);
    
    EXPECT_EQ(base.exportSettings.outputPath, "overlay_output.log");
    EXPECT_EQ(base.exportSettings.format, ExportFormat::JSON);
    ASSERT_EQ(base.exportSettings.fieldsToExport.size(), 1u);
    EXPECT_EQ(base.exportSettings.fieldsToExport.front().customHeader, "severity");
    EXPECT_EQ(base.exportSettings.includeHeader, false);
    EXPECT_EQ(base.exportSettings.jsonIndent, 0);
    EXPECT_EQ(base.exportSettings.separator, '|');
    EXPECT_EQ(base.exportSettings.textFormatString, "{host}");
}

TEST_F(ConfigCoreTest, AdditiveCollectionMerge) {
    LogAnalyzerSettings base = LogAnalyzerSettings::createDefault();
    base.filterRules.push_back({LogEntryField::LEVEL, FilterOperator::EQUALS, "ERROR"});
    
    LogAnalyzerSettings overlay;
    overlay.filterRules.push_back({LogEntryField::MESSAGE, FilterOperator::CONTAINS, "critical"});
    
    base.merge(overlay);
    
    ASSERT_EQ(base.filterRules.size(), 2);
    EXPECT_EQ(base.filterRules[0].value, "ERROR");
    EXPECT_EQ(base.filterRules[1].value, "critical");
}

TEST_F(ConfigCoreTest, CircularIncludeDetection) {
    std::string file1Json = R"({ "includes": ["file2.json"] })";
    std::string file2Json = R"({ "includes": ["file1.json"] })";

    auto path1 = testDir / "file1.json";
    auto path2 = testDir / "file2.json";

    createTestFile(path1, file1Json);
    createTestFile(path2, file2Json);

    auto result = LogAnalyzerSettings::fromFile(path1);
    ASSERT_FALSE(result.has_value());
    ASSERT_THAT(result.error(), testing::Contains(testing::HasSubstr("Circular include detected")));
}

TEST_F(ConfigCoreTest, IncludesAreLimitedInDepthAndNumber) {
    const auto include = [&](const std::string& name, const std::string& next, size_t times) {
        createTestFile(testDir / name, nlohmann::json{{"includes", std::vector<std::string>(times, next)}}.dump());
    };
    const auto expectRefused = [&](const std::string& start, const std::string& end) {
        const auto settings = LogAnalyzerSettings::fromFile(testDir / start);
        ASSERT_FALSE(settings);
        EXPECT_EQ(settings.error(), std::vector{"Includes exceed the limit of 64 levels or 1024 loaded files in file: " +
                                                (std::filesystem::canonical(testDir) / end).string()});
    };
    createTestFile(testDir / "65.json", R"({"parserErrorAction":"Throw"})");
    for (int level = 1; level < 65; ++level) include(std::to_string(level) + ".json", std::to_string(level + 1) + ".json", 1);
    include("0.json", "1.json", 2);
    include("many.json", "65.json", 1024);
    for (const auto* name : {"1.json", "many.json"}) {
        const auto settings = LogAnalyzerSettings::fromFile(testDir / name);
        ASSERT_TRUE(settings) << settings.error().front();
        EXPECT_EQ(settings->parserErrorAction, ParserErrorAction::Throw);
    }
    expectRefused("0.json", "64.json");
    include("many.json", "65.json", 1025);
    expectRefused("many.json", "many.json");
}

TEST_F(ConfigCoreTest, ComprehensiveMerge) {
    LogAnalyzerSettings base;
    base.setLineParsePattern("base_pattern");
    base.setCaseSensitiveParsing(false);
    base.parserErrorAction = ParserErrorAction::Warn;
    base.maxMultilineBufferSize = 1024;
    
    LogAnalyzerSettings overlay;
    overlay.setLineParsePattern("overlay_pattern");
    overlay.setCaseSensitiveParsing(true);
    overlay.setLogEntryStartPattern("start_pattern");
    overlay.parserErrorAction = ParserErrorAction::Throw;
    overlay.maxMultilineBufferSize = 2048;
    
    base.merge(overlay);
    
    EXPECT_EQ(base.lineParsePattern, "overlay_pattern");
    EXPECT_TRUE(base.caseSensitiveParsing.value());
    EXPECT_EQ(base.logEntryStartPattern.value(), "start_pattern");
    EXPECT_EQ(base.parserErrorAction, ParserErrorAction::Throw);
    EXPECT_EQ(base.maxMultilineBufferSize, 2048);
}

TEST_F(ConfigCoreTest, AdvancedMerge) {
    LogAnalyzerSettings base;
    base.statisticConfigs.push_back({StatisticType::UNIQUE_MESSAGES, {}});
    
    LogAnalyzerSettings overlay;
    overlay.statisticConfigs.push_back({StatisticType::TOP_MESSAGES, {{"top_n", "5"}}});
    filter::FilterExpression expr(filter::FilterLogicalOperator::AND);
    overlay.rootFilterExpression = expr;
    
    base.merge(overlay);
    
    ASSERT_EQ(base.statisticConfigs.size(), 2);
    EXPECT_EQ(base.statisticConfigs[0].type, StatisticType::UNIQUE_MESSAGES);
    EXPECT_EQ(base.statisticConfigs[1].type, StatisticType::TOP_MESSAGES);
    EXPECT_EQ(base.statisticConfigs[1].params.at("top_n"), "5");
    ASSERT_TRUE(base.rootFilterExpression.has_value());
    EXPECT_EQ(base.rootFilterExpression->getLogicalOperator(), filter::FilterLogicalOperator::AND);
}

TEST_F(ConfigCoreTest, MissingIncludeDetection) {
    std::string rootJson = R"({ "includes": ["non_existent.json"] })";
    auto rootPath = testDir / "root.json";
    createTestFile(rootPath, rootJson);

    auto result = LogAnalyzerSettings::fromFile(rootPath);
    ASSERT_FALSE(result.has_value());
    ASSERT_THAT(result.error(), testing::Contains(testing::HasSubstr("Failed to resolve include path")));
}

TEST_F(ConfigCoreTest, RejectsDirectoryAndEmptyIncludesWithoutThrowing) {
    auto dirResult = LogAnalyzerSettings::fromFile(testDir);
    ASSERT_FALSE(dirResult.has_value());
    EXPECT_THAT(dirResult.error(), testing::Contains(testing::AllOf(
        testing::HasSubstr(testDir.string()),
        testing::HasSubstr("directory"))));

    const auto dotConfig = testDir / "dot.json";
    createTestFile(dotConfig, R"({ "includes": ["."] })");
    auto dotResult = LogAnalyzerSettings::fromFile(dotConfig);
    ASSERT_FALSE(dotResult.has_value());
    EXPECT_THAT(dotResult.error(), testing::Contains(testing::AllOf(
        testing::HasSubstr(fs::canonical(testDir).string()),
        testing::HasSubstr("directory"))));

    const auto emptyConfig = testDir / "empty.json";
    createTestFile(emptyConfig, R"({ "includes": [""] })");
    auto emptyResult = LogAnalyzerSettings::fromFile(emptyConfig);
    ASSERT_FALSE(emptyResult.has_value());
    EXPECT_THAT(emptyResult.error(), testing::Contains(testing::AllOf(
        testing::HasSubstr(fs::canonical(emptyConfig).string()),
        testing::HasSubstr("empty"))));

#ifndef _WIN32
    unsetenv("LA_TEST_UNSET_INCLUDE_UNIT");
#endif
    const auto unsetConfig = testDir / "unset.json";
    createTestFile(unsetConfig, R"({ "includes": ["${LA_TEST_UNSET_INCLUDE_UNIT}"] })");
    auto unsetResult = LogAnalyzerSettings::fromFile(unsetConfig);
    ASSERT_FALSE(unsetResult.has_value());
    EXPECT_THAT(unsetResult.error(), testing::Contains(testing::AllOf(
        testing::HasSubstr(fs::canonical(unsetConfig).string()),
        testing::HasSubstr("empty"))));
}
