// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "helper.h"
#include "export/core.h"
#include <algorithm>

using json = nlohmann::json;

TEST(ExporterJsonTest, SummarySetting) {
    Exporter exporter;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    const std::vector entries{createLogEntry(1, LogLevel::INFO, "Test message")};

    for (const auto includeSummary : {std::optional<bool>{}, std::optional{true}, std::optional{false}}) {
        settings.includeSummary = includeSummary;
        std::stringstream out;
        exporter.exportLogEntries(out, entries, settings);
        const auto j = json::parse(out.str());
        ASSERT_EQ(j.at("entries").size(), 1);
        EXPECT_EQ(j.contains("summary"), includeSummary.value_or(true));
        if (j.contains("summary")) {
            EXPECT_EQ(j.at("summary").at("count"), 1);
        }
    }
}

TEST(ExporterJsonTest, FieldsToExportConfig) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    auto now = std::chrono::system_clock::now();
    // Entry 1: Standard fields, custom fields, timestamp
    entries.push_back(createLogEntry(1, LogLevel::INFO, "Message One", now,
                                     {{"user", "alice"}, {"session_id", "abc"}}));
    // Entry 2: Different custom fields, no timestamp
    entries.push_back(createLogEntry(2, LogLevel::DEBUG, "Message Two", std::nullopt,
                                     {{"component", "network"}, {"request_id", "123"}}));
    // Entry 3: Only custom fields relevant to export
    entries.push_back(createLogEntry(3, LogLevel::WARNING, "Message Three", std::nullopt,
                                     {{"user", "bob"}, {"status_code", "200"}}));

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.jsonIndent = -1; // No pretty print

    // Configure specific fields to export
    settings.fieldsToExport.emplace_back(LogEntryField::ID, "EntryID"); // Standard field with custom header
    settings.fieldsToExport.emplace_back(LogEntryField::MESSAGE); // Standard field with default header
    settings.fieldsToExport.emplace_back("user"); // Custom field, header is field name
    settings.fieldsToExport.emplace_back("session_id"); // Custom field, header is field name
    settings.fieldsToExport.emplace_back(LogEntryField::TIMESTAMP, "EventTime", "%Y-%m-%d"); // Standard field with custom header and datetime format

    exporter.exportLogEntries(ss, entries, settings);
    json j = json::parse(ss.str());

    ASSERT_EQ(j["entries"].size(), 3);

    // Verify Entry 1
    ASSERT_TRUE(j["entries"][0].contains("EntryID"));
    ASSERT_EQ(j["entries"][0]["EntryID"], 1);
    ASSERT_TRUE(j["entries"][0].contains("MESSAGE"));
    ASSERT_EQ(j["entries"][0]["MESSAGE"], "Message One");
    ASSERT_TRUE(j["entries"][0].contains("user"));
    ASSERT_EQ(j["entries"][0]["user"], "alice");
    ASSERT_TRUE(j["entries"][0].contains("session_id"));
    ASSERT_EQ(j["entries"][0]["session_id"], "abc");
    ASSERT_TRUE(j["entries"][0].contains("EventTime"));
    ASSERT_EQ(j["entries"][0]["EventTime"], Utils::formatTimestamp(now, "%Y-%m-%d"));
    // Check for fields NOT requested
    ASSERT_FALSE(j["entries"][0].contains("LEVEL"));
    ASSERT_FALSE(j["entries"][0].contains("component"));
    ASSERT_FALSE(j["entries"][0].contains("request_id"));
    ASSERT_FALSE(j["entries"][0].contains("status_code"));

    // Verify Entry 2
    ASSERT_TRUE(j["entries"][1].contains("EntryID"));
    ASSERT_EQ(j["entries"][1]["EntryID"], 2);
    ASSERT_TRUE(j["entries"][1].contains("MESSAGE"));
    ASSERT_EQ(j["entries"][1]["MESSAGE"], "Message Two");
    ASSERT_FALSE(j["entries"][1].contains("user")); // Not present in this entry
    ASSERT_FALSE(j["entries"][1].contains("session_id")); // Not present in this entry
    ASSERT_TRUE(j["entries"][1].contains("EventTime")); // Field should be present
    ASSERT_TRUE(j["entries"][1]["EventTime"].is_null()); // Value should be null
    // Custom fields 'component' and 'request_id' were NOT requested in fieldsToExport, so they should NOT be present.
    ASSERT_FALSE(j["entries"][1].contains("component"));
    ASSERT_FALSE(j["entries"][1].contains("request_id"));

    // Verify Entry 3
    ASSERT_TRUE(j["entries"][2].contains("EntryID"));
    ASSERT_EQ(j["entries"][2]["EntryID"], 3);
    ASSERT_TRUE(j["entries"][2].contains("MESSAGE"));
    ASSERT_EQ(j["entries"][2]["MESSAGE"], "Message Three");
    ASSERT_TRUE(j["entries"][2].contains("user"));
    ASSERT_EQ(j["entries"][2]["user"], "bob");
    ASSERT_FALSE(j["entries"][2].contains("session_id")); // Not present in this entry
    ASSERT_FALSE(j["entries"][2].contains("status_code")); // Custom field not requested
    ASSERT_TRUE(j["entries"][2].contains("EventTime")); // Field should be present
    ASSERT_TRUE(j["entries"][2]["EventTime"].is_null()); // Value should be null
}

