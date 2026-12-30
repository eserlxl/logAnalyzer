// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "helper.h"
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

using namespace filter;

namespace {

const auto startupQuery = parseQuery("level = eRrOr");

void expectRoundTrip(const std::string& query, const std::string& syntax, const LogEntry& entry, bool expected) {
    SCOPED_TRACE(query);
    const auto expression = parseQuery(query);
    ASSERT_TRUE(expression) << expression.error().message;
    EXPECT_EQ(expression->evaluate(entry), expected);
    const auto printed = expression->toString();
    EXPECT_EQ(printed, syntax);
    expectQuery(printed, entry, expected);
}

} // namespace

TEST(QuerySyntax, LevelQueryBeforeMain) {
    ASSERT_TRUE(startupQuery) << startupQuery.error().message;
    EXPECT_EQ(startupQuery->evaluate(LogEntry{.level = LogLevel::ERROR}), true);
    EXPECT_EQ(startupQuery->evaluate(LogEntry{.level = LogLevel::INFO}), false);
    EXPECT_FALSE(parseQuery("level = ERR"));
    EXPECT_FALSE(parseQuery("level in (INFO, ERR)"));
}

TEST(QuerySyntax, LogicalSymbolsWithoutSpaces) {
    LogEntry entry;
    entry.customFields = {{"a", "1"}, {"b", "2"}};
    expectQuery("a=1&&b=2", entry, true);
    expectQuery("a=1||b=2", entry, true);
    entry.customFields["b"] = "3";
    expectQuery("a=1&&b=2", entry, false);
    expectQuery("a=1||b=2", entry, true);
}

TEST(QuerySyntax, LogicalPrecedence) {
    LogEntry entry;
    entry.customFields = {{"a", "1"}, {"b", "2"}, {"c", "3"}};
    expectQuery("a=1 or b=2 and not c=3", entry, true);
    expectQuery("(a=1 or b=2) and not c=3", entry, false);
    expectQuery("a=0 or b=2 and not c=4", entry, true);
    expectQuery("a=0||b=2 and !c=3", entry, false);
}

TEST(QuerySyntax, QuotedRegexKeepsCharacterClassesAndLiteralDots) {
    LogEntry digits;
    digits.message = "err 123 a.b";
    LogEntry letters;
    letters.message = "err ddd aXb";
    for (const char* query : {R"(msg regex "\d+")", R"(msg regex "\\d+")", R"(msg regex '\d+')", R"(msg regex "a\.b")"}) {
        expectQuery(query, digits, true);
        expectQuery(query, letters, false);
    }
}

TEST(QuerySyntax, OnlyTheSuffixLetsAPatternIgnoreCase) {
    LogEntry entry;
    entry.message = "Disk FULL";
    entry.customFields = {{"user", "Jane"}};
    expectRoundTrip("message regex 'full$'", R"(MESSAGE REGEX "full$")", entry, false);
    expectRoundTrip("message regex_i 'full$'", R"(MESSAGE REGEX_I "full$")", entry, true);
    expectRoundTrip("user Regex_I ^JANE$", R"(user REGEX_I "^JANE$")", entry, true);
    expectRoundTrip("message contains_i 'full'", R"(MESSAGE CONTAINS_I "full")", entry, true);
}

