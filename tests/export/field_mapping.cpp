// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "helper.h"
#include "export/core.h"

using json = nlohmann::json;

// =============================================================================================================
// ExportFieldMapping JSON Serialization/Deserialization Tests
// =============================================================================================================
TEST(ExportFieldMappingTest, ToJson) {
    ExportFieldMapping efm(LogEntryField::TIMESTAMP, "Time", "%Y-%m-%d");
    json j = efm;
    ASSERT_EQ(j["field"], "TIMESTAMP");
    ASSERT_EQ(j["customHeader"], "Time");
    ASSERT_EQ(j["datetimeFormat"], "%Y-%m-%d");
}

TEST(ExportFieldMappingTest, ToJsonReplacesPreviousColumn) {
    const ExportFieldMapping date(LogEntryField::TIMESTAMP, "date", "%F");
    json column = date;
    to_json(column, ExportFieldMapping(LogEntryField::MESSAGE));
    EXPECT_EQ(column, (json{{"field", "MESSAGE"}, {"customHeader", ""}}));
    EXPECT_EQ(std::get<LogEntryField>(column.get<ExportFieldMapping>().field), LogEntryField::MESSAGE);

    to_json(column, ExportFieldMapping("raw", "original"));
    EXPECT_EQ(column, (json{{"field", "custom.raw"}, {"customHeader", "original"}}));
    to_json(column, date);
    EXPECT_EQ(column, json(date));
}

TEST(ExportFieldMappingTest, FromJsonValid) {
    json j = {{"field", "LEVEL"}, {"customHeader", "Lvl"}};
    ExportFieldMapping efm = j;
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(efm.field));
    ASSERT_EQ(std::get<LogEntryField>(efm.field), LogEntryField::LEVEL);
    ASSERT_EQ(efm.customHeader, "Lvl");
    ASSERT_FALSE(efm.datetimeFormat.has_value());

    json j2 = {{"field", "TIMESTAMP"}, {"datetimeFormat", "%H:%M:%S"}};
    ExportFieldMapping efm2 = j2;
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(efm2.field));
    ASSERT_EQ(std::get<LogEntryField>(efm2.field), LogEntryField::TIMESTAMP);
    ASSERT_EQ(efm2.customHeader, "");
    ASSERT_TRUE(efm2.datetimeFormat.has_value());
    ASSERT_EQ(efm2.datetimeFormat.value(), "%H:%M:%S");
}

TEST(ExportFieldMappingTest, FromJsonDatetimeFormatIsTrimmed) {
    json j = {{"field", "TIMESTAMP"}, {"datetimeFormat", "  %H:%M:%S  "}};
    ExportFieldMapping efm = j.get<ExportFieldMapping>();
    ASSERT_TRUE(efm.datetimeFormat.has_value());
    ASSERT_EQ(efm.datetimeFormat.value(), "%H:%M:%S");
}

TEST(ExportFieldMappingTest, FromJsonInvalidField) {
    json j = {{"field", "INVALID_FIELD"}};
    ExportFieldMapping efm;
    ASSERT_NO_THROW(efm = j.get<ExportFieldMapping>());
    ASSERT_TRUE(std::holds_alternative<std::string>(efm.field));
    ASSERT_EQ(std::get<std::string>(efm.field), "INVALID_FIELD");
}

TEST(ExportFieldMappingTest, FromJsonFieldNameIsTrimmedBeforeResolution) {
    json j = {{"field", "  LEVEL\t"}};
    ExportFieldMapping efm = j.get<ExportFieldMapping>();
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(efm.field));
    ASSERT_EQ(std::get<LogEntryField>(efm.field), LogEntryField::LEVEL);
}

TEST(ExportFieldMappingTest, FromJsonMissingField) {
    json j = {{"customHeader", "Header"}};
    ASSERT_THROW(j.get<ExportFieldMapping>(), ExportException);
}

TEST(ExportFieldMappingTest, FromJsonEmptyFieldStringRejected) {
    json j = {{"field", ""}};
    ASSERT_THROW(j.get<ExportFieldMapping>(), ExportException);
}

TEST(ExportFieldMappingTest, FromJsonEmptyCustomKeyRejected) {
    json j = {{"field", "custom."}};
    EXPECT_THROW(j.get<ExportFieldMapping>(), ExportException);
}