TEST(ExporterJsonTest, JsonIndentBehavior) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    entries.push_back(createLogEntry(1, LogLevel::INFO, "Test Message"));

    // Test with jsonIndent = 0 (no indent, but pretty-printed with newlines)
    std::stringstream ss0;
    ExportSettings settings0;
    settings0.format = ExportFormat::JSON;
    settings0.jsonIndent = 0;
    exporter.exportLogEntries(ss0, entries, settings0);
    std::string expected_pretty_json_no_indent = "{\n\"entries\": [\n{\n\"ID\": 1,\n\"LEVEL\": \"INFO\",\n\"MESSAGE\": \"Test Message\",\n\"TIMESTAMP\": null\n}\n],\n\"summary\": {\n\"count\": 1\n}\n}\n";
    ASSERT_EQ(ss0.str(), expected_pretty_json_no_indent);

    // Test with jsonIndent = 4
    std::stringstream ss4;
    ExportSettings settings4;
    settings4.format = ExportFormat::JSON;
    settings4.jsonIndent = 4;
    exporter.exportLogEntries(ss4, entries, settings4);
    json j4 = json::parse(ss4.str());
    ASSERT_TRUE(ss4.str().find("    \"entries\"") != std::string::npos); // Check for 4 spaces indent
    ASSERT_TRUE(ss4.str().find('\n') != std::string::npos); // Should have newlines
    
    // Test with jsonIndent = negative (should result in compact output with no newlines)
    std::stringstream ssNeg;
    ExportSettings settingsNeg;
    settingsNeg.format = ExportFormat::JSON;
    settingsNeg.jsonIndent = -1; // Any negative value
    exporter.exportLogEntries(ssNeg, entries, settingsNeg);
    std::string expected_compact_json = "{\"entries\":[{\"ID\":1,\"LEVEL\":\"INFO\",\"MESSAGE\":\"Test Message\",\"TIMESTAMP\":null}],\"summary\":{\"count\":1}}\n"; // Added newline as per Exporter.cpp
    ASSERT_EQ(ssNeg.str(), expected_compact_json);
}

TEST(ExporterJsonTest, CapsIndentForTheWholeDocumentAndNestedValues) {
    LogEntry entry;
    entry.structuredData = R"({"nested":[1,{"ok":true}]})";
    const auto nested = json::parse(*entry.structuredData);
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.fieldsToExport = {{LogEntryField::STRUCTURED_FIELD}};
    for (const int indent : {1024, 5000}) {
        SCOPED_TRACE(indent);
        settings.jsonIndent = indent;
        std::stringstream output;
        Exporter{}.exportLogEntries(output, {entry}, settings);
        const auto document = json::parse(output);
        EXPECT_EQ(document.at("entries").at(0).at("STRUCTURED_FIELD"), nested);
        EXPECT_EQ(output.str(), document.dump(1024) + '\n');
        EXPECT_EQ(dumpLogJson(nested, indent), nested.dump(1024));
    }
}

