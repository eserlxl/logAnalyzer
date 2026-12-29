// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "helper.h"
#include "config/cli.h"
#include "export/core.h"
#include "filter/types.h"
#include <iterator>
#include <limits>
#include <sstream>

using json = nlohmann::json;

// =============================================================================================================
// ExportSettings JSON Serialization/Deserialization Tests
// =============================================================================================================
TEST(ExportSettingsTest, DefaultConstructor) {
    ExportSettings settings;
    EXPECT_FALSE(settings.outputPath.has_value());
    EXPECT_FALSE(settings.format.has_value());
    ASSERT_TRUE(settings.fieldsToExport.empty()); // Should be empty by default now
    ASSERT_FALSE(settings.includeHeader.has_value());
    ASSERT_FALSE(settings.jsonIndent.has_value());
    ASSERT_FALSE(settings.separator.has_value());
    ASSERT_FALSE(settings.textFormatString.has_value());
    ASSERT_FALSE(settings.useAnsiColors.has_value());
}

TEST(ExportSettingsTest, MergedCliOptionsControlExporterOutput) {
    const char* args[] = {"logAnalyzer", "-", "--csv-sep", ";", "--text-format", "{level}/{message}",
                          "--color", "never", "--pretty=false"};
    const auto parsed = CLIConfig::parseCLI(std::size(args), args);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().message;

    ExportSettings settings;
    settings.fieldsToExport = {{LogEntryField::LEVEL}, {LogEntryField::MESSAGE}};
    settings.separator = '|';
    settings.textFormatString = "{message}";
    settings.useAnsiColors = true;
    settings.jsonIndent = 2;
    settings.includeSummary = false;
    settings.merge(parsed->first.exportSettings);

    Exporter exporter;
    const std::vector entries{createLogEntry(1, LogLevel::INFO, "hello")};
    std::ostringstream text, csv, jsonOutput;
    settings.format = ExportFormat::PLAINTEXT;
    exporter.exportLogEntries(text, entries, settings);
    EXPECT_EQ(text.str(), "INFO/hello\n");
    settings.format = ExportFormat::CSV;
    exporter.exportLogEntries(csv, entries, settings);
    EXPECT_EQ(csv.str(), "LEVEL;MESSAGE\nINFO;hello\n");
    settings.format = ExportFormat::JSON;
    exporter.exportLogEntries(jsonOutput, entries, settings);
    EXPECT_EQ(jsonOutput.str(), "{\"entries\":[{\"LEVEL\":\"INFO\",\"MESSAGE\":\"hello\"}]}\n");
}

TEST(ExportSettingsTest, ToJson) {
    ExportSettings es;
    es.outputPath = "test.json";
    es.format = ExportFormat::JSON;
    es.includeHeader = false;
    es.jsonIndent = 2;
    es.separator = ';';
    es.textFormatString = "[{level}] {message}";
    es.useAnsiColors = true;
    es.sortBy = filter::SortBy::MESSAGE;
    es.sortOrder = filter::SortOrder::DESCENDING;
    es.includeSummary = false;
    es.fieldsToExport.emplace_back(LogEntryField::MESSAGE, "LogMessage");

    json j = es;
    ASSERT_EQ(j["outputPath"], "test.json");
    ASSERT_EQ(j["format"], "JSON");
    ASSERT_EQ(j["includeHeader"], false);
    ASSERT_EQ(j["jsonIndent"], 2);
    ASSERT_EQ(j["separator"], ";");
    ASSERT_EQ(j["textFormatString"], "[{level}] {message}");
    ASSERT_EQ(j["useAnsiColors"], true);
    ASSERT_EQ(j["sortBy"], "MESSAGE");
    ASSERT_EQ(j["sortOrder"], "DESCENDING");
    ASSERT_EQ(j["includeSummary"], false);
    ASSERT_EQ(j["fieldsToExport"].size(), 1);
    ASSERT_EQ(j["fieldsToExport"][0]["field"], "MESSAGE");
}