TEST(QuerySyntax, QuotedTextEscapesOnlyQuotesAndBackslashes) {
    LogEntry entry;
    entry.message = R"(C:\new\logs)";
    expectQuery(R"(msg = "C:\new\logs")", entry, true);
    expectQuery(R"(msg = 'C:\\new\\logs')", entry, true);
    entry.message = R"(say "hi")";
    expectQuery(R"(msg = "say \"hi\"")", entry, true);
    expectQuery(R"(msg = 'say \"hi\"')", entry, true);
    entry.message = "it's";
    expectQuery(R"(msg = 'it\'s')", entry, true);
    expectQuery(R"(msg = "it\'s")", entry, true);

    for (const char* query : {R"(msg = "end\)", R"(msg = 'end\)", R"(msg = "end\")"}) {
        SCOPED_TRACE(query);
        const auto result = parseQuery(query);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().code, Code::InvalidArgument);
        EXPECT_NE(result.error().message.find("Unterminated string literal"), std::string::npos);
    }
}

TEST(QuerySyntax, CustomFieldCanShareAStandardName) {
    LogEntry entry;
    entry.level = LogLevel::ERROR;
    entry.customFields = {{"level", "x"}, {"custom.level", "y"}};

    auto expression = parseQuery("custom.level = 'x'");
    ASSERT_TRUE(expression.has_value()) << expression.error().toString();
    EXPECT_TRUE(expression->evaluate(entry).value_or(false));
    ASSERT_TRUE(expression->getCondition().has_value());
    nlohmann::json json = *expression->getCondition();
    EXPECT_EQ(json.at("field"), "CUSTOM");
    EXPECT_EQ(json.at("customField"), "level");

    FilterCondition condition;
    ASSERT_TRUE(from_json(json, condition).has_value());
    EXPECT_TRUE(FilterExpression::makeCondition(condition).evaluate(entry).value_or(false));

    json = {{"field", "custom.level"}, {"op", "EQUALS"}, {"value", "y"}};
    ASSERT_TRUE(from_json(json, condition).has_value());
    EXPECT_TRUE(FilterExpression::makeCondition(condition).evaluate(entry).value_or(false));
    json = condition;
    EXPECT_EQ(json.at("field"), "custom.level");
    EXPECT_FALSE(json.contains("customField"));
    ASSERT_TRUE(from_json(json, condition).has_value());
    EXPECT_TRUE(FilterExpression::makeCondition(condition).evaluate(entry).value_or(false));

    expectQuery("custom.level in ('x')", entry, true);
    expectQuery("custom.level is present", entry, true);
    expectQuery("custom.level is not null", entry, true);
    expectQuery("custom.other is not null", entry, false);
    expectQuery("custom.level is null", entry, false);
    expectQuery("custom.other is null", entry, true);
}

TEST(QuerySyntax, InListsUseTextCaseAndLevelAliases) {
    LogEntry entry;
    entry.customFields = {{"user", "Alice"}};
    expectQuery("user in ('Alice')", entry, true);
    entry.customFields["user"] = "alice";
    expectQuery("user in ('Alice')", entry, false);
    expectQuery("user not in ('Alice')", entry, true);
    expectQuery("user = 'Alice'", entry, false);
    entry.customFields["status"] = "502";
    expectQuery("status in (500,502)", entry, true);
    expectQuery("status not in (500, 502)", entry, false);

    entry.level = LogLevel::WARNING;
    expectQuery("level in ('warn', 'error')", entry, true);
    entry.level = LogLevel::ERROR;
    expectQuery("level in ('warn', 'error')", entry, true);
    entry.level = LogLevel::INFO;
    expectQuery("level in ('warn', 'error')", entry, false);
}

TEST(QuerySyntax, RoundTripPreservesCustomFieldNames) {
    LogEntry entry;
    entry.customFields["id"] = "0";
    expectRoundTrip("custom.id=0", "custom.id EQUALS 0", entry, true);
    expectRoundTrip("custom.id is present", "custom.id IS_PRESENT", entry, true);
    for (const std::string name : {"mSg", "CuStOm.level", "aNd", "OR", "Not", "is"}) {
        entry.customFields[name] = "x";
        const auto field = "custom." + name;
        expectRoundTrip(field + "='x'", field + R"( EQUALS "x")", entry, true);
    }
    for (const std::string sign : {" ", "\t", "\n", "\r", "\f", "\v", "(", ")", "'", ",", "\"", "=", "!", "<", ">", "&&", "||", " \\"}) {
        const auto name = "a" + sign + "b";
        const auto quoted = (std::ostringstream() << std::quoted(name)).str();
        entry.customFields[name] = "x";
        expectRoundTrip("Custom." + quoted + "='x'", "custom." + quoted + R"( EQUALS "x")", entry, true);
    }
    entry.customFields["request id"] = entry.customFields["level"] = "x";
    expectRoundTrip("custom.'level' = 'x'", R"(custom.level EQUALS "x")", entry, true);
    expectQuery("custom.'request id' contains'x' and not(custom.\"request id\" in(y, z))", entry, true);
    for (const auto* query : {R"("request id" = x)", R"(custom."request id = x)", R"(custom."request" id = x)"}) {
        EXPECT_FALSE(parseQuery(query)) << query;
    }
    EXPECT_TRUE(parseQuery("'request id' = x").error().message.contains(R"(custom."request id")"));
}

TEST(QuerySyntax, PrintedFieldFollowsAnEditedCondition) {
    auto condition = FilterCondition::createCustomString("user", FilterOperator::EQUALS, "ok", true);
    ASSERT_TRUE(condition);
    condition->field = LogEntryField::MESSAGE;
    const auto printed = FilterExpression(*condition).toString();
    EXPECT_EQ(printed, R"(MESSAGE EQUALS "ok")");
    const auto parsed = parseQuery(printed);
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed->validate());
    EXPECT_EQ(parsed->evaluate(LogEntry{.message = "ok", .customFields = {{"user", "other"}}}), true);
}