TEST(ExporterJsonTest, DefaultFieldDiscoveryLogic) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    auto now = std::chrono::system_clock::now();
    entries.push_back(createLogEntry(1, LogLevel::INFO, "Msg1", now, {{"custom_key", "custom_val"}}));
    entries.push_back(createLogEntry(2, LogLevel::WARNING, "Msg2", std::nullopt, {{"another_key", "another_val"}, {"custom_key", "new_val"}}));

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.fieldsToExport = {}; // Trigger default discovery
    settings.jsonIndent = -1; // Compact output for easier parsing

    exporter.exportLogEntries(ss, entries, settings);
    json j = json::parse(ss.str());

    ASSERT_EQ(j["entries"].size(), 2);

    // Entry 1 should have standard fields + custom_key
    ASSERT_TRUE(j["entries"][0].contains("ID"));
    ASSERT_TRUE(j["entries"][0].contains("TIMESTAMP"));
    ASSERT_TRUE(j["entries"][0].contains("LEVEL"));
    ASSERT_TRUE(j["entries"][0].contains("MESSAGE"));
    ASSERT_TRUE(j["entries"][0].contains("custom_key"));
    ASSERT_FALSE(j["entries"][0].contains("another_key")); // Not in this entry

    // Entry 2 should have standard fields + another_key + custom_key
    ASSERT_TRUE(j["entries"][1].contains("ID"));
    ASSERT_TRUE(j["entries"][1].contains("TIMESTAMP")); // Field should be present
    ASSERT_TRUE(j["entries"][1]["TIMESTAMP"].is_null()); // Value should be null
    ASSERT_TRUE(j["entries"][1].contains("LEVEL"));
    ASSERT_TRUE(j["entries"][1].contains("MESSAGE"));
    ASSERT_TRUE(j["entries"][1].contains("custom_key"));
    ASSERT_TRUE(j["entries"][1].contains("another_key"));
    
    // Verify values
    ASSERT_EQ(j["entries"][0]["custom_key"], "custom_val");
    ASSERT_EQ(j["entries"][1]["custom_key"], "new_val");
    ASSERT_EQ(j["entries"][1]["another_key"], "another_val");
}

TEST(ExporterJsonTest, RequestedFieldsWithoutAValueAreNull) {
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.fieldsToExport = {{LogEntryField::LEVEL, "twice"}, {LogEntryField::HOST, "twice"}, {"user"}};
    json expected{{"twice", nullptr}}; // The last field of a name wins, and a custom field without a value stays out.
    for (const auto field : {LogEntryField::ID, LogEntryField::TIMESTAMP, LogEntryField::LINE_NUMBER, LogEntryField::THREAD_ID,
                             LogEntryField::MODULE, LogEntryField::HOST, LogEntryField::STRUCTURED_FIELD}) {
        settings.fieldsToExport.emplace_back(field);
        expected[Utils::logEntryFieldToString(field)] = nullptr;
    }
    LogEntry entry;
    entry.level = LogLevel::ERROR;
    std::stringstream out;
    Exporter().exportLogEntries(out, {entry}, settings);
    EXPECT_EQ(json::parse(out).at("entries").at(0), expected);
}

