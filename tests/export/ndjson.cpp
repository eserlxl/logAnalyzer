// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "helper.h"
#include "count_allocations.h"
#include "core/log/json_parser.h"
#include "export/core.h"
#include <sstream>

using json = nlohmann::json;

TEST(ExporterNdjsonTest, EachEntryOnOwnLine) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    entries.push_back(createLogEntry(1, LogLevel::INFO, "Alpha"));
    entries.push_back(createLogEntry(2, LogLevel::WARNING, "Beta"));
    entries.push_back(createLogEntry(3, LogLevel::ERROR, "Gamma"));

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;

    exporter.exportLogEntries(ss, entries, settings);

    std::string output = ss.str();
    std::vector<std::string> lines;
    std::istringstream lineStream(output);
    std::string line;
    while (std::getline(lineStream, line)) {
        if (!line.empty()) lines.push_back(line);
    }

    ASSERT_EQ(lines.size(), 3u);
    for (const auto& l : lines) {
        json parsed = json::parse(l);
        ASSERT_TRUE(parsed.is_object());
    }
    ASSERT_EQ(json::parse(lines[0])["MESSAGE"], "Alpha");
    ASSERT_EQ(json::parse(lines[1])["MESSAGE"], "Beta");
    ASSERT_EQ(json::parse(lines[2])["MESSAGE"], "Gamma");
}

TEST(ExporterNdjsonTest, MissingSelectedCustomFieldProducesAnEmptyObject) {
    Exporter exporter;
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;
    settings.fieldsToExport = {{"nokey"}};
    const auto entry = createLogEntry(1, LogLevel::INFO, "hello");
    std::stringstream batch, single;
    exporter.exportLogEntries(batch, {entry}, settings);
    exporter.exportLogEntry(single, entry, settings);
    EXPECT_EQ(batch.str(), "{}\n");
    EXPECT_EQ(single.str(), "{}\n");
}

TEST(ExporterNdjsonTest, LastPresentCustomAliasWinsForMissingNullAndEmptyValues) {
    JsonLogParser parser({}, ParserErrorAction::Throw);
    const std::vector entries{
        parser.parseLine(R"({"time":0,"level":"info","msg":"ok","name":"Ben"})", 1, "in").value(),
        parser.parseLine(R"({"time":0,"level":"info","msg":"ok","name":"Ben","display":null})", 2, "in").value(),
        parser.parseLine(R"({"time":0,"level":"info","msg":"ok","name":"Ben","display":""})", 3, "in").value(),
        parser.parseLine(R"({"time":0,"level":"info","msg":"ok","name":"Ben","display":"Ana"})", 4, "in").value(),
        parser.parseLine(R"({"time":0,"level":"info","msg":"ok"})", 5, "in").value(),
    };
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;
    settings.fieldsToExport = {{"name", "who"}, {"display", "who"}};
    Exporter exporter;
    std::ostringstream batch, single, streamed;
    exporter.exportLogEntries(batch, entries, settings);
    for (const auto& entry : entries) exporter.exportLogEntry(single, entry, settings);
    Exporter::NdjsonWriter writer(streamed, settings);
    for (const auto& entry : entries) writer.write(entry);
    EXPECT_EQ(batch.str(), "{\"who\":\"Ben\"}\n{\"who\":\"Ben\"}\n{\"who\":\"\"}\n{\"who\":\"Ana\"}\n{}\n");
    EXPECT_EQ(single.str(), batch.str());
    EXPECT_EQ(streamed.str(), batch.str());
}

TEST(ExporterNdjsonTest, NoArrayWrapper) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    entries.push_back(createLogEntry(1, LogLevel::INFO, "Only"));

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;

    exporter.exportLogEntries(ss, entries, settings);

    std::string output = ss.str();
    // Must not start with '[' (no array wrapper)
    ASSERT_FALSE(output.empty());
    ASSERT_NE(output[0], '[');
    // Single line (plus trailing newline)
    long newlineCount = std::count(output.begin(), output.end(), '\n');
    ASSERT_EQ(newlineCount, 1);
}

