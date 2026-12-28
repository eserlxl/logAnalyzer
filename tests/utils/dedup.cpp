// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/dedup.h"
#include "core/log/types.h"
#include <gtest/gtest.h>
#include <chrono>
#include <vector>

class DedupFieldTest : public ::testing::Test {
protected:
    static LogEntry makeEntry(LogLevel level, const std::string& msg, const std::string& src = "f.cpp",
                              std::map<std::string, std::string> custom = {}) {
        LogEntry e;
        e.level = level;
        e.message = msg;
        e.sourceFile = src;
        e.customFields = std::move(custom);
        return e;
    }
};

TEST_F(DedupFieldTest, DedupByMessage) {
    std::vector<LogEntry> entries = {
        makeEntry(LogLevel::INFO, "hello"),
        makeEntry(LogLevel::INFO, "world"),
        makeEntry(LogLevel::WARNING, "hello"),
        makeEntry(LogLevel::ERROR, "world"),
        makeEntry(LogLevel::INFO, "unique"),
    };
    Utils::applyDedupField(entries, "message");
    ASSERT_EQ(entries.size(), 3u);
    ASSERT_EQ(entries[0].message, "hello");
    ASSERT_EQ(entries[1].message, "world");
    ASSERT_EQ(entries[2].message, "unique");
}

TEST_F(DedupFieldTest, DedupByLevel) {
    std::vector<LogEntry> entries = {
        makeEntry(LogLevel::INFO, "a"),
        makeEntry(LogLevel::INFO, "b"),
        makeEntry(LogLevel::ERROR, "c"),
    };
    Utils::applyDedupField(entries, "level");
    ASSERT_EQ(entries.size(), 2u);
    ASSERT_EQ(entries[0].level, LogLevel::INFO);
    ASSERT_EQ(entries[1].level, LogLevel::ERROR);
}

TEST_F(DedupFieldTest, DedupByCustomField) {
    std::vector<LogEntry> entries = {
        makeEntry(LogLevel::INFO, "a", "f.cpp", {{"session", "s1"}}),
        makeEntry(LogLevel::INFO, "b", "f.cpp", {{"session", "s2"}}),
        makeEntry(LogLevel::INFO, "c", "f.cpp", {{"session", "s1"}}),
    };
    Utils::applyDedupField(entries, "session");
    ASSERT_EQ(entries.size(), 2u);
    ASSERT_EQ(entries[0].customFields.at("session"), "s1");
    ASSERT_EQ(entries[1].customFields.at("session"), "s2");
}

TEST_F(DedupFieldTest, AbsentCustomFieldKeepsAll) {
    std::vector<LogEntry> entries = {
        makeEntry(LogLevel::INFO, "a"),
        makeEntry(LogLevel::INFO, "b"),
        makeEntry(LogLevel::INFO, "c"),
    };
    Utils::applyDedupField(entries, "no_such_field");
    ASSERT_EQ(entries.size(), 3u);
}

TEST_F(DedupFieldTest, MissingFieldsAndLiteralValuesDoNotCollide) {
    const std::vector<LogEntry> original = {
        makeEntry(LogLevel::INFO, "missing one"),
        makeEntry(LogLevel::INFO, "literal first", "f.cpp", {{"user", "__absent__0"}}),
        makeEntry(LogLevel::INFO, "missing two"),
        makeEntry(LogLevel::INFO, "literal last", "f.cpp", {{"user", "__absent__0"}}),
        makeEntry(LogLevel::INFO, "empty first", "f.cpp", {{"user", ""}}),
        makeEntry(LogLevel::INFO, "empty last", "f.cpp", {{"user", ""}}),
    };
    auto first = original;
    Utils::applyDedupField(first, "user");
    EXPECT_EQ(first, (std::vector{original[0], original[1], original[2], original[4]}));

    auto last = original;
    Utils::applyDedupField(last, "user", true);
    EXPECT_EQ(last, (std::vector{original[0], original[2], original[3], original[5]}));
}

TEST_F(DedupFieldTest, EmptyFieldIsNoOp) {
    std::vector<LogEntry> entries = {
        makeEntry(LogLevel::INFO, "x"),
        makeEntry(LogLevel::INFO, "x"),
    };
    Utils::applyDedupField(entries, "");
    ASSERT_EQ(entries.size(), 2u);
}

TEST_F(DedupFieldTest, GetDedupKeyLevel) {
    LogEntry e = makeEntry(LogLevel::ERROR, "msg");
    ASSERT_EQ(Utils::getDedupKey(e, "level"), "ERROR");
}

TEST_F(DedupFieldTest, GetDedupKeyMessage) {
    LogEntry e = makeEntry(LogLevel::INFO, "hello world");
    ASSERT_EQ(Utils::getDedupKey(e, "message"), "hello world");
}

