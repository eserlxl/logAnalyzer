// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/string.h"
#include "utils/core.h"
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <vector>
#include <limits>

// Test suite for string utility functions
class StringUtilsTest : public ::testing::Test {};

TEST_F(StringUtilsTest, Trim) {
    std::string_view whitespace = " \t\n\r\f\v";
    EXPECT_EQ(Utils::trim("   hello world   ", whitespace), "hello world");
    EXPECT_EQ(Utils::trim("hello world   ", whitespace), "hello world");
    EXPECT_EQ(Utils::trim("   hello world", whitespace), "hello world");
    EXPECT_EQ(Utils::trim("hello world", whitespace), "hello world");
    EXPECT_EQ(Utils::trim("   ", whitespace), "");
    EXPECT_EQ(Utils::trim("", whitespace), "");
    EXPECT_EQ(Utils::trim("\t\n hello \n\t", whitespace), "hello");
}

TEST_F(StringUtilsTest, Split) {
    struct Case {
        const char* text;
        std::vector<std::string> all, filled;
    };
    for (const auto& [text, all, filled] : std::vector<Case>{
             {"a,b,c", {"a", "b", "c"}, {"a", "b", "c"}}, {"a,,b", {"a", "", "b"}, {"a", "b"}},
             {",a,b", {"", "a", "b"}, {"a", "b"}}, {"a,b,", {"a", "b", ""}, {"a", "b"}},
             {",,a,b,,", {"", "", "a", "b", "", ""}, {"a", "b"}}, {"a,,,b", {"a", "", "", "b"}, {"a", "b"}},
             {"abc", {"abc"}, {"abc"}}, {"", {}, {}}, {",", {"", ""}, {}}, {",,,", {"", "", "", ""}, {}}}) {
        SCOPED_TRACE(text);
        EXPECT_EQ(Utils::split(text, ','), all);
        EXPECT_EQ(Utils::split(text, ',', true), filled);
    }
}


TEST_F(StringUtilsTest, ToLower) {
    EXPECT_EQ(Utils::toLower("Hello World"), "hello world");
    EXPECT_EQ(Utils::toLower("ALREADY lower"), "already lower");
    EXPECT_EQ(Utils::toLower("123!@#"), "123!@#");
    EXPECT_EQ(Utils::toLower(""), "");
    // Test with non-ASCII characters (should only affect ASCII part)
    EXPECT_EQ(Utils::toLower("Grüße"), "grüße");
}

TEST_F(StringUtilsTest, ToUpper) {
    EXPECT_EQ(Utils::toUpper("az{"), "AZ{");
    EXPECT_EQ(Utils::toUpper("Hello World"), "HELLO WORLD");
    EXPECT_EQ(Utils::toUpper("ALREADY UPPER"), "ALREADY UPPER");
    EXPECT_EQ(Utils::toUpper("123!@#"), "123!@#");
    EXPECT_EQ(Utils::toUpper(""), "");
    // Test with non-ASCII characters (should only affect ASCII part)
    EXPECT_EQ(Utils::toUpper("Grüße"), "GRüßE");
}

TEST_F(StringUtilsTest, CaseInsensitiveEquals) {
    EXPECT_TRUE(Utils::caseInsensitiveEquals(std::string("hello"), std::string("HELLO")));
    EXPECT_TRUE(Utils::caseInsensitiveEquals(std::string("HeLlO"), std::string("hElLo")));
    EXPECT_TRUE(Utils::caseInsensitiveEquals(std::string(""), std::string("")));
    EXPECT_FALSE(Utils::caseInsensitiveEquals(std::string("hello"), std::string("world")));
    EXPECT_FALSE(Utils::caseInsensitiveEquals(std::string("hello"), std::string("hell")));
    EXPECT_FALSE(Utils::caseInsensitiveEquals(std::string("hell"), std::string("hello")));
    EXPECT_FALSE(Utils::caseInsensitiveEquals(std::string("hello"), std::string("")));
    // Test with non-ASCII characters (should compare byte-wise for non-ASCII parts)
    EXPECT_TRUE(Utils::caseInsensitiveEquals(std::string("Grüße"), std::string("grüße")));
    EXPECT_TRUE(Utils::caseInsensitiveEquals(std::string("Grüße"), std::string("grüßE")));
}

TEST_F(StringUtilsTest, CaseInsensitiveSearch) {
    EXPECT_TRUE(Utils::caseInsensitiveSearch(std::string("Hello World"), std::string("world")));
    EXPECT_TRUE(Utils::caseInsensitiveSearch(std::string("Hello World"), std::string("WORLD")));
    EXPECT_TRUE(Utils::caseInsensitiveSearch(std::string("Hello World"), std::string("lo Wo")));
    EXPECT_TRUE(Utils::caseInsensitiveSearch(std::string("abc"), std::string(""))); // Empty pattern
    EXPECT_FALSE(Utils::caseInsensitiveSearch(std::string("Hello World"), std::string("goodbye")));
    EXPECT_FALSE(Utils::caseInsensitiveSearch(std::string(""), std::string("a"))); // Empty text
    // Test with non-ASCII characters
    EXPECT_TRUE(Utils::caseInsensitiveSearch(std::string("Ein Grüße"), std::string("grüße")));
    EXPECT_TRUE(Utils::caseInsensitiveSearch(std::string("Ein Grüße"), std::string("grüßE")));
}