TEST(ExportSettingsTest, FromJsonValid) {
    json j = {
        {"outputPath", "another.csv"},
        {"format", "CSV"},
        {"includeHeader", false},
        {"jsonIndent", 3},
        {"separator", "|"},
        {"textFormatString", "{message}"},
        {"useAnsiColors", true},
        {"sortBy", "source_file"},
        {"sortOrder", "asc"},
        {"includeSummary", false},
        {"fieldsToExport", {
            {{"field", "ID"}, {"customHeader", "EntryID"}},
            {{"field", "MESSAGE"}}
        }}
    };
    ExportSettings es = j.get<ExportSettings>();
    ASSERT_EQ(es.outputPath, "another.csv");
    ASSERT_EQ(es.format, ExportFormat::CSV);
    EXPECT_FALSE(es.includeHeader.value());
    ASSERT_TRUE(es.jsonIndent.has_value());
    ASSERT_EQ(es.jsonIndent.value(), 3);
    ASSERT_EQ(es.separator, '|');
    ASSERT_EQ(es.textFormatString, "{message}");
    ASSERT_EQ(es.useAnsiColors, true);
    EXPECT_EQ(es.sortBy, filter::SortBy::SOURCE);
    EXPECT_EQ(es.sortOrder, filter::SortOrder::ASCENDING);
    EXPECT_EQ(es.includeSummary, false);
    ASSERT_EQ(es.fieldsToExport.size(), 2);
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(es.fieldsToExport[0].field));
    ASSERT_EQ(std::get<LogEntryField>(es.fieldsToExport[0].field), LogEntryField::ID);
    ASSERT_EQ(es.fieldsToExport[0].customHeader, "EntryID");
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(es.fieldsToExport[1].field));
    ASSERT_EQ(std::get<LogEntryField>(es.fieldsToExport[1].field), LogEntryField::MESSAGE);
}

TEST(ExportSettingsTest, CustomFieldNamesRoundTrip) {
    ExportSettings settings;
    settings.fieldsToExport.emplace_back("id", "custom ID");
    settings.fieldsToExport.emplace_back("custom.x");
    settings.fieldsToExport.emplace_back("user");
    settings.customSortField = "user ";

    const json serialized = settings;
    const auto& fields = serialized.at("fieldsToExport");
    EXPECT_EQ(fields.at(0).at("field"), "custom.id");
    EXPECT_EQ(fields.at(1).at("field"), "custom.custom.x");
    EXPECT_EQ(fields.at(2).at("field"), "user");

    const auto loaded = serialized.get<ExportSettings>();
    ASSERT_EQ(loaded.fieldsToExport.size(), settings.fieldsToExport.size());
    for (std::size_t i = 0; i < loaded.fieldsToExport.size(); ++i) {
        EXPECT_EQ(loaded.fieldsToExport[i].field, settings.fieldsToExport[i].field);
    }
    EXPECT_EQ(loaded.fieldsToExport[0].customHeader, "custom ID");
    EXPECT_EQ(loaded.fieldsToExport[1].customHeader, "custom.x");
    EXPECT_EQ(loaded.fieldsToExport[2].customHeader, "");
    EXPECT_EQ(loaded.customSortField, settings.customSortField);
}

TEST(ExportSettingsTest, FromJsonInvalidOutputPathType) {
    json j = {{"outputPath", 123}};
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonRefusesAnEmptyOutputPath) {
    const nlohmann::json j = {{"outputPath", ""}};
    EXPECT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonOutputPathNullResetsOptional) {
    json j = {{"outputPath", nullptr}};
    ExportSettings es;
    es.outputPath = "old.json";
    j.get_to(es);
    ASSERT_FALSE(es.outputPath.has_value());
}

