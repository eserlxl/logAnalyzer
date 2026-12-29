// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include <tuple>
#include "core/log/types.h"
#include "core/error.h"
#include "utils/time.h"
#include <nlohmann/json.hpp>
#include <limits>
#include <vector>

// Test fixture for LogEntry tests
class LogEntryTest : public ::testing::Test {
protected:
    LogEntry entry1;
    LogEntry entry2;

    void SetUp() override {
        // Initialize with identical values
        entry1 = {
            1,
            "test.log",
            100,
            std::chrono::system_clock::now(),
            LogLevel::INFO,
            "This is a test message.",
            "thread-1",
            "module-A",
            "host-1",
            {{"key1", "value1"}},
            "raw_structured_data",
            {ErrorCode::Error(Code::MalformedLogEntry, "Error parsing field")}
        };
        entry2 = entry1; // Exact copy
    }
};

TEST_F(LogEntryTest, EqualityOperator_IdenticalEntries) {
    // Using the defaulted operator==
    EXPECT_TRUE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentId) {
    entry2.id = 2;
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentSourceFile) {
    entry2.sourceFile = "other.log";
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentLineNumber) {
    entry2.sourceLineNumber = 200;
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentTimestamp) {
    entry2.timestamp = *entry1.timestamp + std::chrono::nanoseconds(1);
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentLogLevel) {
    entry2.level = LogLevel::WARNING;
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentMessage) {
    entry2.message = "A different message.";
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentThreadId) {
    entry2.threadId = "thread-2";
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentModule) {
    entry2.module = "module-B";
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentHost) {
    entry2.host = "host-2";
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentCustomFields) {
    entry2.customFields["key1"] = "newValue";
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentStructuredData) {
    entry2.structuredData = "different_raw_data";
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, EqualityOperator_DifferentParsingErrors) {
    entry2.parsingErrors.push_back(ErrorCode::Error(Code::Unknown, "Another error"));
    EXPECT_FALSE(entry1 == entry2);
}

TEST_F(LogEntryTest, GetParsingErrorsAsString) {
    entry1.parsingErrors = {
        ErrorCode::Error(Code::MalformedLogEntry, "Error 1"),
        ErrorCode::Error(Code::TimestampParsingFailed, "Error 2")
    };
    EXPECT_EQ(entry1.getParsingErrorsAsString(), "Error 1; Error 2");
}

TEST_F(LogEntryTest, GetParsingErrorsAsString_SingleError) {
    entry1.parsingErrors = {ErrorCode::Error(Code::MalformedLogEntry, "Single error")};
    EXPECT_EQ(entry1.getParsingErrorsAsString(), "Single error");
}

TEST_F(LogEntryTest, GetParsingErrorsAsString_NoErrors) {
    entry1.parsingErrors.clear();
    EXPECT_EQ(entry1.getParsingErrorsAsString(), "");
}

TEST_F(LogEntryTest, ToJsonPreservesProvenanceContextAndDiagnostics) {
    entry1.timestamp = std::chrono::system_clock::time_point{};
    entry1.structuredData = "[]";
    entry1.customFields["empty"] = "{}";
    const auto result = entry1.toJson();
    EXPECT_EQ(result.at("timestamp"), Utils::formatTimestamp(*entry1.timestamp));
    EXPECT_EQ(result.at("id"), 1);
    EXPECT_EQ(result.at("sourceFile"), "test.log");
    EXPECT_EQ(result.at("sourceLineNumber"), 100);
    EXPECT_EQ(result.at("threadId"), "thread-1");
    EXPECT_EQ(result.at("module"), "module-A");
    EXPECT_EQ(result.at("host"), "host-1");
    EXPECT_EQ(result.at("structuredData"), nlohmann::json::array());
    EXPECT_EQ(result.at("customFields").at("empty"), nlohmann::json::object());
    const auto& errors = result.at("parsingErrors");
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_EQ(errors.at(0).at("code"), "MalformedLogEntry");
    EXPECT_EQ(errors.at(0).at("message"), "Error parsing field");
}