TEST(QuerySyntax, RoundTripDistinguishesAutoAndQuotedLiterals) {
    LogEntry entry;
    entry.customFields = {{"code", "007"}, {"flag", "TRUE"}, {"ratio", "-0.25"}};
    expectRoundTrip("code=7", "code EQUALS 7", entry, true);
    expectRoundTrip("code!=7", "code NOT_EQUALS 7", entry, false);
    expectRoundTrip("code='7'", R"(code EQUALS "7")", entry, false);
    expectRoundTrip("ratio=-2.5e-1", "ratio EQUALS -2.5e-1", entry, true);
    entry.timestamp = std::chrono::sys_days{std::chrono::year(2026)/11/1} + std::chrono::milliseconds(23400500);
    expectRoundTrip("time='2026-11-01T06:30:00.5Z'", R"(TIMESTAMP EQUALS "2026-11-01T06:30:00.5Z")", entry, true);
    const auto small = FilterExpression::makeCondition({LogEntryField::CUSTOM, FilterOperator::EQUALS, 1e-9,
                                                        FilterValueType::AUTO, true, std::nullopt, "tiny"});
    entry.customFields["tiny"] = "0.000000001";
    expectQuery(small.toString(), entry, true);
    expectRoundTrip("flag=true", "flag EQUALS true", entry, true);
    expectRoundTrip("flag!='true'", R"(flag NOT_EQUALS "true")", entry, true);
    entry.customFields["flag"] = "FALSE";
    expectRoundTrip("flag!=False", "flag NOT_EQUALS False", entry, false);
}

TEST(QuerySyntax, RoundTripEscapesQuotedText) {
    LogEntry entry;
    entry.customFields["q"] = R"(")";
    expectRoundTrip(R"(q='"')", R"(q EQUALS "\"")", entry, true);
    entry.customFields["q"] = R"(C:\logs\)";
    expectRoundTrip(R"(q='C:\logs\\')", R"(q EQUALS "C:\\logs\\")", entry, true);
}

TEST(QuerySyntax, RoundTripPreservesSetMembers) {
    LogEntry entry;
    entry.customFields["ip"] = "";
    expectRoundTrip("ip in ('')", R"q(ip IN (""))q", entry, true);
    entry.customFields["ip"] = R"(a,"b")";
    expectRoundTrip(R"(ip not in ('a,"b"', 'end\\'))", R"q(ip NOT_IN ("a,\"b\"", "end\\"))q", entry, false);
    entry.customFields["ip"] = R"(end\)";
    expectRoundTrip(R"(ip in ('a,b', 'end\\'))", R"q(ip IN ("a,b", "end\\"))q", entry, true);
}

TEST(QuerySyntax, LongChainsParseIntoOneNode) {
    for (const auto* op : {" and ", " or "}) {
        SCOPED_TRACE(op);
        std::string query = "a=1";
        for (int i = 1; i < 4000; ++i) {
            query += op;
            query += "a=1";
        }
        const auto start = std::clock();
        auto expression = parseQuery(query);
        EXPECT_LT(std::clock() - start, CLOCKS_PER_SEC);
        ASSERT_TRUE(expression.has_value()) << expression.error().toString();
        EXPECT_EQ(expression->getExpressions().size(), 4000u);
    }
}

TEST(QuerySyntax, NestingIsBounded) {
    LogEntry entry;
    entry.customFields = {{"a", "1"}};
    expectQuery(std::string(50, '(') + "a=1" + std::string(50, ')'), entry, true);
    expectQuery(std::string(50, '!') + "a=1", entry, true);

    auto parentheses = parseQuery(std::string(100000, '(') + "a=1" + std::string(100000, ')'));
    ASSERT_FALSE(parentheses.has_value());
    EXPECT_NE(parentheses.error().message.find("nesting"), std::string::npos);

    std::string negations;
    for (int i = 0; i < 100000; ++i) negations += "not ";
    auto unary = parseQuery(negations + "a=1");
    ASSERT_FALSE(unary.has_value());
    EXPECT_NE(unary.error().message.find("nesting"), std::string::npos);

    auto mixed = parseQuery(std::string(25, '!') + std::string(26, '(') + "a=1" + std::string(26, ')'));
    ASSERT_FALSE(mixed.has_value());
    EXPECT_NE(mixed.error().message.find("nesting"), std::string::npos);
}

TEST(QuerySyntax, ErrorsIdentifyThePositionOrWord) {
    for (const auto* query : {"", "a=", "a=1 and", "a=&&b=2", "a='unterminated", "(a=1", "a=1 b=2"}) {
        SCOPED_TRACE(query);
        auto result = parseQuery(query);
        ASSERT_FALSE(result.has_value());
        EXPECT_NE(Utils::toLower(result.error().message).find("position"), std::string::npos);
    }
    auto wrongOperator = parseQuery("a EQQ 1");
    ASSERT_FALSE(wrongOperator.has_value());
    EXPECT_NE(wrongOperator.error().message.find("EQQ"), std::string::npos);
}

TEST(QuerySyntax, EscapedQuotesInStringLiterals) {
    LogEntry entry;
    entry.message = R"(Bob says "stop")";
    expectQuery(R"(message = "Bob says \"stop\"")", entry, true);
    entry.message = "Bob says stop";
    expectQuery(R"(message = "Bob says \"stop\"")", entry, false);
}

TEST(QuerySyntax, NegatedOperatorsWithMixedCaseText) {
    LogEntry entry;
    entry.message = "Sign In";
    expectQuery("msg ncti 'sign'", entry, false);
    expectQuery("msg ncti 'failed'", entry, true);
    expectQuery("msg not equals 'Sign In'", entry, false);
    expectQuery("msg not equals 'sign in'", entry, true);
}