TEST(ExporterNdjsonTest, EmptyEntriesProducesNoLines) {
    Exporter exporter;
    std::vector<LogEntry> entries;

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;

    exporter.exportLogEntries(ss, entries, settings);

    ASSERT_TRUE(ss.str().empty());
}

TEST(ExporterNdjsonTest, DefaultExportIncludesSourceFile) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    entries.push_back(createLogEntry(1, LogLevel::INFO, "msg", std::nullopt, {}, "server.cpp", 42));
    entries.front().threadId = "t9";
    entries.front().module = "net";
    entries.front().host = "web";

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;

    exporter.exportLogEntries(ss, entries, settings);

    std::string line;
    std::istringstream lineStream(ss.str());
    std::getline(lineStream, line);
    ASSERT_FALSE(line.empty());
    json parsed = json::parse(line);
    ASSERT_TRUE(parsed.contains("SOURCE_FILE"));
    ASSERT_EQ(parsed["SOURCE_FILE"], "server.cpp");
    ASSERT_TRUE(parsed.contains("LINE_NUMBER"));
    ASSERT_EQ(parsed["LINE_NUMBER"], 42);
    EXPECT_EQ(parsed["THREAD_ID"], "t9");
    EXPECT_EQ(parsed["MODULE"], "net");
    EXPECT_EQ(parsed["HOST"], "web");
}

TEST(ExporterNdjsonTest, AbsentOptionalFieldsAreNull) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    // No timestamp, no threadId, no module, no host, no sourceLineNumber
    entries.push_back(createLogEntry(1, LogLevel::INFO, "msg"));

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;

    exporter.exportLogEntries(ss, entries, settings);

    std::string line;
    std::istringstream lineStream(ss.str());
    std::getline(lineStream, line);
    ASSERT_FALSE(line.empty());
    json parsed = json::parse(line);
    ASSERT_TRUE(parsed.contains("TIMESTAMP"));
    ASSERT_TRUE(parsed["TIMESTAMP"].is_null());
    ASSERT_TRUE(parsed.contains("LINE_NUMBER"));
    ASSERT_TRUE(parsed["LINE_NUMBER"].is_null());
    ASSERT_TRUE(parsed.contains("THREAD_ID"));
    ASSERT_TRUE(parsed["THREAD_ID"].is_null());
    ASSERT_TRUE(parsed.contains("MODULE"));
    ASSERT_TRUE(parsed["MODULE"].is_null());
    ASSERT_TRUE(parsed.contains("HOST"));
    ASSERT_TRUE(parsed["HOST"].is_null());
}

TEST(ExporterNdjsonTest, ReplacesMalformedUtf8InCustomKeysAndValues) {
    const std::vector entries{
        createLogEntry(1, LogLevel::INFO, "caf\351", std::nullopt,
                       {{"bad\377key", "na\357ve"}, {"SOURCE_FILE", "custom"}}, "actual.log"),
        createLogEntry(2, LogLevel::INFO, "next", std::nullopt, {{"other", "value"}}),
    };
    std::stringstream output;
    Exporter exporter;
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;
    exporter.exportLogEntries(output, entries, settings);

    std::string line;
    ASSERT_TRUE(std::getline(output, line));
    const auto first = json::parse(line);
    EXPECT_EQ(first.at("MESSAGE"), "caf\uFFFD");
    EXPECT_EQ(first.at("bad\uFFFDkey"), "na\uFFFDve");
    EXPECT_EQ(first.at("SOURCE_FILE"), "actual.log");
    EXPECT_EQ(first.at("custom.SOURCE_FILE"), "custom");
    EXPECT_FALSE(first.contains("other"));
    ASSERT_TRUE(std::getline(output, line));
    const auto second = json::parse(line);
    EXPECT_EQ(second.at("other"), "value");
    EXPECT_FALSE(second.contains("bad\uFFFDkey"));
    EXPECT_FALSE(std::getline(output, line));
}