TEST_F(LogEntryTest, ToJsonAcceptsPaddingOnlyForStructuredContainers) {
    LogEntry entry;
    for (const std::string text : {" [1, 2] ", "\t{\"x\":1}\r\n", "[]\t", "\n{}"}) {
        entry.structuredData = text;
        entry.customFields["payload"] = text;
        const auto result = entry.toJson();
        EXPECT_EQ(result.at("structuredData"), nlohmann::json::parse(text));
        EXPECT_EQ(result.at("customFields").at("payload"), text);
    }

    for (const std::string text : {"", " \t\r\n", "  hi  ", " [x] ", " {bad} ", " 42 ", " null ", "\v[]\f"}) {
        entry.structuredData = text;
        EXPECT_EQ(entry.toJson().at("structuredData"), text);
    }
    entry.structuredData = std::string(" []") + '\0' + "[] ";
    EXPECT_EQ(entry.toJson().at("structuredData"), *entry.structuredData);
}

TEST_F(LogEntryTest, ToJsonPreservesDeepStructuredAndCustomFieldsAsText) {
    constexpr std::size_t depth = 200'000;
    const auto array = std::string(depth, '[') + "0" + std::string(depth, ']');
    std::string object;
    for (std::size_t i = 0; i < depth; ++i) {
        object += R"({"key":)";
    }
    object += '0';
    object.append(depth, '}');

    for (const std::string_view text : {std::string_view(array), std::string_view(object)}) {
        LogEntry entry;
        entry.structuredData = text;
        entry.customFields["payload"] = text;
        const auto json = entry.toJson();
        const auto& structured = json.at("structuredData");
        const auto& custom = json.at("customFields").at("payload");
        ASSERT_TRUE(structured.is_string());
        ASSERT_TRUE(custom.is_string());
        EXPECT_TRUE(structured.get_ref<const std::string&>() == text);
        EXPECT_TRUE(custom.get_ref<const std::string&>() == text);
    }
}

TEST_F(LogEntryTest, ToJsonExpandsStructuredDataThroughDepth256) {
    entry1.structuredData = std::string(256, '[') + "0" + std::string(256, ']');
    entry2.structuredData = std::string(257, '[') + "0" + std::string(257, ']');
    EXPECT_TRUE(entry1.toJson().at("structuredData").is_array());
    EXPECT_EQ(entry2.toJson().at("structuredData"), *entry2.structuredData);
}


// --- FieldMapping Tests ---

class FieldMappingTest : public ::testing::Test {};

TEST_F(FieldMappingTest, FromJson_StandardField) {
    nlohmann::json j = {
        {"field", "TIMESTAMP"},
        {"groupIndex", 1},
        {"formats", {"%Y-%m-%d"}}
    };
    FieldMapping fm = j.get<FieldMapping>();
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(fm.field));
    EXPECT_EQ(std::get<LogEntryField>(fm.field), LogEntryField::TIMESTAMP);
    EXPECT_EQ(fm.groupIndex, 1);
    ASSERT_EQ(fm.formats.size(), 1);
    EXPECT_EQ(fm.formats[0], "%Y-%m-%d");
    EXPECT_EQ(nlohmann::json(fm), j);
}

TEST_F(FieldMappingTest, FromJson_CustomField) {
    nlohmann::json j = {
        {"field", "my_custom_field"},
        {"groupIndex", 2},
        {"customFieldType", "string"}
    };
    FieldMapping fm = j.get<FieldMapping>();
    ASSERT_TRUE(std::holds_alternative<std::string>(fm.field));
    EXPECT_EQ(std::get<std::string>(fm.field), "my_custom_field");
    EXPECT_EQ(fm.groupIndex, 2);
    ASSERT_TRUE(fm.customFieldType.has_value());
    EXPECT_EQ(fm.customFieldType.value(), "string");
}