TEST(ExporterJsonTest, LastPresentCustomAliasWins) {
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.fieldsToExport = {{LogEntryField::HOST}, {"display", "HOST"}, {"name", "custom.HOST"},
                               {"name", "who"}, {"display", "who"}};
    const auto onlyFirst = createLogEntry(1, LogLevel::INFO, "msg", std::nullopt, {{"name", "Ben"}});
    auto emptySecond = onlyFirst;
    emptySecond.customFields["display"] = "";
    auto both = onlyFirst;
    both.customFields["display"] = "Ana";
    const auto neither = createLogEntry(4, LogLevel::INFO, "msg");
    const std::vector entries{onlyFirst, emptySecond, both, neither};

    std::ostringstream batch, streamed;
    Exporter{}.exportLogEntries(batch, entries, settings);
    Exporter::JsonDocument document(streamed, settings);
    for (const auto& entry : entries) document.write(entry);
    document.end();
    EXPECT_EQ(streamed.str(), batch.str());

    const auto rows = json::parse(batch.str()).at("entries");
    ASSERT_EQ(rows.size(), 4u);
    EXPECT_EQ(rows.at(0), (json{{"HOST", nullptr}, {"custom.HOST", "Ben"}, {"who", "Ben"}}));
    EXPECT_EQ(rows.at(1), (json{{"HOST", nullptr}, {"custom.HOST", "Ben"}, {"custom.custom.HOST", ""}, {"who", ""}}));
    EXPECT_EQ(rows.at(2), (json{{"HOST", nullptr}, {"custom.HOST", "Ben"}, {"custom.custom.HOST", "Ana"}, {"who", "Ana"}}));
    EXPECT_EQ(rows.at(3), (json{{"HOST", nullptr}}));
}

TEST(ExporterJsonTest, EmptyKeyIsPreservedOnlyInDefaultFields) {
    const auto entry = createLogEntry(1, LogLevel::INFO, "x", std::nullopt, {{"", "e"}, {"_", "other"}});
    Exporter exporter;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    for (const int indent : {-1, 2}) {
        settings.jsonIndent = indent;
        std::stringstream out;
        exporter.exportLogEntries(out, {entry}, settings);
        const auto row = json::parse(out).at("entries").at(0);
        EXPECT_EQ(row.at(""), "e");
        EXPECT_EQ(row.at("_"), "other");
    }

    settings.fieldsToExport = {{""}, {LogEntryField::MESSAGE}};
    std::stringstream selected;
    exporter.exportLogEntries(selected, {entry}, settings);
    EXPECT_EQ(json::parse(selected).at("entries").at(0), (json{{"MESSAGE", "x"}}));
}

TEST(ExporterJsonTest, EmptySourceFileAndMessage) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    LogEntry entry = createLogEntry(1, LogLevel::INFO, "");
    entry.sourceFile = "";
    entries.push_back(entry);

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.jsonIndent = -1;
    settings.fieldsToExport.emplace_back(LogEntryField::ID);
    settings.fieldsToExport.emplace_back(LogEntryField::MESSAGE);
    settings.fieldsToExport.emplace_back(LogEntryField::SOURCE_FILE);

    exporter.exportLogEntries(ss, entries, settings);
    json j = json::parse(ss.str());

    ASSERT_EQ(j["entries"].size(), 1);
    ASSERT_TRUE(j["entries"][0].contains("ID")); // This one works, keep it.
    ASSERT_EQ(j["entries"][0]["ID"], 1);

    ASSERT_NO_THROW(j["entries"][0].at("MESSAGE"));
    ASSERT_TRUE(j["entries"][0].at("MESSAGE").is_string()); // Ensure it's a string
    ASSERT_EQ(j["entries"][0].at("MESSAGE").get<std::string>(), ""); // Empty message should be included

    ASSERT_NO_THROW(j["entries"][0].at("SOURCE_FILE"));
    ASSERT_TRUE(j["entries"][0].at("SOURCE_FILE").is_string()); // Ensure it's a string
    ASSERT_EQ(j["entries"][0].at("SOURCE_FILE").get<std::string>(), "");
}