TEST(ExportSettingsTest, FromJsonRejectsNonObjectRoot) {
    json j = json::array({1, 2, 3});
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonInvalidFormatType) {
    json j = {{"format", 123}};
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonInvalidFormatValue) {
    json j = {{"format", "UNKNOWN_FORMAT"}};
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonIgnoresBlanksAroundTheFormat) {
    EXPECT_EQ(nlohmann::json({{"format", " Json\n"}}).get<ExportSettings>().format, ExportFormat::JSON);
}

TEST(ExportSettingsTest, FromJsonFormatNullResetsOptional) {
    json j = {{"format", nullptr}};
    ExportSettings es;
    es.format = ExportFormat::CSV;
    j.get_to(es);
    ASSERT_FALSE(es.format.has_value());
}

TEST(ExportSettingsTest, FromJsonInvalidFieldsToExportType) {
    json j = {{"fieldsToExport", "not_an_array"}};
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonFieldsToExportNullClearsFieldList) {
    json j = {{"fieldsToExport", nullptr}};
    ExportSettings es;
    es.fieldsToExport.emplace_back(LogEntryField::MESSAGE);
    j.get_to(es);
    ASSERT_TRUE(es.fieldsToExport.empty());
}

TEST(ExportSettingsTest, FromJsonInvalidIncludeHeaderType) {
    json j = {{"includeHeader", "not_a_boolean"}};
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonIncludeHeaderNullResetsOptional) {
    json j = {{"includeHeader", nullptr}};
    ExportSettings es;
    es.includeHeader = false;
    j.get_to(es);
    ASSERT_FALSE(es.includeHeader.has_value());
}

TEST(ExportSettingsTest, FromJsonInvalidJsonIndentType) {
    json j = {{"jsonIndent", "not_an_int"}};
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonJsonIndentNullResetsOptional) {
    json j = {{"jsonIndent", nullptr}};
    ExportSettings es;
    es.jsonIndent = 2;
    j.get_to(es);
    ASSERT_FALSE(es.jsonIndent.has_value());
}

TEST(ExportSettingsTest, FromJsonJsonIndentRejectsNegativeValue) {
    json j = {{"jsonIndent", -1}};
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonChecksIndentBeforeNarrowing) {
    json j;
    for (const int indent : {0, 1024}) {
        j["jsonIndent"] = indent;
        EXPECT_EQ(j.get<ExportSettings>().jsonIndent, indent);
        EXPECT_EQ(json::parse(j.dump()).get<ExportSettings>().jsonIndent, indent);
    }
    constexpr int maxInt = std::numeric_limits<int>::max();
    for (const auto& indent : {json(1025), json(1025u), json(maxInt), json(maxInt + 1LL),
                               json(-4294967294LL), json(4294967296LL), json(4294967296ULL),
                               json(std::numeric_limits<unsigned long long>::max())}) {
        j["jsonIndent"] = indent;
        EXPECT_THROW(j.get<ExportSettings>(), ExportException) << indent;
    }
}

TEST(ExportSettingsTest, OversizedIndentRoundTripsAtTheExportLimit) {
    ExportSettings settings;
    settings.jsonIndent = 5000;
    const json saved = settings;
    EXPECT_EQ(saved.get<ExportSettings>().jsonIndent, 1024);
}

TEST(ExportSettingsTest, FromJsonRejectsReservedCsvSeparators) {
    for (const char separator : {'"', '\r', '\n', '\0'}) {
        const json j = {{"separator", std::string(1, separator)}};
        EXPECT_THROW(j.get<ExportSettings>(), ExportException) << j;
    }
    const json tab = {{"separator", "\t"}};
    EXPECT_EQ(tab.get<ExportSettings>().separator, '\t');
}

TEST(ExportSettingsTest, FromJsonInvalidSeparatorType) {
    json j = {{"separator", 123}};
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonInvalidSeparatorLength) {
    json j = {{"separator", "ab"}};
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonSeparatorNullResetsOptional) {
    json j = {{"separator", nullptr}};
    ExportSettings es;
    es.separator = ';';
    j.get_to(es);
    ASSERT_FALSE(es.separator.has_value());
}