TEST_F(FieldMappingTest, FromJson_CustomFieldTypeRejectedForStandardField) {
    nlohmann::json j = {
        {"field", "MESSAGE"},
        {"groupIndex", 1},
        {"customFieldType", "string"}
    };
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_CustomFieldTypeNullRejectedForStandardField) {
    nlohmann::json j = {
        {"field", "MESSAGE"},
        {"groupIndex", 1},
        {"customFieldType", nullptr}
    };
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_CustomFieldTypeIsTrimmed) {
    nlohmann::json j = {
        {"field", "my_custom"},
        {"groupIndex", 1},
        {"customFieldType", "  integer  "}
    };
    FieldMapping fm = j.get<FieldMapping>();
    ASSERT_TRUE(fm.customFieldType.has_value());
    EXPECT_EQ(fm.customFieldType.value(), "integer");
}

TEST_F(FieldMappingTest, FromJson_EmptyCustomFieldTypeRejected) {
    nlohmann::json j = {
        {"field", "my_custom"},
        {"groupIndex", 1},
        {"customFieldType", "   "}
    };
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_FieldNameIsTrimmed) {
    nlohmann::json j = {
        {"field", "  MESSAGE \t"},
        {"groupIndex", 2}
    };
    FieldMapping fm = j.get<FieldMapping>();
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(fm.field));
    EXPECT_EQ(std::get<LogEntryField>(fm.field), LogEntryField::MESSAGE);
}

TEST_F(FieldMappingTest, FromJson_LineBreaksCountAsBlanks) {
    const auto read = [](std::string field, std::string type) {
        return nlohmann::json{{"field", field}, {"groupIndex", 1}, {"customFieldType", type}}.get<FieldMapping>();
    };
    const auto fm = read("\r\nuser\n", "\nint\r");
    EXPECT_EQ(std::get<std::string>(fm.field), "user");
    EXPECT_EQ(fm.customFieldType, "int");
    EXPECT_THROW(read("\n", "int"), nlohmann::json::parse_error);
    EXPECT_THROW(read("user", "\r"), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_LargestGroupIndexIsRead) {
    constexpr auto largest = std::numeric_limits<size_t>::max();
    const auto fm = nlohmann::json{{"field", "MESSAGE"}, {"groupIndex", largest}}.get<FieldMapping>();
    EXPECT_EQ(fm.groupIndex, largest);
}

TEST_F(FieldMappingTest, FromJson_AKeyStandsInForTheGroup) {
    const auto read = [](const char* text) { return nlohmann::json::parse(text).get<FieldMapping>(); };
    auto fm = read(R"({"field": "message", "key": " log "})");
    EXPECT_EQ(fm.key, " log ");
    EXPECT_FALSE(fm.groupIndex);
    EXPECT_EQ(nlohmann::json(fm).dump(), R"({"field":"MESSAGE","formats":[],"key":" log "})");
    fm = read(R"({"field": "message", "key": "log", "groupIndex": 3})");
    EXPECT_EQ(fm.groupIndex, 3u);
    EXPECT_EQ(nlohmann::json(fm).dump(), R"({"field":"MESSAGE","formats":[],"groupIndex":3,"key":"log"})");
    fm = read(R"({"field": "message", "key": null, "groupIndex": 3})");
    EXPECT_FALSE(fm.key);
    EXPECT_EQ(nlohmann::json(fm).dump(), R"({"field":"MESSAGE","formats":[],"groupIndex":3})");
    for (const auto* wrong : {R"({"field": "message"})", R"({"field": "message", "key": null})", R"({"field": "message", "key": ""})",
                              R"({"field": "message", "key": 3})", R"({"field": "message", "key": "log", "groupIndex": "3"})"}) {
        EXPECT_THROW(read(wrong), nlohmann::json::exception) << wrong;
    }
}

TEST_F(FieldMappingTest, FromJson_StructuredFieldWithRegex) {
    nlohmann::json j = {
        {"field", "STRUCTURED_FIELD"},
        {"groupIndex", 3},
        {"formats", {"(user|id)=(\\w+)"}} // The regex pattern
    };
    FieldMapping fm = j.get<FieldMapping>();
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(fm.field));
    EXPECT_EQ(std::get<LogEntryField>(fm.field), LogEntryField::STRUCTURED_FIELD);
    ASSERT_TRUE(fm.compiledKvPattern != nullptr); // Check that the regex was compiled

    // Test the compiled regex
    std::string test_str = "id=testuser";
    std::smatch match;
    EXPECT_TRUE(std::regex_search(test_str, match, *fm.compiledKvPattern));
    ASSERT_EQ(match.size(), 3);
    EXPECT_EQ(match[1].str(), "id");
    EXPECT_EQ(match[2].str(), "testuser");
}