TEST_F(DedupFieldTest, GetDedupKeyCustom) {
    LogEntry e = makeEntry(LogLevel::INFO, "x", "f.cpp", {{"txid", "abc123"}});
    ASSERT_EQ(Utils::getDedupKey(e, "txid"), "abc123");
}

TEST_F(DedupFieldTest, SingleFieldKeyStaysUnencoded) {
    const auto entry = makeEntry(LogLevel::INFO, "first:second");
    EXPECT_EQ(Utils::getDedupKey(entry, "message", {}), "first:second");
}

TEST_F(DedupFieldTest, CompositeKeysRespectBoundariesAndRequireEveryField) {
    const std::vector<std::string> more{"y", "custom.level"};
    auto entry = makeEntry(LogLevel::INFO, "one", "f.cpp", {{"x", "a:b"}, {"y", "c"}, {"level", ""}});
    const auto first = Utils::getDedupKey(entry, "x", more);
    ASSERT_TRUE(first);
    entry.customFields["x"] = "a";
    entry.customFields["y"] = "b:c";
    const auto second = Utils::getDedupKey(entry, "x", more);
    ASSERT_TRUE(second);
    EXPECT_NE(first, second);
    entry.customFields["level"] = "debug";
    EXPECT_NE(Utils::getDedupKey(entry, "x", more), second);
    entry.customFields.erase("y");
    EXPECT_EQ(Utils::getDedupKey(entry, "x", more), std::nullopt);
}

TEST_F(DedupFieldTest, LiteralCustomKeyWinsEvenWhenEmptyAndFallbackStopsAfterOnePrefix) {
    auto entry = makeEntry(LogLevel::INFO, "msg", "f.cpp", {{"x", "plain"}, {"custom.x", ""}});
    EXPECT_EQ(Utils::getDedupKey(entry, "custom.x"), "");
    EXPECT_EQ(Utils::getDedupKey(entry, "custom.custom.x"), "");
    entry.customFields.erase("custom.x");
    EXPECT_EQ(Utils::getDedupKey(entry, "custom.x"), "plain");
    EXPECT_EQ(Utils::getDedupKey(entry, "custom.custom.x"), std::nullopt);
}

TEST_F(DedupFieldTest, StandardNamesIgnoreCaseAndCustomNamesUseExactSpelling) {
    const auto entry = makeEntry(LogLevel::ERROR, "msg", "server.cpp",
                                 {{"level", "debug"}, {"User", "alice"}, {"user", "bob"}});
    EXPECT_EQ(Utils::getDedupKey(entry, "LEVEL"), "ERROR");
    EXPECT_EQ(Utils::getDedupKey(entry, "sourceFile"), "server.cpp");
    EXPECT_EQ(Utils::getDedupKey(entry, "custom.level"), "debug");
    EXPECT_EQ(Utils::getDedupKey(entry, "User"), "alice");
    EXPECT_EQ(Utils::getDedupKey(entry, "user"), "bob");
    EXPECT_EQ(Utils::getDedupKey(entry, "USER"), std::nullopt);
}

TEST_F(DedupFieldTest, GetDedupKeyAbsent) {
    LogEntry e = makeEntry(LogLevel::INFO, "x");
    ASSERT_EQ(Utils::getDedupKey(e, "missing"), std::nullopt);
}

TEST_F(DedupFieldTest, GetDedupKeySourceAlias) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg", "server.cpp");
    ASSERT_EQ(Utils::getDedupKey(e, "source"), "server.cpp");
    ASSERT_EQ(Utils::getDedupKey(e, "source_file"), "server.cpp");
}

TEST_F(DedupFieldTest, DedupBySourceFileAlias) {
    std::vector<LogEntry> entries = {
        makeEntry(LogLevel::INFO, "a", "alpha.cpp"),
        makeEntry(LogLevel::INFO, "b", "alpha.cpp"),
        makeEntry(LogLevel::INFO, "c", "beta.cpp"),
    };
    Utils::applyDedupField(entries, "source_file");
    ASSERT_EQ(entries.size(), 2u);
    ASSERT_EQ(entries[0].sourceFile, "alpha.cpp");
    ASSERT_EQ(entries[1].sourceFile, "beta.cpp");
}

TEST_F(DedupFieldTest, GetDedupKeyId) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg");
    e.id = 42;
    ASSERT_EQ(Utils::getDedupKey(e, "id"), "42");
}

TEST_F(DedupFieldTest, GetDedupKeyIdAbsent) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg");
    ASSERT_EQ(Utils::getDedupKey(e, "id"), std::nullopt);
}

TEST_F(DedupFieldTest, GetDedupKeyLineNumber) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg");
    e.sourceLineNumber = 7;
    ASSERT_EQ(Utils::getDedupKey(e, "lineNumber"), "7");
    ASSERT_EQ(Utils::getDedupKey(e, "line_number"), "7");
}