TEST(ExportSettingsTest, FromJsonInvalidTextFormatStringType) {
    json j = {{"textFormatString", 123}};
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonTextFormatStringNullResetsOptional) {
    json j = {{"textFormatString", nullptr}};
    ExportSettings es;
    es.textFormatString = "{message}";
    j.get_to(es);
    ASSERT_FALSE(es.textFormatString.has_value());
}

TEST(ExportSettingsTest, FromJsonInvalidUseAnsiColorsType) {
    json j = {{"useAnsiColors", "false"}}; // String "false" is not boolean false
    ASSERT_THROW(j.get<ExportSettings>(), ExportException);
}

TEST(ExportSettingsTest, FromJsonUseAnsiColorsNullResetsOptional) {
    json j = {{"useAnsiColors", nullptr}};
    ExportSettings es;
    es.useAnsiColors = true;
    j.get_to(es);
    ASSERT_FALSE(es.useAnsiColors.has_value());
}

TEST(ExportSettingsTest, NdjsonRoundTrip) {
    ExportSettings es;
    es.format = ExportFormat::NDJSON;
    json j = es;
    ASSERT_EQ(j["format"], "NDJSON");
    ExportSettings es2 = j.get<ExportSettings>();
    ASSERT_TRUE(es2.format.has_value());
    ASSERT_EQ(es2.format.value(), ExportFormat::NDJSON);
}

TEST(ExportSettingsTest, MergeCoversEveryExportSetting) {
    auto overlay = json::parse(R"({
        "outputPath":"out.csv", "format":"CSV", "fieldsToExport":[{"field":"message","customHeader":"body"}],
        "includeHeader":false, "jsonIndent":2, "separator":"|", "textFormatString":"{message}", "useAnsiColors":true,
        "sortBy":"custom.user", "sortOrder":"desc", "includeSummary":false
    })").get<ExportSettings>();
    overlay.logControls = LogControls::Show;
    overlay.keepRecognizedText = true;

    ExportSettings merged;
    merged.sortBy = filter::SortBy::MESSAGE;
    merged.merge(overlay);
    merged.merge({});

    // A new member must also have its merge rule checked here.
    const auto& [path, format, fields, header, indent, separator, text, colors, sortBy, customSort,
                 order, summary, controls, keep] = merged;
    EXPECT_EQ(path, overlay.outputPath);
    EXPECT_EQ(format, overlay.format);
    EXPECT_EQ(json(fields), json(overlay.fieldsToExport));
    EXPECT_EQ(header, overlay.includeHeader);
    EXPECT_EQ(indent, overlay.jsonIndent);
    EXPECT_EQ(separator, overlay.separator);
    EXPECT_EQ(text, overlay.textFormatString);
    EXPECT_EQ(colors, overlay.useAnsiColors);
    EXPECT_EQ(sortBy, overlay.sortBy);
    EXPECT_EQ(customSort, overlay.customSortField);
    EXPECT_EQ(order, overlay.sortOrder);
    EXPECT_EQ(summary, overlay.includeSummary);
    EXPECT_EQ(controls, LogControls::Keep);
    EXPECT_TRUE(keep);
}

TEST(ExportSettingsTest, MergeLeavesLogControlsAndTheExporterFollowsThem) {
    ExportSettings settings;
    settings.logControls = LogControls::Show;
    ExportSettings other;
    other.textFormatString = "{message}";
    other.logControls = LogControls::ShowExceptColors;
    settings.merge(other);
    LogEntry entry;
    entry.message = "\033[31mred";
    std::ostringstream out;
    Exporter().exportLogEntry(out, entry, settings);
    EXPECT_EQ(out.str(), "^[[31mred\n");
}