TEST(ExporterNdjsonTest, SingleEntryAndCollisionDisambiguationAndAliases) {
    Exporter exporter;
    auto entry = createLogEntry(1, LogLevel::INFO, "x LEVEL=ERROR", std::nullopt,
        {{"", "empty key"}, {"LEVEL", "ERROR"}, {"custom.LEVEL", "kept"}, {"HOST", "db1"}, {"k", "val"}}, "app.log", 7);
    entry.host = "web1";

    ExportSettings defaultSettings;
    defaultSettings.format = ExportFormat::NDJSON;
    std::stringstream batchOut;
    std::stringstream singleOut;
    exporter.exportLogEntries(batchOut, {entry}, defaultSettings);
    exporter.exportLogEntry(singleOut, entry, defaultSettings);
    EXPECT_EQ(singleOut.str(), batchOut.str());
    std::ostringstream streamed;
    Exporter::NdjsonWriter(streamed, defaultSettings).write(entry);
    EXPECT_EQ(streamed.str(), batchOut.str());

    const auto parsed = json::parse(singleOut.str());
    EXPECT_EQ(parsed.at(""), "empty key");
    EXPECT_EQ(parsed.at("LEVEL"), "INFO");
    EXPECT_EQ(parsed.at("custom.LEVEL"), "kept");
    EXPECT_EQ(parsed.at("custom.custom.LEVEL"), "ERROR");
    EXPECT_EQ(parsed.at("HOST"), "web1");
    EXPECT_EQ(parsed.at("custom.HOST"), "db1");
    EXPECT_EQ(parsed.at("SOURCE_FILE"), "app.log");

    ExportSettings aliasSettings;
    aliasSettings.format = ExportFormat::NDJSON;
    aliasSettings.fieldsToExport = {
        {LogEntryField::LEVEL},
        {"k", "key"},
    };
    std::stringstream aliasOut;
    exporter.exportLogEntry(aliasOut, entry, aliasSettings);
    const auto aliased = json::parse(aliasOut.str());
    EXPECT_EQ(aliased, (json{{"LEVEL", "INFO"}, {"key", "val"}}));
}

TEST(ExporterNdjsonTest, WriterKeepsItsColumnsAndControlsAcrossRows) {
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;
    settings.logControls = LogControls::Show;
    settings.fieldsToExport = {{LogEntryField::MESSAGE, "body"}, {"x", "body"}, {"y", "custom.body"}};
    const auto first = createLogEntry(1, LogLevel::INFO, "a\x7f", std::nullopt, {{"x", "1"}});
    const auto second = createLogEntry(2, LogLevel::INFO, "b", std::nullopt, {{"y", "2"}});
    std::ostringstream batch, streamed, single;
    Exporter exporter;
    exporter.exportLogEntries(batch, {first, second}, settings);
    Exporter::NdjsonWriter writer(streamed, settings);
    settings.fieldsToExport = {{LogEntryField::MESSAGE}};
    settings.logControls = LogControls::Keep;
    writer.write(first);
    EXPECT_EQ(streamed.str(), R"({"body":"a\u007f","custom.custom.body":"1"})" "\n");
    writer.write(second);
    EXPECT_EQ(streamed.str(), R"({"body":"a\u007f","custom.custom.body":"1"})" "\n"
                              R"({"body":"b","custom.body":"2"})" "\n");
    EXPECT_EQ(streamed.str(), batch.str());
    exporter.exportLogEntry(single, first, settings);
    EXPECT_EQ(single.str(), "{\"MESSAGE\":\"a\x7f\"}\n");
}

TEST(ExporterNdjsonTest, MissingColumnsCostNoAllocationsPerRow) {
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;
    settings.fieldsToExport = {{LogEntryField::MESSAGE}};
    std::ostringstream narrow, wide;
    Exporter::NdjsonWriter one(narrow, settings);
    for (int i = 0; i < 96; ++i) settings.fieldsToExport.emplace_back("missing_column_number_" + std::to_string(i));
    Exporter::NdjsonWriter many(wide, settings);
    const auto entry = createLogEntry(1, LogLevel::INFO, "ok");
    const auto before = allocations;
    for (int i = 0; i < 20; ++i) one.write(entry);
    const auto middle = allocations;
    for (int i = 0; i < 20; ++i) many.write(entry);
    const auto after = allocations;
    EXPECT_EQ(after - middle, middle - before);
    EXPECT_EQ(wide.str(), narrow.str());
}
