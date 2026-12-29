// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "config/utils.h"
#include <variant>

TEST(ConfigUtilsTest, ParseFieldMappingString_ValidKnownField) {
    auto result = ConfigUtils::parseFieldMappingString("1=timestamp:%Y-%m-%d");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->groupIndex.value_or(0), 1u);
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(result->field));
    EXPECT_EQ(std::get<LogEntryField>(result->field), LogEntryField::TIMESTAMP);
    ASSERT_EQ(result->formats.size(), 1u);
    EXPECT_EQ(result->formats[0], "%Y-%m-%d");
}

TEST(ConfigUtilsTest, ParseFieldMappingString_ValidKnownField_NoFormat) {
    auto result = ConfigUtils::parseFieldMappingString("2=level");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->groupIndex.value_or(0), 2u);
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(result->field));
    EXPECT_EQ(std::get<LogEntryField>(result->field), LogEntryField::LEVEL);
    EXPECT_TRUE(result->formats.empty());
}

TEST(ConfigUtilsTest, ParseFieldMappingString_ValidCustomField) {
    auto result = ConfigUtils::parseFieldMappingString("3=my_custom_field");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->groupIndex.value_or(0), 3u);
    
    // ConfigUtils::parseFieldMappingString implementation checks if stringToLogEntryField returns UNKNOWN.
    // If unknown, it stores it as a custom field name (string) in the variant, 
    // OR it might store it as LogEntryField::UNKNOWN if the string was literally "unknown"? 
    // Looking at src/config/Utils.cpp logic:
    // LogEntryField field = Utils::stringToLogEntryField(fieldName);
    // if (field != LogEntryField::UNKNOWN) { ... } else { return FieldMapping(fieldName ...); }
    // So it should be a string in the variant.
    
    ASSERT_TRUE(std::holds_alternative<std::string>(result->field));
    EXPECT_EQ(std::get<std::string>(result->field), "my_custom_field");
    EXPECT_TRUE(result->formats.empty());
}

TEST(ConfigUtilsTest, ParseFieldMappingString_ValidCustomField_WithFormat) {
    auto result = ConfigUtils::parseFieldMappingString("4=my_field:some_format");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->groupIndex.value_or(0), 4u);
    ASSERT_TRUE(std::holds_alternative<std::string>(result->field));
    EXPECT_EQ(std::get<std::string>(result->field), "my_field");
    ASSERT_EQ(result->formats.size(), 1u);
    EXPECT_EQ(result->formats[0], "some_format");
}

TEST(ConfigUtilsTest, ParseFieldMappingString_InvalidFormat_NoEquals) {
    EXPECT_FALSE(ConfigUtils::parseFieldMappingString("1"));
    auto result = ConfigUtils::parseFieldMappingString("invalid");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ::Code::InvalidArgument);
}

TEST(ConfigUtilsTest, ParseFieldMappingString_InvalidFormat_NonNumericIndex) {
    EXPECT_FALSE(ConfigUtils::parseFieldMappingString("2x=level"));
    auto result = ConfigUtils::parseFieldMappingString("a=timestamp");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ::Code::InvalidArgument);
}

TEST(ConfigUtilsTest, ParseFieldMappingString_KeepsCommasThatStartNoOtherMapping) {
    const auto result = ConfigUtils::parseFieldMappingString(R"(3=structured_field:(\w{1,3})=(\d),)");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->formats, (std::vector<std::string>{R"((\w{1,3})=(\d),)"}));
}