TEST(ExporterJsonTest, BoundaryValuesForIdAndLineNumber) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    LogEntry entry1 = createLogEntry(0, LogLevel::INFO, "ID Zero", std::nullopt, std::map<std::string, std::string>{}, "", std::numeric_limits<size_t>::max());
    entries.push_back(entry1);

    LogEntry entry2 = createLogEntry(std::numeric_limits<size_t>::max(), LogLevel::INFO, "Max ID", std::nullopt, std::map<std::string, std::string>{}, "", 0);
    entries.push_back(entry2);

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.jsonIndent = -1;
    settings.fieldsToExport.emplace_back(LogEntryField::ID);
    settings.fieldsToExport.emplace_back(LogEntryField::LINE_NUMBER);
    settings.fieldsToExport.emplace_back(LogEntryField::MESSAGE);

    exporter.exportLogEntries(ss, entries, settings);
    json j = json::parse(ss.str());

    ASSERT_EQ(j["entries"].size(), 2);
    // Entry 1
    ASSERT_TRUE(j["entries"][0].contains("ID"));
    ASSERT_EQ(j["entries"][0]["ID"], 0);
    
    ASSERT_NO_THROW(j["entries"][0].at("LINE_NUMBER"));
    ASSERT_TRUE(j["entries"][0].at("LINE_NUMBER").is_number_integer()); // Ensure it's an integer
    ASSERT_EQ(j["entries"][0].at("LINE_NUMBER").get<size_t>(), std::numeric_limits<size_t>::max());
    // Entry 2
    ASSERT_TRUE(j["entries"][1].contains("ID"));
    ASSERT_EQ(j["entries"][1]["ID"], std::numeric_limits<size_t>::max());
    
    ASSERT_NO_THROW(j["entries"][1].at("LINE_NUMBER"));
    ASSERT_TRUE(j["entries"][1].at("LINE_NUMBER").is_number_integer()); // Ensure it's an integer
    ASSERT_EQ(j["entries"][1].at("LINE_NUMBER").get<size_t>(), 0);
}

// Structured-field values that are valid JSON expand into a nested JSON object;
// invalid JSON falls back to the raw string.
TEST(ExporterJsonTest, StructuredFieldExpandsToNestedJson) {
    Exporter exporter;
    LogEntry entry = createLogEntry(1, LogLevel::INFO, "msg");
    entry.structuredData = R"({"a":1,"b":[2,3],"c":18446744073709551616})";

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.jsonIndent = -1;
    settings.fieldsToExport = { ExportFieldMapping(LogEntryField::STRUCTURED_FIELD) };

    exporter.exportLogEntries(ss, {entry}, settings);
    json j = json::parse(ss.str());
    const json& sf = j["entries"][0]["STRUCTURED_FIELD"];
    ASSERT_TRUE(sf.is_object());
    ASSERT_EQ(sf["a"], 1);
    ASSERT_TRUE(sf["b"].is_array());
    ASSERT_EQ(sf["b"], (json{2, 3}));
    ASSERT_EQ(sf["c"], "18446744073709551616"); // Beyond 64 bits.
}

TEST(ExporterJsonTest, StructuredFieldInvalidJsonFallsBackToRawString) {
    Exporter exporter;
    LogEntry entry = createLogEntry(1, LogLevel::INFO, "msg");
    entry.structuredData = "{18446744073709551616:not valid json}";

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.jsonIndent = -1;
    settings.fieldsToExport = { ExportFieldMapping(LogEntryField::STRUCTURED_FIELD) };

    exporter.exportLogEntries(ss, {entry}, settings);
    json j = json::parse(ss.str());
    const json& sf = j["entries"][0]["STRUCTURED_FIELD"];
    ASSERT_TRUE(sf.is_string());
    ASSERT_EQ(sf.get<std::string>(), "{18446744073709551616:not valid json}");
}

TEST(ExporterJsonTest, RawNulKeepsTheWholeStructuredFieldAsText) {
    LogEntry number, object, escaped;
    number.structuredData = std::string("0\0x", 3);
    object.structuredData = std::string(R"({"a":1})") + '\0' + R"({"b":2})";
    escaped.structuredData = R"({"a":"0\u0000x"})";
    EXPECT_EQ(object.toJson().at("structuredData"), *object.structuredData);

    Exporter exporter;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.fieldsToExport = {{LogEntryField::STRUCTURED_FIELD}};
    std::stringstream out;
    exporter.exportLogEntries(out, {number, object, escaped}, settings);
    const auto rows = json::parse(out).at("entries");
    EXPECT_EQ(rows.at(0).at("STRUCTURED_FIELD"), *number.structuredData);
    EXPECT_EQ(rows.at(1).at("STRUCTURED_FIELD"), *object.structuredData);
    EXPECT_EQ(rows.at(2).at("STRUCTURED_FIELD").at("a"), *number.structuredData);
}