TEST_F(FieldMappingTest, FromJson_StructuredFieldUsesFirstNonEmptyRegexPattern) {
    nlohmann::json j = {
        {"field", "STRUCTURED_FIELD"},
        {"groupIndex", 3},
        {"formats", {"   ", "\v", R"((key)=(\w+))", "", R"((key):(\w+))"}}
    };
    FieldMapping fm = j.get<FieldMapping>();
    ASSERT_TRUE(fm.compiledKvPattern != nullptr);
    std::string test_str = "key=value";
    std::smatch match;
    EXPECT_TRUE(std::regex_search(test_str, match, *fm.compiledKvPattern));
    ASSERT_EQ(match.size(), 3);
    EXPECT_EQ(match[1].str(), "key");
    EXPECT_EQ(match[2].str(), "value");
    ASSERT_EQ(fm.compiledKvPatterns.size(), 2u);
    EXPECT_EQ(fm.compiledKvPatterns.front(), fm.compiledKvPattern);
    EXPECT_TRUE(std::regex_match("key:value", *fm.compiledKvPatterns.back()));
}

TEST_F(FieldMappingTest, FromJson_InvalidRegex) {
    nlohmann::json j = {
        {"field", "STRUCTURED_FIELD"},
        {"groupIndex", 1},
        {"formats", {"["}} // Invalid regex
    };
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_RejectsInvalidLaterStructuredPattern) {
    const nlohmann::json j = {
        {"field", "STRUCTURED_FIELD"}, {"groupIndex", 1},
        {"formats", {"(a)=(.)", " ", "(a):(.)", "[invalid"}}
    };
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_StructuredFieldDistinguishesMissingAndEmptyFormats) {
    nlohmann::json j = {
        {"field", "STRUCTURED_FIELD"},
        {"groupIndex", 1}
    };
    const auto mapping = j.get<FieldMapping>();
    EXPECT_FALSE(mapping.compiledKvPattern);
    EXPECT_TRUE(mapping.compiledKvPatterns.empty());
    EXPECT_EQ(nlohmann::json(mapping), j);

    j["formats"] = nlohmann::json::array();
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_StructuredFieldEmptyFormatsRejected) {
    nlohmann::json j = {
        {"field", "STRUCTURED_FIELD"},
        {"groupIndex", 1},
        {"formats", {"", "   "}}
    };
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_MissingField) {
    nlohmann::json j = {
        {"groupIndex", 1}
    };
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_EmptyFieldRejected) {
    nlohmann::json j = {
        {"field", "   "},
        {"groupIndex", 1}
    };
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_ReservedCustomTokenRejected) {
    nlohmann::json j = {
        {"field", "CUSTOM"},
        {"groupIndex", 1}
    };
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_MissingGroupIndex) {
    nlohmann::json j = {
        {"field", "MESSAGE"}
    };
    EXPECT_THROW(j.get<FieldMapping>(), nlohmann::json::parse_error);
}

TEST_F(FieldMappingTest, FromJson_NullCountsAsLeftOutAndWrongTypesAreNamed) {
    const auto mapping = nlohmann::json::parse(
        R"({"field": "user", "groupIndex": null, "formats": null, "customFieldType": null})").get<FieldMapping>();
    EXPECT_EQ(std::get<std::string>(mapping.field), "user");
    EXPECT_FALSE(mapping.groupIndex.has_value());
    EXPECT_TRUE(mapping.formats.empty());
    EXPECT_FALSE(mapping.customFieldType.has_value());

    const std::vector<std::tuple<std::string, nlohmann::json, std::string>> wrong = {
        {"groupIndex", "one", "'groupIndex' must be an integer or null"},
        {"groupIndex", -1, "'groupIndex' must be non-negative"},
        {"formats", "not-an-array", "'formats' must be an array or null"},
        {"customFieldType", 123, "'customFieldType' must be a string or null"},
    };
    for (const auto& [key, value, message] : wrong) {
        SCOPED_TRACE(message);
        nlohmann::json j = {{"field", "user"}, {"groupIndex", 1}};
        j[key] = value;
        try {
            (void)j.get<FieldMapping>();
            ADD_FAILURE() << "accepted";
        } catch (const nlohmann::json::type_error& error) {
            EXPECT_TRUE(std::string(error.what()).contains(message)) << error.what();
        }
    }
}