TEST(ExportFieldMappingTest, FromJsonKeepsTheFullNameAndOneFallbackKey) {
    const json j = {{"field", "custom.custom.x"}, {"customHeader", nullptr}};
    const auto mapping = j.get<ExportFieldMapping>();
    ASSERT_TRUE(std::holds_alternative<std::string>(mapping.field));
    EXPECT_EQ(mapping.prefixedName, "custom.custom.x");
    EXPECT_EQ(std::get<std::string>(mapping.field), "custom.x");
    EXPECT_EQ(mapping.customHeader, "custom.custom.x");
}

TEST(ExportFieldMappingTest, PrefixedNamesAndAliasesSurviveSavingAndLoading) {
    const json fields = {
        {{"field", "custom.x"}, {"customHeader", ""}},
        {{"field", "custom.custom.x"}, {"customHeader", "nested"}},
        {{"field", "custom.level"}, {"customHeader", "severity"}},
    };
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = fields.get<std::vector<ExportFieldMapping>>();
    const json saved = settings;
    const auto& savedFields = saved.at("fieldsToExport");
    EXPECT_EQ(savedFields.at(0).at("field"), "custom.x");
    EXPECT_EQ(savedFields.at(1), fields.at(1));
    EXPECT_EQ(savedFields.at(2), fields.at(2));

    const auto entry = createLogEntry(1, LogLevel::INFO, "msg", std::nullopt,
        {{"x", "plain"}, {"custom.x", "literal"}, {"custom.custom.x", "twice"}, {"level", "low"}});
    std::ostringstream out;
    Exporter{}.exportLogEntries(out, {entry}, saved.get<ExportSettings>());
    EXPECT_TRUE(out.str().contains("<custom.x>literal</custom.x>"));
    EXPECT_TRUE(out.str().contains("<nested>twice</nested>"));
    EXPECT_TRUE(out.str().contains("<severity>low</severity>"));
}

TEST(ExportFieldMappingTest, EditedFieldsReplaceOnlyTheirOwnPrefixedNames) {
    const json fields = {
        {{"field", "custom.user"}, {"customHeader", "pick"}},
        {{"field", "custom.user"}, {"customHeader", "body"}},
        {{"field", "custom.user"}, {"customHeader", "user"}},
    };
    ExportSettings settings;
    settings.fieldsToExport = fields.get<std::vector<ExportFieldMapping>>();
    settings.fieldsToExport[0].field = std::string("session");
    settings.fieldsToExport[1].field = LogEntryField::MESSAGE;
    settings.textFormatString = "{custom.session}";
    const json saved = settings;
    const auto& columns = saved.at("fieldsToExport");
    EXPECT_EQ(columns.at(0), (json{{"field", "session"}, {"customHeader", "pick"}}));
    EXPECT_EQ(columns.at(1), (json{{"field", "MESSAGE"}, {"customHeader", "body"}}));
    EXPECT_EQ(columns.at(2), fields.at(2));

    const std::vector<LogEntry> entries = {
        createLogEntry(1, LogLevel::INFO, "one", std::nullopt,
                       {{"custom.user", "old"}, {"user", "plain"}, {"session", "s1"}, {"custom.session", "other"}}),
        createLogEntry(2, LogLevel::INFO, "two", std::nullopt, {{"user", "fallback"}, {"session", "s2"}})
    };
    for (auto current : {settings, saved.get<ExportSettings>()}) {
        const auto render = [&](ExportFormat format) {
            current.format = format;
            std::ostringstream out;
            Exporter{}.exportLogEntries(out, entries, current);
            return out.str();
        };
        EXPECT_EQ(render(ExportFormat::CSV), "pick,body,user\ns1,one,old\ns2,two,fallback\n");
        EXPECT_EQ(render(ExportFormat::PLAINTEXT), "s1\ns2\n");
        const json first = {{"pick", "s1"}, {"body", "one"}, {"user", "old"}};
        const json second = {{"pick", "s2"}, {"body", "two"}, {"user", "fallback"}};
        EXPECT_EQ(json::parse(render(ExportFormat::JSON)).at("entries"), json::array({first, second}));
        EXPECT_EQ(render(ExportFormat::NDJSON), first.dump() + "\n" + second.dump() + "\n");
        const auto xml = render(ExportFormat::XML);
        EXPECT_TRUE(xml.contains("<pick>s1</pick>"));
        EXPECT_TRUE(xml.contains("<pick>s2</pick>"));
    }
}