TEST(ExporterJsonTest, DeepArraysAndObjectsAreTextInJsonAndNdjson) {
    constexpr std::size_t depth = 200'000;
    LogEntry array = createLogEntry(2, LogLevel::INFO, "array");
    array.structuredData = std::string(depth, '[') + "0" + std::string(depth, ']');
    LogEntry object = createLogEntry(3, LogLevel::INFO, "object");
    object.structuredData.emplace();
    for (std::size_t i = 0; i < depth; ++i) {
        *object.structuredData += R"({"key":)";
    }
    *object.structuredData += '0';
    object.structuredData->append(depth, '}');
    const std::vector entries{createLogEntry(1, LogLevel::INFO, "first"), array, object,
                              createLogEntry(4, LogLevel::INFO, "last")};

    Exporter exporter;
    ExportSettings settings;
    settings.fieldsToExport = {{LogEntryField::MESSAGE}, {LogEntryField::STRUCTURED_FIELD}};
    for (const bool stream : {false, true}) {
        for (const auto format : {ExportFormat::JSON, ExportFormat::NDJSON}) {
            if (stream && format == ExportFormat::JSON) continue;
            SCOPED_TRACE(::testing::Message() << "stream=" << stream << " format=" << static_cast<int>(format));
            settings.format = format;
            std::stringstream out;
            if (stream) {
                for (const auto& entry : entries) {
                    exporter.exportLogEntry(out, entry, settings);
                }
            } else {
                exporter.exportLogEntries(out, entries, settings);
            }

            auto rows = json::array();
            if (format == ExportFormat::JSON) {
                rows = json::parse(out).at("entries");
            } else {
                for (std::string line; std::getline(out, line);) {
                    rows.push_back(json::parse(line));
                }
            }
            ASSERT_EQ(rows.size(), entries.size());
            for (std::size_t i = 0; i < entries.size(); ++i) {
                EXPECT_EQ(rows[i].at("MESSAGE"), entries[i].message);
                const auto& field = rows[i].at("STRUCTURED_FIELD");
                if (entries[i].structuredData) {
                    ASSERT_TRUE(field.is_string());
                    EXPECT_TRUE(field.get_ref<const std::string&>() == *entries[i].structuredData);
                } else {
                    EXPECT_TRUE(field.is_null());
                }
            }
        }
    }
}

TEST(ExporterJsonTest, StructuredFieldDepthCountsContainersOutsideStrings) {
    const std::string quoted = "quote \" and backslash \\ " + std::string(300, '[') +
                               std::string(300, '{') + '\\';
    LogEntry atLimit;
    atLimit.structuredData = std::string(256, '[') + json(quoted).dump() + std::string(256, ']');
    LogEntry overLimit;
    overLimit.structuredData = R"(["\\",)" + std::string(256, '[') + "0" + std::string(257, ']');
    LogEntry wide;
    wide.structuredData = "[[]";
    for (int i = 0; i < 300; ++i) {
        *wide.structuredData += ",{}";
    }
    *wide.structuredData += ']';

    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.fieldsToExport = {{LogEntryField::STRUCTURED_FIELD}};
    std::stringstream out;
    Exporter exporter;
    exporter.exportLogEntries(out, {atLimit, overLimit, wide}, settings);
    const auto rows = json::parse(out).at("entries");
    const auto* nested = &rows.at(0).at("STRUCTURED_FIELD");
    for (int i = 0; i < 256; ++i) {
        ASSERT_TRUE(nested->is_array()) << i;
        ASSERT_EQ(nested->size(), 1u);
        nested = &nested->at(0);
    }
    EXPECT_EQ(*nested, quoted);
    EXPECT_EQ(rows.at(1).at("STRUCTURED_FIELD"), *overLimit.structuredData);
    ASSERT_TRUE(rows.at(2).at("STRUCTURED_FIELD").is_array());
    EXPECT_EQ(rows.at(2).at("STRUCTURED_FIELD").size(), 301u);
}