TEST_F(StringUtilsTest, CaseInsensitiveStarts) {
    EXPECT_TRUE(Utils::caseInsensitiveStarts("Hello World", "Hello"));
    EXPECT_TRUE(Utils::caseInsensitiveStarts("Hello World", "hElLo"));
    EXPECT_TRUE(Utils::caseInsensitiveStarts("Test", "Test"));
    EXPECT_TRUE(Utils::caseInsensitiveStarts("Test", ""));
    EXPECT_FALSE(Utils::caseInsensitiveStarts("Hello World", "World"));
    EXPECT_FALSE(Utils::caseInsensitiveStarts("Hello", "HelloWorld"));
    EXPECT_FALSE(Utils::caseInsensitiveStarts("", "a"));
    // Test with non-ASCII characters
    EXPECT_TRUE(Utils::caseInsensitiveStarts("Grüße", "grü"));
    EXPECT_TRUE(Utils::caseInsensitiveStarts("Grüße", "GrüßE"));
}

TEST_F(StringUtilsTest, CaseInsensitiveEnds) {
    EXPECT_TRUE(Utils::caseInsensitiveEnds("Hello World", "World"));
    EXPECT_TRUE(Utils::caseInsensitiveEnds("Hello World", "wOrLd"));
    EXPECT_TRUE(Utils::caseInsensitiveEnds("Test", "Test"));
    EXPECT_TRUE(Utils::caseInsensitiveEnds("Test", ""));
    EXPECT_FALSE(Utils::caseInsensitiveEnds("Hello World", "Hello"));
    EXPECT_FALSE(Utils::caseInsensitiveEnds("World", "HelloWorld"));
    EXPECT_FALSE(Utils::caseInsensitiveEnds("", "a"));
    // Test with non-ASCII characters
    EXPECT_TRUE(Utils::caseInsensitiveEnds("Grüße", "üße"));
    EXPECT_FALSE(Utils::caseInsensitiveEnds("Grüße", "ÜßE")); // 'Ü' not matched case-insensitively
}

TEST_F(StringUtilsTest, LogEntryIdUsesSourceLineNumberAndContent) {
    const std::string wrapped = "[entry]";
    const auto id = Utils::generateLogEntryId("app.log", 12, "entry");
    const struct {
        const char* file;
        size_t lineNumber;
        std::string_view content;
    } cases[] = {
        {"other.log", 12, "entry"},
        {"app.log", 13, "entry"},
        {"app.log", 12, "different"},
    };
    EXPECT_EQ(Utils::generateLogEntryId("app.log", 12, std::string_view(wrapped).substr(1, 5)), id);
    for (const auto& [file, lineNumber, content] : cases) {
        EXPECT_NE(Utils::generateLogEntryId(file, lineNumber, content), id)
            << file << ' ' << lineNumber << ' ' << content;
    }
}

TEST_F(StringUtilsTest, ParseHumanReadableSizeBasic) {
    auto bytes = Utils::parseHumanReadableSize("1536");
    ASSERT_TRUE(bytes.has_value());
    EXPECT_EQ(*bytes, 1536u);

    auto kib = Utils::parseHumanReadableSize("1.5KB");
    ASSERT_TRUE(kib.has_value());
    EXPECT_EQ(*kib, 1536u);

    auto withWhitespace = Utils::parseHumanReadableSize(" 2 MB ");
    ASSERT_TRUE(withWhitespace.has_value());
    EXPECT_EQ(*withWhitespace, 2u * 1024u * 1024u);

    for (const auto& [text, shift] : {std::pair{"1B", 0}, std::pair{"1K", 10}, std::pair{"1m", 20}, std::pair{"1gb", 30}}) {
        EXPECT_EQ(Utils::parseHumanReadableSize(text).value(), 1ULL << shift) << text;
    }
    if constexpr (sizeof(size_t) >= 8) {
        EXPECT_EQ(Utils::parseHumanReadableSize("1TB").value(), 1ULL << 40);
    }
}

TEST_F(StringUtilsTest, ParseHumanReadableSizeKeepsEveryDigit) {
    if (std::numeric_limits<long double>::digits < std::numeric_limits<size_t>::digits) {
        GTEST_SKIP() << "long double cannot hold every size_t here";
    }
    constexpr auto largest = std::numeric_limits<size_t>::max();
    EXPECT_EQ(Utils::parseHumanReadableSize(std::to_string(largest)).value(), largest);
    EXPECT_EQ(Utils::parseHumanReadableSize(std::to_string(largest / 2 - 1)).value(), largest / 2 - 1);
}

TEST_F(StringUtilsTest, ParseHumanReadableSizeRejectsOverflow) {
    const std::string oversizedKb = std::to_string(std::numeric_limits<size_t>::max() / 1024u + 1u) + "KB";
    EXPECT_FALSE(Utils::parseHumanReadableSize(oversizedKb).has_value());
}

TEST_F(StringUtilsTest, ParseHumanReadableSizeRejectsMalformedNumericPart) {
    EXPECT_FALSE(Utils::parseHumanReadableSize("1..5KB").has_value());
    EXPECT_FALSE(Utils::parseHumanReadableSize("1.2.3").has_value());
    EXPECT_FALSE(Utils::parseHumanReadableSize("1 2KB").has_value());
    EXPECT_FALSE(Utils::parseHumanReadableSize("1e3KB").has_value());
    EXPECT_FALSE(Utils::parseHumanReadableSize("1e3").has_value());
}