TEST_F(DedupFieldTest, GetDedupKeyThreadId) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg");
    e.threadId = "t1";
    ASSERT_EQ(Utils::getDedupKey(e, "threadId"), "t1");
    ASSERT_EQ(Utils::getDedupKey(e, "thread_id"), "t1");
}

TEST_F(DedupFieldTest, GetDedupKeyHost) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg");
    e.host = "srv-01";
    ASSERT_EQ(Utils::getDedupKey(e, "host"), "srv-01");
}

TEST_F(DedupFieldTest, GetDedupKeyModule) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg");
    e.module = "auth";
    ASSERT_EQ(Utils::getDedupKey(e, "module"), "auth");
}

TEST_F(DedupFieldTest, GetDedupKeyLineAlias) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg");
    e.sourceLineNumber = 5;
    ASSERT_EQ(Utils::getDedupKey(e, "line"), "5");
    ASSERT_EQ(Utils::getDedupKey(e, "linenumber"), "5");
}

TEST_F(DedupFieldTest, GetDedupKeyThreadAlias) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg");
    e.threadId = "worker";
    ASSERT_EQ(Utils::getDedupKey(e, "thread"), "worker");
    ASSERT_EQ(Utils::getDedupKey(e, "threadid"), "worker");
    ASSERT_EQ(Utils::getDedupKey(e, "tid"), "worker");
}

TEST_F(DedupFieldTest, GetDedupKeySourceFileNoUnderscore) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg", "app.cpp");
    ASSERT_EQ(Utils::getDedupKey(e, "sourcefile"), "app.cpp");
}

TEST_F(DedupFieldTest, DedupByLineNumber) {
    std::vector<LogEntry> entries = {
        makeEntry(LogLevel::INFO, "a"),
        makeEntry(LogLevel::INFO, "b"),
        makeEntry(LogLevel::ERROR, "c"),
        makeEntry(LogLevel::INFO, "d"),
    };
    entries[0].sourceLineNumber = 1;
    entries[1].sourceLineNumber = 2;
    entries[2].sourceLineNumber = 1; // duplicate of entries[0] line
    entries[3].sourceLineNumber = 3;
    Utils::applyDedupField(entries, "lineNumber");
    ASSERT_EQ(entries.size(), 3u);
    ASSERT_EQ(*entries[0].sourceLineNumber, 1u);
    ASSERT_EQ(*entries[1].sourceLineNumber, 2u);
    ASSERT_EQ(*entries[2].sourceLineNumber, 3u);
}

TEST_F(DedupFieldTest, DedupByThreadId) {
    std::vector<LogEntry> entries = {
        makeEntry(LogLevel::INFO, "a"),
        makeEntry(LogLevel::INFO, "b"),
        makeEntry(LogLevel::INFO, "c"),
    };
    entries[0].threadId = "t1";
    entries[1].threadId = "t1"; // duplicate
    entries[2].threadId = "t2";
    Utils::applyDedupField(entries, "threadId");
    ASSERT_EQ(entries.size(), 2u);
    ASSERT_EQ(*entries[0].threadId, "t1");
    ASSERT_EQ(*entries[1].threadId, "t2");
}

TEST_F(DedupFieldTest, GetDedupKeyTimeAlias) {
    LogEntry e = makeEntry(LogLevel::INFO, "msg");
    e.timestamp = std::chrono::system_clock::from_time_t(0); // epoch
    const auto keyTimestamp = Utils::getDedupKey(e, "timestamp");
    ASSERT_EQ(keyTimestamp, "0");
    ASSERT_EQ(keyTimestamp, Utils::getDedupKey(e, "time"));
}

TEST_F(DedupFieldTest, DedupByTimestamp) {
    auto t0 = std::chrono::system_clock::from_time_t(0);
    auto t1 = std::chrono::system_clock::from_time_t(1);
    auto t2 = std::chrono::system_clock::from_time_t(2);
    std::vector<LogEntry> entries;
    for (auto [lvl, msg, ts] : std::initializer_list<std::tuple<LogLevel, const char*, std::chrono::system_clock::time_point>>{
            {LogLevel::INFO, "a", t0}, {LogLevel::INFO, "b", t1},
            {LogLevel::WARNING, "c", t0}, {LogLevel::ERROR, "d", t2}}) {
        auto e = makeEntry(lvl, msg);
        e.timestamp = ts;
        entries.push_back(e);
    }
    Utils::applyDedupField(entries, "timestamp");
    ASSERT_EQ(entries.size(), 3u);
    ASSERT_EQ(entries[0].message, "a"); // first t0 kept
    ASSERT_EQ(entries[1].message, "b"); // t1 kept
    ASSERT_EQ(entries[2].message, "d"); // t2 kept

    std::vector<LogEntry> untimed = {
        makeEntry(LogLevel::INFO, "no-time-1"),
        makeEntry(LogLevel::WARNING, "no-time-2"),
    };
    EXPECT_EQ(Utils::getDedupKey(untimed[0], "timestamp"), std::nullopt);
    Utils::applyDedupField(untimed, "timestamp");
    ASSERT_EQ(untimed.size(), 2u);
    EXPECT_EQ(untimed[0].message, "no-time-1");
    EXPECT_EQ(untimed[1].message, "no-time-2");
}