TEST(ExporterJsonTest, PreservesDocumentFormatting) {
    auto first = createLogEntry(1, LogLevel::INFO, "first\nline");
    first.structuredData = R"({"nested":[1,{"answer":true}]})";
    const std::vector entries{first, createLogEntry(2, LogLevel::ERROR, "second")};
    const json expectedEntries = json::array({
        {{"MESSAGE", "first\nline"}, {"STRUCTURED_FIELD", json::parse(*first.structuredData)}},
        {{"MESSAGE", "second"}, {"STRUCTURED_FIELD", nullptr}},
    });
    Exporter exporter;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.fieldsToExport = {{LogEntryField::MESSAGE}, {LogEntryField::STRUCTURED_FIELD}};
    for (const int indent : {-1, 0, 4}) {
        for (const bool includeSummary : {false, true}) {
            for (const bool empty : {false, true}) {
                SCOPED_TRACE(::testing::Message() << indent << ' ' << includeSummary << ' ' << empty);
                settings.jsonIndent = indent;
                settings.includeSummary = includeSummary;
                json expected{{"entries", empty ? json::array() : expectedEntries}};
                if (includeSummary) expected["summary"]["count"] = expected.at("entries").size();
                std::stringstream output;
                exporter.exportLogEntries(output, empty ? std::vector<LogEntry>{} : entries, settings);
                EXPECT_EQ(output.str(), expected.dump(indent) + '\n');
            }
        }
    }
}

TEST(ExporterJsonTest, WritesDistinctCustomFieldsIncrementally) {
    class RecordingBuffer : public std::stringbuf {
    public:
        std::streamsize largestWrite = 0;
    protected:
        std::streamsize xsputn(const char* data, std::streamsize count) override {
            largestWrite = std::max(largestWrite, count);
            return std::stringbuf::xsputn(data, count);
        }
    } buffer;
    std::vector<LogEntry> entries;
    for (size_t i = 0; i < 256; ++i) {
        entries.push_back(createLogEntry(i, LogLevel::INFO, "event", std::nullopt,
                                        {{"key" + std::to_string(i), "value"}}));
    }
    std::ostream output(&buffer);
    Exporter exporter;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    exporter.exportLogEntries(output, entries, settings);

    EXPECT_LT(buffer.largestWrite, 256);
    const auto parsed = json::parse(buffer.str());
    const auto& exported = parsed.at("entries");
    ASSERT_EQ(exported.size(), entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        EXPECT_EQ(exported[i].size(), 5);
        EXPECT_EQ(exported[i].at("key" + std::to_string(i)), "value");
    }
}

TEST(ExporterJsonTest, StructuredFieldWithOverflowingNumberIsText) {
    auto entry = createLogEntry(1, LogLevel::INFO, "msg");
    entry.structuredData = R"({"number":1e309})";
    entry.customFields = {{"payload", "[1e309]"}};

    const auto entryJson = entry.toJson();
    EXPECT_EQ(entryJson.at("structuredData"), *entry.structuredData);
    EXPECT_EQ(entryJson.at("customFields").at("payload"), "[1e309]");

    Exporter exporter;
    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.fieldsToExport = {{LogEntryField::STRUCTURED_FIELD}, {"payload"}};
    std::stringstream output;
    exporter.exportLogEntries(output, {entry}, settings);
    const auto exported = json::parse(output.str()).at("entries").at(0);
    EXPECT_EQ(exported.at("STRUCTURED_FIELD"), *entry.structuredData);
    EXPECT_EQ(exported.at("payload"), "[1e309]");

    settings.format = ExportFormat::XML;
    std::stringstream xml;
    exporter.exportLogEntries(xml, {entry}, settings);
    EXPECT_NE(xml.str().find("{&quot;number&quot;:1e309}"), std::string::npos);
}