TEST_F(FieldMappingTest, FromJson_NullFormatsClearsFormats) {
    FieldMapping fm(LogEntryField::MESSAGE, std::make_optional<size_t>(1), std::vector<std::string>{"%Y-%m-%d"});
    nlohmann::json j = {
        {"field", "MESSAGE"},
        {"groupIndex", 1},
        {"formats", nullptr}
    };
    j.get_to(fm);
    EXPECT_TRUE(fm.formats.empty());
}

TEST_F(FieldMappingTest, FromJsonGetTo_ResetsPreviousState) {
    std::vector<std::string> formats = {"%Y-%m-%d"};
    FieldMapping fm("old_custom", std::make_optional<size_t>(7), formats, std::make_optional<std::string>("string"));
    fm.compiledKvPattern = std::make_shared<const std::regex>("old");

    nlohmann::json j = {
        {"field", "MESSAGE"},
        {"groupIndex", 2}
    };

    j.get_to(fm);
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(fm.field));
    EXPECT_EQ(std::get<LogEntryField>(fm.field), LogEntryField::MESSAGE);
    EXPECT_EQ(fm.groupIndex, 2);
    EXPECT_TRUE(fm.formats.empty());
    EXPECT_FALSE(fm.customFieldType.has_value());
    EXPECT_TRUE(fm.compiledKvPattern == nullptr);
}


TEST_F(FieldMappingTest, ToJson_StandardField) {
    FieldMapping fm(LogEntryField::MESSAGE, std::make_optional<size_t>(2));
    nlohmann::json j = fm;
    EXPECT_EQ(j["field"], "MESSAGE");
    EXPECT_EQ(j["groupIndex"], 2);
}

TEST_F(FieldMappingTest, ToJson_CustomField) {
    // Explicitly use std::vector<std::string> to avoid ambiguity
    std::vector<std::string> formats = {};
    FieldMapping fm("my_field", std::make_optional<size_t>(3), formats, std::make_optional<std::string>("integer"));
    nlohmann::json j = fm;
    EXPECT_EQ(j["field"], "my_field");
    EXPECT_EQ(j["groupIndex"], 3);
    EXPECT_EQ(j["customFieldType"], "integer");
}

TEST_F(FieldMappingTest, CopyConstructor_SharesRegex) {
    FieldMapping fm1;
    fm1.field = LogEntryField::STRUCTURED_FIELD;
    fm1.formats = {"test_regex"};
    fm1.compiledKvPattern = std::make_shared<std::regex>("test_regex");

    FieldMapping fm2 = fm1; // Copy constructor

    // The shared_ptr should be copied, not the regex object itself.
    // Both pointers should point to the same memory address.
    EXPECT_EQ(fm1.compiledKvPattern.get(), fm2.compiledKvPattern.get());
    EXPECT_EQ(fm1.compiledKvPattern.use_count(), 2);
}

TEST(DeprecatedConstructors, FieldMappingLegacy) {
    // This test is to ensure the deprecated constructors still compile and work.
    // Suppress deprecation warnings for this specific test case.
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

    FieldMapping fm1(LogEntryField::MESSAGE, 1, "%s");
    EXPECT_EQ(fm1.groupIndex.value(), 1);
    EXPECT_EQ(fm1.formats[0], "%s");

    const char* fmt = "%d";
    FieldMapping fm2(LogEntryField::LINE_NUMBER, 2, fmt);
     EXPECT_EQ(fm2.groupIndex.value(), 2);
    EXPECT_EQ(fm2.formats[0], "%d");

    EXPECT_TRUE(FieldMapping(LogEntryField::MESSAGE, 1, "").formats.empty());

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
}

int main(int argc, char **argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