TEST_F(DedupFieldTest, DedupByTimestampPreservesSubsecondPrecision) {
    using namespace std::chrono_literals;
    auto first = makeEntry(LogLevel::INFO, "first");
    auto second = makeEntry(LogLevel::INFO, "second");
    auto duplicate = makeEntry(LogLevel::INFO, "duplicate");
    first.timestamp = std::chrono::system_clock::time_point{} + 100ms;
    second.timestamp = *first.timestamp + 400ms;
    duplicate.timestamp = first.timestamp;
    std::vector entries{first, second, duplicate};

    Utils::applyDedupField(entries, "timestamp");
    EXPECT_EQ(entries, (std::vector{first, second}));
}

TEST_F(DedupFieldTest, DedupById) {
    std::vector<LogEntry> entries;
    for (auto [id, msg] : std::initializer_list<std::pair<size_t, const char*>>{
            {5, "a"}, {6, "b"}, {5, "c"}, {7, "d"}}) {
        auto e = makeEntry(LogLevel::INFO, msg);
        e.id = id;
        entries.push_back(e);
    }
    Utils::applyDedupField(entries, "id");
    ASSERT_EQ(entries.size(), 3u);
    ASSERT_EQ(entries[0].id.value(), 5u);
    ASSERT_EQ(entries[1].id.value(), 6u);
    ASSERT_EQ(entries[2].id.value(), 7u);
}

TEST_F(DedupFieldTest, KeepLastByCustomFieldKeepsLastOccurrenceInOrder) {
    std::vector<LogEntry> entries = {
        makeEntry(LogLevel::INFO, "first-s1", "f.cpp", {{"session", "s1"}}),
        makeEntry(LogLevel::INFO, "first-s2", "f.cpp", {{"session", "s2"}}),
        makeEntry(LogLevel::INFO, "last-s1", "f.cpp", {{"session", "s1"}}),
        makeEntry(LogLevel::INFO, "last-s2", "f.cpp", {{"session", "s2"}}),
    };
    Utils::applyDedupField(entries, "session", /*keepLast=*/true);
    ASSERT_EQ(entries.size(), 2u);
    // The last occurrence of each key survives, in original relative order.
    EXPECT_EQ(entries[0].message, "last-s1");
    EXPECT_EQ(entries[1].message, "last-s2");
}

TEST_F(DedupFieldTest, KeepLastPreservesEntriesThatStayInPlace) {
    const auto first = makeEntry(LogLevel::INFO, "first", "f.cpp", {{"user", "alice"}, {"role", "admin"}});
    const auto last = makeEntry(LogLevel::INFO, "last", "f.cpp", {{"user", "bob"}, {"role", "owner"}});
    std::vector entries{first, makeEntry(LogLevel::INFO, "old", "f.cpp", {{"user", "bob"}}), last};

    Utils::applyDedupField(entries, "user", true);
    EXPECT_EQ(entries, (std::vector{first, last}));
}

TEST_F(DedupFieldTest, KeepLastByMessageDiffersFromKeepFirst) {
    const std::vector<LogEntry> base = {
        makeEntry(LogLevel::INFO, "hello", "a.cpp"),
        makeEntry(LogLevel::WARNING, "hello", "b.cpp"),
        makeEntry(LogLevel::ERROR, "world", "c.cpp"),
    };

    std::vector<LogEntry> first = base;
    Utils::applyDedupField(first, "message", /*keepLast=*/false);
    ASSERT_EQ(first.size(), 2u);
    EXPECT_EQ(first[0].sourceFile, "a.cpp");  // first "hello"

    std::vector<LogEntry> last = base;
    Utils::applyDedupField(last, "message", /*keepLast=*/true);
    ASSERT_EQ(last.size(), 2u);
    EXPECT_EQ(last[0].sourceFile, "b.cpp");   // last "hello"
    EXPECT_EQ(last[1].sourceFile, "c.cpp");
}

TEST_F(DedupFieldTest, KeepLastDefaultParamIsKeepFirst) {
    std::vector<LogEntry> entries = {
        makeEntry(LogLevel::INFO, "x", "a.cpp"),
        makeEntry(LogLevel::INFO, "x", "b.cpp"),
    };
    Utils::applyDedupField(entries, "message");  // default keepLast=false
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].sourceFile, "a.cpp");
}