TEST(ExporterJsonTest, CustomFieldCollisionDisambiguationAndAliases) {
    Exporter exporter;
    auto entry = createLogEntry(1, LogLevel::INFO, "x LEVEL=ERROR", std::nullopt,
        {{"LEVEL", "ERROR"}, {"custom.LEVEL", "existing"}, {"k", "val"}});

    ExportSettings settings;
    settings.format = ExportFormat::JSON;
    settings.jsonIndent = -1;
    std::stringstream jsonOut;
    exporter.exportLogEntries(jsonOut, {entry}, settings);
    const auto exported = json::parse(jsonOut.str()).at("entries").at(0);
    EXPECT_EQ(exported.at("LEVEL"), "INFO");
    EXPECT_EQ(exported.at("custom.LEVEL"), "existing");
    EXPECT_EQ(exported.at("custom.custom.LEVEL"), "ERROR");
    EXPECT_EQ(exported.at("k"), "val");

    ExportSettings xmlSettings;
    xmlSettings.format = ExportFormat::XML;
    std::stringstream xmlOut;
    exporter.exportLogEntries(xmlOut, {entry}, xmlSettings);
    const std::string xml = xmlOut.str();
    EXPECT_NE(xml.find("<LEVEL>INFO</LEVEL>"), std::string::npos) << xml;
    EXPECT_NE(xml.find("<custom.LEVEL>existing</custom.LEVEL>"), std::string::npos) << xml;
    EXPECT_NE(xml.find("<custom.custom.LEVEL>ERROR</custom.custom.LEVEL>"), std::string::npos) << xml;

    ExportSettings aliasSettings;
    aliasSettings.format = ExportFormat::JSON;
    aliasSettings.fieldsToExport = {
        {LogEntryField::LEVEL},
        {LogEntryField::MESSAGE, "custom.LEVEL"},
        {"LEVEL"},
        {"k", "key"},
    };
    std::stringstream aliasOut;
    exporter.exportLogEntries(aliasOut, {entry}, aliasSettings);
    const auto aliased = json::parse(aliasOut.str()).at("entries").at(0);
    EXPECT_EQ(aliased.at("LEVEL"), "INFO");
    EXPECT_EQ(aliased.at("custom.LEVEL"), "x LEVEL=ERROR");
    EXPECT_EQ(aliased.at("custom.custom.LEVEL"), "ERROR");
    EXPECT_EQ(aliased.at("key"), "val");
    EXPECT_FALSE(aliased.contains("k"));
}

TEST(ExporterJsonTest, JsonDocumentMatchesExportLogEntries) {
    Exporter exporter;
    const auto base = std::chrono::sys_days{std::chrono::year{2026} / 1 / 2} + std::chrono::hours{10};
    const std::vector<LogEntry> populated{
        createLogEntry(1, LogLevel::INFO, "first", base, {{"user", "alice"}}),
        createLogEntry(2, LogLevel::ERROR, "second", base + std::chrono::seconds{5}, {{"code", "500"}}),
    };
    const std::vector<LogEntry> empty;
    for (const auto* entries : {&empty, &populated}) {
        for (const int indent : {-1, 2}) {
            for (const bool summary : {true, false}) {
                SCOPED_TRACE(::testing::Message() << "size=" << entries->size() << " indent=" << indent << " summary=" << summary);
                ExportSettings settings;
                settings.format = ExportFormat::JSON;
                settings.jsonIndent = indent;
                settings.includeSummary = summary;

                std::ostringstream bulk;
                exporter.exportLogEntries(bulk, *entries, settings);

                std::ostringstream direct;
                Exporter::JsonDocument document(direct, settings);
                for (const auto& entry : *entries) document.write(entry);
                EXPECT_FALSE(json::accept(direct.str()));
                document.end();

                EXPECT_EQ(direct.str(), bulk.str());
                const auto parsed = json::parse(direct.str());
                EXPECT_EQ(direct.str(), parsed.dump(indent) + '\n');
                EXPECT_EQ(parsed.at("entries").size(), entries->size());
                EXPECT_EQ(parsed.contains("summary"), summary);
                if (summary) EXPECT_EQ(parsed.at("summary").at("count"), entries->size());
            }
        }
    }
}