TEST(ConfigUtilsTest, ParseFieldMappingString_JsonInputNamesKeys) {
    const auto read = [](std::string_view text) { return ConfigUtils::parseFieldMappingString(text, true); };
    auto result = read(" http:status = code ");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->key, "http:status");
    EXPECT_FALSE(result->groupIndex);
    EXPECT_EQ(std::get<std::string>(result->field), "code");
    result = read("1=timestamp:%d=%m");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->key, "1");
    EXPECT_FALSE(result->groupIndex);
    EXPECT_EQ(std::get<LogEntryField>(result->field), LogEntryField::TIMESTAMP);
    EXPECT_EQ(result->formats, (std::vector<std::string>{"%d=%m"}));
    EXPECT_FALSE(ConfigUtils::parseFieldMappingString("1=level")->key);
    EXPECT_EQ(read("log").error().message, "Invalid field map format. Expected 'KEY=FIELD[:FORMAT]', got: log");
    EXPECT_EQ(read(" =message").error().message, "Invalid field map format. Expected 'KEY=FIELD[:FORMAT]', got: =message");
    EXPECT_EQ(read("log= ").error().message, "Invalid field map format. Field name cannot be empty: log=");
    EXPECT_EQ(read("log=message,time=when").error().message, "Invalid field map 'log=message,time=when'. Repeat --field-map for each key.");
    EXPECT_EQ(read("log=message, 1=when").error().message, "Invalid field map 'log=message, 1=when'. Repeat --field-map for each key.");
    EXPECT_EQ(read("at=time:%F,log=message").error().message, "Invalid field map 'at=time:%F,log=message'. Repeat --field-map for each key.");
    EXPECT_TRUE(read(R"(data=structured_field:,(\w+)=(\w+))"));

    // Only the formats of the same key belong together.
    const auto several = ConfigUtils::parseFieldMappingStrings({"a=time:%s", "b=time:%F", "a=time:%T"}, true);
    ASSERT_TRUE(several.has_value());
    ASSERT_EQ(several->size(), 2u);
    EXPECT_EQ(several->at(0).key, "b");
    EXPECT_EQ(several->at(1).key, "a");
    EXPECT_EQ(several->at(1).formats, (std::vector<std::string>{"%T", "%s"}));
}

TEST(ConfigUtilsTest, ParseFieldMappingString_InvalidFormat_EmptyField) {
    auto result = ConfigUtils::parseFieldMappingString("1=");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ::Code::InvalidArgument);
}

TEST(ConfigUtilsTest, ParseFieldMappingString_TrimsWhitespaceInAllParts) {
    auto result = ConfigUtils::parseFieldMappingString("  7 \t = \t timestamp \t : \t %Y-%m-%d %H:%M:%S \t ");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->groupIndex.value_or(0), 7u);
    ASSERT_TRUE(std::holds_alternative<LogEntryField>(result->field));
    EXPECT_EQ(std::get<LogEntryField>(result->field), LogEntryField::TIMESTAMP);
    ASSERT_EQ(result->formats.size(), 1u);
    EXPECT_EQ(result->formats[0], "%Y-%m-%d %H:%M:%S");
}

TEST(ConfigUtilsTest, ParseFieldMappingString_RejectsWhitespaceOnlyFieldName) {
    auto result = ConfigUtils::parseFieldMappingString("4=   \t  ");
    EXPECT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ::Code::InvalidArgument);
}

TEST(ConfigUtilsTest, ParseFieldMappingStrings_MultipleValid) {
    std::vector<std::string> inputs = {"1=timestamp", "2=level"};
    auto result = ConfigUtils::parseFieldMappingStrings(inputs);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 2u);
    
    EXPECT_EQ(std::get<LogEntryField>(result->at(0).field), LogEntryField::TIMESTAMP);
    EXPECT_EQ(std::get<LogEntryField>(result->at(1).field), LogEntryField::LEVEL);
}

TEST(ConfigUtilsTest, TimeFormatsOfOneGroupShareAMapping) {
    const auto result = ConfigUtils::parseFieldMappingStrings(
        {"1=timestamp:%Y", "2=level", "1=timestamp:%d/%b", "3=timestamp:%H", "2=level", "2=timestamp:%j"});
    ASSERT_TRUE(result);
    ASSERT_EQ(result->size(), 5u);
    EXPECT_EQ(result->at(1).formats, (std::vector<std::string>{"%d/%b", "%Y"}));
    EXPECT_EQ(result->at(2).formats, std::vector<std::string>{"%H"});
}

TEST(ConfigUtilsTest, ParseFieldMappingString_RejectsGroupIndexZero) {
    auto result = ConfigUtils::parseFieldMappingString("0=timestamp");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ::Code::InvalidArgument);
    EXPECT_NE(result.error().message.find("start at 1"), std::string::npos);
}

TEST(ConfigUtilsTest, ParseFieldMappingStrings_OneInvalid) {
    std::vector<std::string> inputs = {"1=timestamp", "invalid"};
    auto result = ConfigUtils::parseFieldMappingStrings(inputs);
    EXPECT_FALSE(result.has_value());
}

TEST(ConfigUtilsTest, WhitespaceOnlyTimestampFormatIsOmitted) {
    const auto result = ConfigUtils::parseFieldMappingString("1=timestamp:\v\f");
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->formats.empty());
}