TEST(ExportFieldMappingTest, RawAndACustomFieldNamedRawSurviveSavingAndLoading) {
    const json original = ExportFieldMapping(LogEntryField::RAW, "line");
    EXPECT_EQ(original, json({{"field", "RAW"}, {"customHeader", "line"}}));
    EXPECT_EQ(std::get<LogEntryField>(original.get<ExportFieldMapping>().field), LogEntryField::RAW);

    const json custom = ExportFieldMapping("raw");
    EXPECT_EQ(custom, json({{"field", "custom.raw"}, {"customHeader", "raw"}}));
    auto entry = createLogEntry(1, LogLevel::INFO, "msg", std::nullopt, {{"raw", "5"}});
    entry.raw = "INFO msg raw=5";
    ExportSettings settings;
    settings.format = ExportFormat::NDJSON;
    settings.fieldsToExport = {original.get<ExportFieldMapping>(), custom.get<ExportFieldMapping>()};
    std::ostringstream out;
    Exporter{}.exportLogEntries(out, {entry}, settings);
    EXPECT_EQ(out.str(), R"({"line":"INFO msg raw=5","raw":"5"})" "\n");
}

TEST(ExportFieldMappingTest, FromJsonInvalidFieldType) {
    json j = {{"field", 123}};
    ASSERT_THROW(j.get<ExportFieldMapping>(), ExportException);
}

TEST(ExportFieldMappingTest, FromJsonInvalidCustomHeaderType) {
    json j = {{"field", "LEVEL"}, {"customHeader", 123}};
    ASSERT_THROW(j.get<ExportFieldMapping>(), ExportException);
}

TEST(ExportFieldMappingTest, FromJsonNullCustomHeaderClearsAlias) {
    json j = {{"field", "LEVEL"}, {"customHeader", nullptr}};
    ExportFieldMapping efm = j.get<ExportFieldMapping>();
    ASSERT_TRUE(efm.customHeader.empty());
}

TEST(ExportFieldMappingTest, FromJsonInvalidDatetimeFormatType) {
    json j = {{"field", "TIMESTAMP"}, {"datetimeFormat", 123}};
    ASSERT_THROW(j.get<ExportFieldMapping>(), ExportException);
}

TEST(ExportFieldMappingTest, FromJsonNullDatetimeFormatClearsOptional) {
    json j = {{"field", "TIMESTAMP"}, {"datetimeFormat", nullptr}};
    ExportFieldMapping efm = j.get<ExportFieldMapping>();
    ASSERT_FALSE(efm.datetimeFormat.has_value());
}

TEST(ExportFieldMappingTest, FromJsonEmptyDatetimeFormatRejected) {
    json j = {{"field", "TIMESTAMP"}, {"datetimeFormat", "   "}};
    ASSERT_THROW(j.get<ExportFieldMapping>(), ExportException);
}

TEST(ExportFieldMappingTest, FromJsonDatetimeFormatRejectedForNonTimestampStandardField) {
    json j = {{"field", "LEVEL"}, {"datetimeFormat", "%H:%M:%S"}};
    ASSERT_THROW(j.get<ExportFieldMapping>(), ExportException);
}

TEST(ExportFieldMappingTest, FromJsonDatetimeFormatRejectedForCustomField) {
    json j = {{"field", "custom_key"}, {"datetimeFormat", "%H:%M:%S"}};
    ASSERT_THROW(j.get<ExportFieldMapping>(), ExportException);
}

TEST(ExportFieldMappingTest, FromJsonGetToResetsPreviousStateWhenKeysMissing) {
    ExportFieldMapping efm(LogEntryField::TIMESTAMP, "OldHeader", "%Y-%m-%d");
    json j = {{"field", "LEVEL"}};
    j.get_to(efm);
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(efm.field));
    ASSERT_EQ(std::get<LogEntryField>(efm.field), LogEntryField::LEVEL);
    ASSERT_TRUE(efm.customHeader.empty());
    ASSERT_FALSE(efm.datetimeFormat.has_value());
}

TEST(ExportFieldMappingTest, CustomHeaderCollisionPreservesJsonTypesAndOriginalKey) {
    const json fields = {
        {{"field", "ID"}, {"customHeader", "number"}},
        {{"field", "custom.id"}, {"customHeader", "number"}},
    };
    ExportSettings settings;
    settings.fieldsToExport = fields.get<std::vector<ExportFieldMapping>>();
    const auto entry = createLogEntry(7, LogLevel::INFO, "msg", std::nullopt, {{"id", "007"}});
    for (auto format : {ExportFormat::JSON, ExportFormat::NDJSON}) {
        settings.format = format;
        std::ostringstream out;
        Exporter{}.exportLogEntries(out, {entry}, settings);
        const auto output = json::parse(out.str());
        const auto& row = format == ExportFormat::JSON ? output.at("entries").at(0) : output;
        EXPECT_EQ(row, (json{{"number", 7}, {"custom.number", "007"}}));
    }
}
