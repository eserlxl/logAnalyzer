// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "core/log/parser_utils.h"
#include <ctime>
#include <nlohmann/json.hpp>
#include <regex>
#include <sstream>

namespace {

void expectEntry(const std::map<std::string, std::string>& results,
                 const std::string& key,
                 const std::string& expectedValue) {
    auto it = results.find(key);
    ASSERT_NE(it, results.end()) << "Missing key: " << key;
    EXPECT_EQ(it->second, expectedValue) << "Unexpected value for key: " << key;
}

} // namespace

TEST(ParserUtilsTest, TruncationOnlyBacksUpAcrossValidUtf8Characters) {
    EXPECT_TRUE(Utils::truncateUtf8("é", 0).empty());
    for (const std::string character : {"é", "€", "🌍"}) {
        const std::string complete = "a" + character;
        const std::string text = complete + '\x80';
        EXPECT_EQ(Utils::truncateUtf8(text, complete.size()), complete);
        EXPECT_EQ(Utils::formatErrorPreview(text, complete.size()), complete + "...");
        for (size_t cut = 2; cut < complete.size(); ++cut) {
            EXPECT_EQ(Utils::truncateUtf8(text, cut), "a");
            EXPECT_EQ(Utils::formatErrorPreview(text, cut), "a...");
        }
    }
    for (const std::string invalid : {"\x80\x80", "\xc0\x80", "\xe2\x82", "\xed\xa0\x80",
                                      "\xf0\x80\x80\x80", "\xf4\x90\x80\x80", "\xf0\x90\x80!"}) {
        EXPECT_EQ(Utils::truncateUtf8(invalid, 1), invalid.substr(0, 1));
    }
    EXPECT_EQ(Utils::formatErrorPreview("code=500\xbf", 8), "code=500...");
}

TEST(ParserUtilsTest, Utf8CheckAgreesWithTheJsonLibrary) {
    for (const std::string text : {"", "a", "é", "€uro", "🌍", "\x80", "\xC3", "\xC3(", "\xC0\xAF", "\xE0\x80\xAF",
                                   "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xF0\x9F\x8C", "é\xFF"}) {
        SCOPED_TRACE(::testing::PrintToString(text));
        bool accepted = true;
        try {
            (void)nlohmann::json(text).dump();
        } catch (const nlohmann::json::exception&) {
            accepted = false;
        }
        EXPECT_EQ(Utils::isValidUtf8(text), accepted);
    }
}

TEST(ParserUtilsTest, ParseStructuredData_LegacyPattern) {
    std::string log = "key1=\"value1\" key2='value2' key3=value3";
    std::map<std::string, std::string> results;

    Utils::parseLegacyStructuredData(log, results);

    ASSERT_EQ(results.size(), 3u);
    expectEntry(results, "key1", "value1");
    expectEntry(results, "key2", "value2");
    expectEntry(results, "key3", "value3");
}

TEST(ParserUtilsTest, ParseStructuredData_CustomPattern_ExtractsValueFromFifthGroup) {
    // Regex where value is in group 5
    // Pattern: key=(A)|(B)|(C)|(D)
    // Groups: 1=key, 2=A, 3=B, 4=C, 5=D
    // We will match D.

    std::string log = "mykey=valD";
    // Regex explanation:
    // Group 1: key
    // Group 2: valA
    // Group 3: valB
    // Group 4: valC
    // Group 5: valD
    std::regex pattern("(\\w+)=(?:(valA)|(valB)|(valC)|(valD))");

    std::map<std::string, std::string> results;
    Utils::parseStructuredData(log, results, pattern);

    ASSERT_EQ(results.size(), 1u);
    expectEntry(results, "mykey", "valD");
}

// --- Tests for parseLegacyStructuredData ---

TEST(ParserUtilsTest, ParseLegacyStructuredData_EmptyInput) {
    std::string log;
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    EXPECT_TRUE(results.empty());
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_NoMatches) {
    std::string log = "just some arbitrary text without structured pairs";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    EXPECT_TRUE(results.empty());
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_EmbeddedKeyValueInProse) {
    std::string log = "just some arbitrary text without key=value pairs";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 1u);
    expectEntry(results, "key", "value");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_MalformedMissingClosingQuotes) {
    std::string log = "key1=\"value1 key2=value2";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 2u);
    expectEntry(results, "key1", "\"value1");
    expectEntry(results, "key2", "value2");

    std::map<std::string, std::string> singleResults;
    Utils::parseLegacyStructuredData("key1='value1 key2=value2", singleResults);
    ASSERT_EQ(singleResults.size(), 2u);
    expectEntry(singleResults, "key1", "'value1");
    expectEntry(singleResults, "key2", "value2");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_QuotesRespectBackslashParity) {
    for (char quote : {'"', '\''}) {
        for (size_t count : {1u, 3u}) {
            const std::string note = R"(C:\logs\file )" + std::string(count, '\\') + quote + R"( user=b now\\)";
            std::map<std::string, std::string> results;
            Utils::parseLegacyStructuredData("user=a note=" + std::string(1, quote) + note + quote + " next=yes", results);
            ASSERT_EQ(results.size(), 3u);
            expectEntry(results, "user", "a");
            expectEntry(results, "note", note);
            expectEntry(results, "next", "yes");
        }
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_EscapedQuoteWithoutClosingQuote) {
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(R"(note="open \" user=a)", results);
    expectEntry(results, "note", R"(open \)");
    expectEntry(results, "user", "a");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_QuotedTokenEndsInEquals) {
    for (const std::string q : {"\"", "'"}) {
        const std::string msg = "error \\" + q + "bad\\" + q + " token=abc==";
        for (const std::string suffix : {" next=yes", "", ",next=yes", "\tnext=yes", "\u00a0next=yes"}) {
            const std::string line = "msg=" + q + msg + q + suffix;
            SCOPED_TRACE(line);
            std::map<std::string, std::string> results;
            Utils::parseLegacyStructuredData(line, results);
            EXPECT_EQ(results.size(), suffix.empty() ? 1u : 2u);
            expectEntry(results, "msg", msg);
            if (!suffix.empty()) expectEntry(results, "next", "yes");
        }
        // A quoted text behind the value does not make its closing quote an opening one.
        for (const std::string& rest : {" next=" + q + " yes" + q, " said " + q + "yes" + q}) {
            std::map<std::string, std::string> results;
            Utils::parseLegacyStructuredData("msg=" + q + msg + q + rest, results);
            expectEntry(results, "msg", msg);
        }
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_QuotedFolderBeforeSpacedAssignment) {
    for (const std::string q : {"\"", "'"}) {
        for (const std::string separator : {" user = ", ",user =  \t"}) {
            for (const std::string& user : {std::string("ann"), std::string(" ann"), std::string(", ann"),
                                            std::string(" YWJj=="), std::string(R"( C:\x\)"), " a\\" + q + "b"}) {
                for (const std::string& next : {std::string(), " next=" + q + "x" + q}) {
                    const std::string line = "path=" + q + R"(C:\Tmp\)" + q + separator + q + user + q + next;
                    SCOPED_TRACE(line);
                    std::map<std::string, std::string> results;
                    Utils::parseLegacyStructuredData(line, results);
                    EXPECT_EQ(results.size(), next.empty() ? 2u : 3u);
                    expectEntry(results, "path", R"(C:\Tmp\)");
                    expectEntry(results, "user", user);
                }
            }
        }
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("path=" + q + R"(C:\Tmp\)" + q + " user=" + q + " ann" + q + " said " + q + "x" + q,
                                         results);
        expectEntry(results, "user", " ann");
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_QuotedFolderEndsInBackslash) {
    for (const char quote : {'"', '\''}) {
        const std::string q(1, quote);
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("path=" + q + R"(C:\Tmp\)" + q + " user=" + q + "ann b" + q + ", home=" + q +
                                             R"(C:\Program Files\)" + q, results);
        ASSERT_EQ(results.size(), 3u);
        expectEntry(results, "path", R"(C:\Tmp\)");
        expectEntry(results, "user", "ann b");
        expectEntry(results, "home", R"(C:\Program Files\)");

        // Without a closing quote the first folder ends the value.
        results.clear();
        Utils::parseLegacyStructuredData("from=" + q + R"(C:\in\)" + q + R"( to C:\out\)" + q + " size=5", results);
        ASSERT_EQ(results.size(), 2u);
        expectEntry(results, "from", R"(C:\in\)");
        expectEntry(results, "size", "5");

        // A quote that ends a word closes the value, whatever stands after it.
        const std::string note = "say \\" + q + "hi\\" + q + " now";
        results.clear();
        Utils::parseLegacyStructuredData("(note=" + q + note + q + ") next=yes", results);
        ASSERT_EQ(results.size(), 2u);
        expectEntry(results, "note", note);
        expectEntry(results, "next", "yes");
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_WindowsFolderEndsBeforeAnyText) {
    using Fields = std::map<std::string, std::string>;
    const auto read = [](const std::string& line) {
        Fields results;
        Utils::parseLegacyStructuredData(line, results);
        return results;
    };
    for (const std::string q : {"\"", "'"}) {
        const std::string user = "user=" + q + "ann" + q;
        for (const std::string folder : {R"(C:\)", R"(d:\Files (x86)\)", R"(\\server\share\)", R"(\\?\C:\Tmp\)", R"(Tmp\)"}) {
            for (const std::string& next : {"; " + user, "] [" + user, "|" + user, "</dir>" + user, " user = " + q + "ann" + q,
                                            " is " + q + "denied" + q + " " + user,
                                            ": " + q + "Access is denied." + q + " (" + user}) {
                const std::string line = "[path=" + q + folder + q + next;
                EXPECT_EQ(read(line), (Fields{{"path", folder}, {"user", "ann"}})) << line;
            }
            if (folder == R"(Tmp\)") continue; // Only a drive or a server tells for sure that the value is a folder.
            for (const std::string& next : {std::string(")"), " (" + q + "/tmp" + q + ")", " to " + q + " x" + q, " 5" + q + " wide"}) {
                const std::string line = "(path=" + q + folder + q + next;
                EXPECT_EQ(read(line), (Fields{{"path", folder}})) << line;
            }
        }

        // Behind a relative folder the quotes that follow decide.
        for (const std::string& value : {std::string(), std::string(" ann"), " a\\" + q + "b", std::string(R"(..\logs\)")}) {
            const std::string line = "path=" + q + R"(Tmp\)" + q + " user = " + q + value + q + " next=x";
            EXPECT_EQ(read(line), (Fields{{"path", R"(Tmp\)"}, {"user", value}, {"next", "x"}})) << line;
        }

        // Behind a separator or before a word the backslash escapes the quote.
        const std::string e = "\\" + q;
        for (const std::string& command : {R"(C:\x.exe )" + e + "/a b" + e + " -v", R"(C:\x.exe --name=)" + e + "/a b" + e,
                                           R"(C:\x.exe /out:)" + e + "/a b" + e, R"(C:\x.exe -I)" + e + "a b" + e + " x.c",
                                           e + R"(C:\My Files\x.exe)" + e + " -v ", "a:" + e + "b" + e}) {
            const std::string line = "(cmd=" + q + command + q + ") " + user;
            EXPECT_EQ(read(line), (Fields{{"cmd", command}, {"user", "ann"}})) << line;
        }
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_QuotedTextInsideAValueEndsNoFolder) {
    using Fields = std::map<std::string, std::string>;
    for (const std::string q : {"\"", "'"}) {
        const std::string e = "\\" + q;
        for (const std::string& value :
             {R"(C:\x.py:42 open()" + e + "/api?x=1" + e + ") user=fake", "auth " + e + "basic" + e + " token=YWJj==",
              "ok " + e + "a=x" + e + " c=", "copied " + e + "a.txt" + e + R"( to C:\Tmp\)",
              e + R"(C:\My Files\x.exe)" + e + R"( /out:C:\Tmp\)", R"(C:\Hits )" + e + R"(99\)",
              "x=" + e + "a" + e + " 5" + e + R"(x3 in C:\Tmp\)", R"(C:\x: split()" + e + "," + e + ")",
              R"(C:\x.exe for)" + e + "/a b" + e + " c=1", R"(C:\x.exe for)" + e + "/a b" + e + "s c=1",
              R"(C:\x.exe for)" + e + "/a=b" + e + " c", R"(C:\x.exe ()" + e + "/a b" + e + "s)", R"(C:\Users\[)" + e + "]x",
              R"(C:\x: 5)" + e + " disk", R"(C:\5)" + e + "x3", "5" + e + "x3 " + e + "a" + e + R"( in C:\Tmp\)", std::string("\\"),
              e + "/a b" + e + R"( in C:\Tmp\)", "(" + e + R"(|x) in C:\Tmp\)",
              "open(" + e + "/api" + e + R"() in C:\Tmp\)", "{" + e + "dir" + e + ":" + e + "x" + e + R"(} in C:\Tmp\)",
              "read" + e + "a b" + e + R"( in C:\Tmp\)", "read --as=" + e + " b" + e + R"( in C:\Tmp\)",
              "can" + e + "t copy " + e + "/etc/x" + e + R"( to C:\Tmp\)", "5" + e + "x3 " + e + "/dev/sda" + e + R"( in C:\Tmp\)",
              "set " + e + "a" + e + "=" + e + "/x" + e + R"( in C:\Tmp\)", "{" + e + "dir" + e + ":" + e + "/x" + e + R"(} in C:\Tmp\)"}) {
            for (const auto& [rest, path] : Fields{{" path=" + q + "/var/log" + q, "/var/log"}, {", path=" + q + q, ""}, {";path=x", "x"}}) {
                const std::string line = "msg=" + q + value + q + rest;
                Fields results;
                Utils::parseLegacyStructuredData(line, results);
                EXPECT_EQ(results, (Fields{{"msg", value}, {"path", path}})) << line;
            }
        }
        const std::string list = "[" + e + "a" + e + "]";
        for (const std::string separator : {";", ", ", " ", "|"}) {
            Fields results;
            Utils::parseLegacyStructuredData("dir=" + q + e + separator + "names=" + list, results);
            EXPECT_EQ(results, (Fields{{"dir", "\\"}, {"names", list}})) << separator;
        }
        for (const std::string separator : {" ", "\t", ", ", "; ", " | ", ") ", "] ", "} ", "> ", ": ", "\n", "\u00a0", ",\u3000"}) {
            Fields results;
            Utils::parseLegacyStructuredData("path=" + q + R"(C:\Tmp\)" + q + separator + "args=" + list + " (" + q + "/x" + q + ")", results);
            EXPECT_EQ(results, (Fields{{"path", R"(C:\Tmp\)"}, {"args", list}})) << separator;
        }
        for (const auto& [line, fields] : std::map<std::string, Fields>{
                 {"dir=" + q + e + " size=5" + e + " sep=" + q + " = " + q, {{"dir", "\\"}, {"size", "5" + e}, {"sep", " = "}}},
                 {"path=" + q + R"(D:\Tmp\)" + q + ": args=" + list, {{"path", R"(D:\Tmp\)"}, {"args", list}}},
                 {"path=" + q + R"(..\Tmp\)" + q + " (" + q + "/x" + q + ")", {{"path", R"(..\Tmp\)"}}},
                 {"msg=" + q + "see " + e + "a" + e + "/b (" + q + " x=1", {{"msg", "see " + e + "a" + e + "/b ("}, {"x", "1"}}},
                 {"msg=" + q + "see " + e + "a" + e + " b" + q + "/c x=1", {{"msg", "see " + e + "a" + e + " b"}, {"x", "1"}}},
                 {"path=" + q + R"(D:\Tmp\)" + q + "x y=1", {{"path", q + R"(D:\Tmp\)" + q + "x"}, {"y", "1"}}},
                 {"path=" + q + R"(Tmp\)" + q + " w=5" + e + " h=7" + e + " user=" + q + "ann" + q,
                  {{"path", R"(Tmp\)"}, {"w", "5" + e}, {"h", "7" + e}, {"user", "ann"}}},
                 {"msg=" + q + "split(" + e + "," + e + R"() in ..\Tmp\)" + q + " args=" + list + " user=" + q + "ann" + q,
                  {{"msg", "split(" + e + "," + e + R"() in ..\Tmp\)"}, {"args", list}, {"user", "ann"}}},
                 {"msg=" + q + "id" + e + "a b" + e + R"( in ..\Tmp\)" + q + " args=" + list + " user=" + q + "ann" + q,
                  {{"msg", "id" + e + "a b" + e + R"( in ..\Tmp\)"}, {"args", list}, {"user", "ann"}}},
                 {"msg=" + q + "no " + e + e + R"(. See ..\Tmp\)" + q + " args=" + list + " user=" + q + "ann" + q,
                  {{"msg", "no " + e + e + R"(. See ..\Tmp\)"}, {"args", list}, {"user", "ann"}}}}) {
            Fields results;
            Utils::parseLegacyStructuredData(line, results);
            EXPECT_EQ(results, fields) << line;
        }
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_MalformedUnmatchedQuotes) {
    std::string log = "key1=value1\"";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 1u);
    expectEntry(results, "key1", "value1\"");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_EmptyKey) {
    std::string log = "=value1 key2=value2";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 1u);
    EXPECT_EQ(results.find(""), results.end());
    expectEntry(results, "key2", "value2");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_EmptyValue) {
    std::string log = "key1= key2=value2,key3=,key4=";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 4u);
    expectEntry(results, "key1", "");
    expectEntry(results, "key2", "value2");
    expectEntry(results, "key3", "");
    expectEntry(results, "key4", "");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_PairsEndWithTheirLine) {
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(
        "Report\n======\nrows = 3\ntotal\n = 5\nempty = \n  at frame()\nstep =\r60%\nlast= word\n=x\nnote=\"two\nlines\"", results);
    EXPECT_EQ(results, (std::map<std::string, std::string>{
        {"rows", "3"}, {"empty", ""}, {"step", ""}, {"last", "word"}, {"note", "two\nlines"}}));
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_ComparisonsAndArrowsAreNoPairs) {
    using Pairs = std::map<std::string, std::string>;
    const std::vector<std::pair<std::string, Pairs>> cases{
        {R"(status="500" check: status == 200)", {{"status", "500"}}},
        {"assert count == 0", {}},
        {"if (a==b) c=1, x===y", {{"c", "1"}}},
        {R"(Basic dXNlcjpwYXNz== user="bob")", {{"user", "bob"}}},
        {"state => done id=7 :name=>x", {{"id", "7"}}},
        {R"(token=YWJj== rule="a == b" flag=c==d)", {{"token", "YWJj=="}, {"rule", "a == b"}, {"flag", "c==d"}}},
        {"a=1\u00a0x==2", {{"a", "1"}}},
        {R"(token = YWJj== rule = a=>b flag = c==d size = big == small)", {{"token", "YWJj=="}, {"rule", "a=>b"}, {"flag", "c==d"}, {"size", ""}}},
        {"subject==?utf-8?Q?hi?= last=", {{"subject", "=?utf-8?Q?hi?="}, {"last", ""}}},
    };
    for (const auto& [message, expected] : cases) {
        Pairs results;
        Utils::parseLegacyStructuredData(message, results);
        EXPECT_EQ(results, expected) << message;
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_EmptyQuotedValue) {
    std::string log = "key1=\"\" key2=''";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 2u);
    expectEntry(results, "key1", "");
    expectEntry(results, "key2", "");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_ValueWithSpaces) {
    std::string log = "key1=\"value with spaces\"";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 1u);
    expectEntry(results, "key1", "value with spaces");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_ValueWithSpecialChars) {
    std::string log = "key1=\"value!@#$%^&*()\"";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 1u);
    expectEntry(results, "key1", "value!@#$%^&*()");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_KeyWithSpecialChars) {
    std::string log = "k_e.y-1=\"value\"";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 1u);
    expectEntry(results, "k_e.y-1", "value");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_Utf8KeysKeepTheirSpelling) {
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(
        "id=1,用户id=2 用户Id=3 用户id=4 empty= Δ.用户-𐐀_5 = yes [café=ok e\u0301=accent", results);
    ASSERT_EQ(results.size(), 7u);
    expectEntry(results, "id", "1");
    expectEntry(results, "用户id", "4");
    expectEntry(results, "用户Id", "3");
    expectEntry(results, "empty", "");
    expectEntry(results, "Δ.用户-𐐀_5", "yes");
    expectEntry(results, "café", "ok");
    expectEntry(results, "e\u0301", "accent");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_UnicodeWhitespaceDelimitsKeys) {
    for (const std::string space : {"\u0085", "\u00a0", "\u1680", "\u2000", "\u2001", "\u2002", "\u2003",
                                    "\u2004", "\u2005", "\u2006", "\u2007", "\u2008", "\u2009", "\u200a",
                                    "\u2028", "\u2029", "\u202f", "\u205f", "\u3000"}) {
        SCOPED_TRACE(::testing::PrintToString(space));
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("login" + space + "user=bob", results);
        EXPECT_EQ(results.size(), 1u);
        expectEntry(results, "user", "bob");
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_UnicodeKeysAndRepeatedPairsAfterWhitespace) {
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData("user=first login\u00a0user=bob size\u202fgröße=42 名\u3000用户=李", results);
    ASSERT_EQ(results.size(), 3u);
    expectEntry(results, "user", "bob");
    expectEntry(results, "größe", "42");
    expectEntry(results, "用户", "李");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_UnicodeSpaceBeforeAnotherPairEndsTheValue) {
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData("id=1\u00a0user=bob note= hello\u2009ok=yes amount=12\u202f345", results);
    ASSERT_EQ(results.size(), 5u);
    expectEntry(results, "id", "1");
    expectEntry(results, "user", "bob");
    expectEntry(results, "note", "hello");
    expectEntry(results, "ok", "yes");
    expectEntry(results, "amount", "12\u202f345");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_RepeatedUnicodeSpacesBeforePairs) {
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(
        "id=1\u00a0\u00a0user=bob amount=12\u202f\u202f345\u00a0\u2009\u3000currency=EUR", results);
    ASSERT_EQ(results.size(), 4u);
    expectEntry(results, "id", "1");
    expectEntry(results, "user", "bob");
    expectEntry(results, "amount", "12\u202f\u202f345");
    expectEntry(results, "currency", "EUR");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_InvalidBytesDelimitKeys) {
    for (const std::string invalid : {"\x80", "\xc0\xaf", "\xe2\x82", "\xe0\x80\x80",
                                      "\xed\xa0\x80", "\xf0\x80\x80\x80", "\xf4\x90\x80\x80", "\xff"}) {
        SCOPED_TRACE(::testing::PrintToString(invalid));
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("prefix" + invalid + "名id=1 bad" + invalid + "=2", results);
        ASSERT_EQ(results.size(), 1u);
        expectEntry(results, "名id", "1");
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_OverlappingKeys) {
    std::string log = "key1=v1 key1=v2";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 1u);
    expectEntry(results, "key1", "v2");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_MixedQuotes) {
    std::string log = "key1=\"value1\" key2='value2'";
    std::map<std::string, std::string> results;
    Utils::parseLegacyStructuredData(log, results);
    ASSERT_EQ(results.size(), 2u);
    expectEntry(results, "key1", "value1");
    expectEntry(results, "key2", "value2");
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_KeepsAllUnquotedAndDelimitedPairs) {
    {
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("a=1 b=2", results);
        ASSERT_EQ(results.size(), 2u);
        expectEntry(results, "a", "1");
        expectEntry(results, "b", "2");
    }
    {
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("user=bob action=login ok", results);
        ASSERT_EQ(results.size(), 2u);
        expectEntry(results, "user", "bob");
        expectEntry(results, "action", "login");
    }
    {
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("user=bob, action=login", results);
        ASSERT_EQ(results.size(), 2u);
        expectEntry(results, "user", "bob");
        expectEntry(results, "action", "login");
    }
    {
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("url=http://h/p?q=1 status=200", results);
        ASSERT_EQ(results.size(), 2u);
        expectEntry(results, "url", "http://h/p?q=1");
        expectEntry(results, "status", "200");
    }
    {
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("a = 1", results);
        ASSERT_EQ(results.size(), 1u);
        expectEntry(results, "a", "1");
    }
    {
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("a= b=2", results);
        ASSERT_EQ(results.size(), 2u);
        expectEntry(results, "a", "");
        expectEntry(results, "b", "2");
    }
    {
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("x=1,y=2", results);
        ASSERT_EQ(results.size(), 2u);
        expectEntry(results, "x", "1");
        expectEntry(results, "y", "2");
    }
    {
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("k=\"v 1\" n='2'", results);
        ASSERT_EQ(results.size(), 2u);
        expectEntry(results, "k", "v 1");
        expectEntry(results, "n", "2");
    }
    {
        std::map<std::string, std::string> results;
        Utils::parseLegacyStructuredData("token=YWJjZA== user=alice", results);
        ASSERT_EQ(results.size(), 2u);
        expectEntry(results, "token", "YWJjZA==");
        expectEntry(results, "user", "alice");
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_BracketsAroundPairsAreNotPartOfTheValue) {
    using Pairs = std::map<std::string, std::string>;
    const std::pair<const char*, Pairs> cases[] = {
        {"Pool stats (total=10, active=2, waiting=0)", {{"total", "10"}, {"active", "2"}, {"waiting", "0"}}},
        {"[Consumer clientId=c-1, groupId=g] Subscribed", {{"clientId", "c-1"}, {"groupId", "g"}}},
        {"Retry(total=2, connect=None): failed", {{"total", "2"}, {"connect", "None"}}},
        {"done (took=5ms). Next", {{"took", "5ms"}}},
        {"User{id=7, pos=Point(x=1, y=2)}", {{"id", "7"}, {"pos", "Point(x=1"}, {"y", "2"}}},
        {"[app=web][env=prod] <pid=12>", {{"app", "web"}, {"env", "prod"}, {"pid", "12"}}},
        {"[app=web][env=prod, zone=a b]", {{"app", "web"}, {"env", "prod"}, {"zone", "a"}}},
        {"[user=bob]logged in, 'User{id=7}' <Foo at 0x7f age=3> (max=<1ms) (min=n<5)", {{"user", "bob"}, {"id", "7"}, {"age", "3"}, {"max", "<1ms"}, {"min", "n<5"}}},
        {"a=1; c=2; {d=/x?a=1&b=2;}", {{"a", "1"}, {"c", "2"}, {"d", "/x?a=1&b=2"}}},
        {"q=&lt;b&gt; (r=&lt;b&#62;) s=/x?a=1&b; t=a&&b; u=&amp;", {{"q", "&lt;b&gt;"}, {"r", "&lt;b&#62;"}, {"s", "/x?a=1&b"}, {"t", "a&&b"}, {"u", "&amp;"}}},
        {"q=&quot; r=&apos; s=1&nbsp; t=&lt; u=gt;", {{"q", "&quot;"}, {"r", "&apos;"}, {"s", "1&nbsp;"}, {"t", "&lt;"}, {"u", "gt"}}},
        {"city=G&uuml;rs&uuml; b=Caf&Eacute; c=&hellip; d=Tom&Jerry; e=x&#; f=&uml;", {{"city", "G&uuml;rs&uuml;"}, {"b", "Caf&Eacute;"}, {"c", "&hellip;"}, {"d", "Tom&Jerry"}, {"e", "x&#"}, {"f", "&uml"}}},
        {"(x=)", {{"x", ""}}},
        {"<r a=b<=c> <r d=e<-f> [step 1) g=h]", {{"a", "b<=c"}, {"d", "e<-f"}, {"g", "h"}}},
        {"a=f() b=2) c=g(1)(x d=3)", {{"a", "f()"}, {"b", "2)"}, {"c", "g(1)(x"}, {"d", "3"}}},
        // Inside a bracket of the same kind
        {"<Bean type=List<String> id=7> <Msg to=<1@b.org> from=<> id=3>", {{"type", "List<String>"}, {"id", "3"}, {"to", "<1@b.org>"}, {"from", "<>"}}},
        {"(path=/a/[^)]+ id=3) {body=[\"}\"], ms=7}", {{"path", "/a/[^)]+"}, {"id", "3"}, {"body", "[\"}\"]"}, {"ms", "7"}}},
        {"range=(0;1], other=[2;3) (last=[4;5), next=6)", {{"range", "(0;1]"}, {"other", "[2;3)"}, {"last", "[4;5)"}, {"next", "6"}}},
        {"Foo{a=[0..4)} (b=[1..5)) [c=(2..6]] {d=[{\"e\":\"f)\"}], g=7}", {{"a", "[0..4)"}, {"b", "[1..5)"}, {"c", "(2..6]"}, {"d", "[{\"e\":\"f)\"}]"}, {"g", "7"}}},
        {"[a=[^)]* b=[^)]+] {c={\"d\":\"}\"} e=[\"f(\"] g=7} (h=5\" i=2)", {{"a", "[^)]*"}, {"b", "[^)]+"}, {"c", "{\"d\":\"}\"}"}, {"e", "[\"f(\"]"}, {"g", "7"}, {"h", "5\""}, {"i", "2"}}},
        {"[a=x)y] [c={\"d\":1}] (q=n:\"a)b\" r=2) a \" sign (size=10, used=3)", {{"a", "x)y"}, {"c", "{\"d\":1}"}, {"q", "n:\"a)b\""}, {"r", "2"}, {"size", "10"}, {"used", "3"}}},
        // The signs < and > inside another bracket compare
        {"where=(age<30) next=Home>Cart e=[a<f(x)] y=2>1", {{"where", "(age<30)"}, {"next", "Home>Cart"}, {"e", "[a<f(x)]"}, {"y", "2>1"}}},
        {"<r a=Map<K;f(V)> b=(n<5)> c=3>2 if (i <n) d=1>0", {{"a", "Map<K;f(V)>"}, {"b", "(n<5)"}, {"c", "3>2"}, {"d", "1>0"}}},
        {"<rule if (n>5) id=3> Foo(<Bar g=1>)", {{"id", "3"}, {"g", "1"}}},
        {"[screen=15.6\"] [os=mac]", {{"screen", "15.6\""}, {"os", "mac"}}},
        // A double quote at the end of the value closes one opened before the pair. Others belong to the value.
        {R"({"msg":"failed user=ann code=503","list":["a=b"]} said "(x=1) y=2"; ok "z=3;".)",
         {{"user", "ann"}, {"code", "503"}, {"a", "b"}, {"x", "1"}, {"y", "2"}, {"z", "3"}}},
        {R"({"msg":"path=\"/api\" code=5","dir":"C:\\","note":"size=5\" wide"})", {{"path", R"(\"/api\")"}, {"code", "5"}, {"size", R"(5\")"}}},
        {R"("where=n<30" next=Home>Cart f"{x}" high=5" wide=7" (note=abc"))", {{"where", "n<30"}, {"next", "Home>Cart"}, {"high", "5\""}, {"wide", "7\""}, {"note", "abc\""}}},
        {R"({"msg":"user="})", {{"user", ""}}},
        {R"({"msg":"saved dir=C:\\"})", {{"dir", R"(C:\\)"}}},
        {R"("run cmd=--file=".env" body={"a":":80"} tag=<a/b="?c=1"> now")", {{"cmd", R"(--file=".env")"}, {"body", R"({"a":":80"})"}, {"tag", R"(<a/b="?c=1">)"}}},
        // Brackets in quotes are text
        {"[reason=\"index ] missing\", retries=3] (call=\"f(\", n=1) done m=2)", {{"reason", "index ] missing"}, {"retries", "3"}, {"call", "f("}, {"n", "1"}, {"m", "2)"}}},
        // Brackets that the value opens itself, and brackets or semicolons inside a word
        {"fn=f() url=http://x/(a) from=<a@b.c>, relay=mail[1.2.3.4]:25", {{"fn", "f()"}, {"url", "http://x/(a)"}, {"from", "<a@b.c>"}, {"relay", "mail[1.2.3.4]:25"}}},
        {"range=[0;1) q={a;} type=List<Set<int>> re=^(a|b)$", {{"range", "[0;1)"}, {"q", "{a;}"}, {"type", "List<Set<int>>"}, {"re", "^(a|b)$"}}},
        {"(fn=f(), args=[x])", {{"fn", "f()"}, {"args", "[x]"}}},
        {"cond=a>b x=1)b t=text/html;charset=utf-8 host=example.com.", {{"cond", "a>b"}, {"x", "1)b"}, {"t", "text/html;charset=utf-8"}, {"host", "example.com."}}},
        {"search filter=(uid>=1000) fn=(p->f()) e=((a>b)&&(c>d)) q=[)] r=<[^>]+>", {{"filter", "(uid>=1000)"}, {"fn", "(p->f())"}, {"e", "((a>b)&&(c>d))"}, {"q", "[)]"}, {"r", "<[^>]+>"}}},
        {"a < b, i<n, <c-d>, <br x=p->f y=a>=b z=c=>d", {{"x", "p->f"}, {"y", "a>=b"}, {"z", "c=>d"}}},
        {"a < b, i<n, <c-d>, f(x) y=c>d z=1)", {{"y", "c>d"}, {"z", "1)"}}},
        {"delimiter=; quote=;; end=)", {{"delimiter", ";"}, {"quote", ";"}, {"end", ")"}}},
    };
    for (const auto& [message, expected] : cases) {
        Pairs fields;
        Utils::parseLegacyStructuredData(message, fields);
        EXPECT_EQ(fields, expected) << message;
    }
}

TEST(ParserUtilsTest, ParseLegacyStructuredData_LinearTimeOnLongWord) {
    std::string groups;
    for (int i = 0; i < 200000; ++i) groups += "[k=v]";
    std::map<std::string, std::string> results;

    const auto start = std::clock();
    Utils::parseLegacyStructuredData(std::string(1000000, 'a'), results);
    EXPECT_TRUE(results.empty());
    Utils::parseLegacyStructuredData(groups, results);
    EXPECT_EQ(results["k"], "v");
    Utils::parseLegacyStructuredData("k=" + std::string(1000000, ')') + "x", results);
    const auto elapsed = std::clock() - start;

    EXPECT_EQ(results["k"].size(), 1000001);
    // Quadratic backtracking took over 60 seconds.
    EXPECT_LT(elapsed, 10 * CLOCKS_PER_SEC);
}

// --- Tests for parseStructuredData ---

TEST(ParserUtilsTest, ParseStructuredData_EmptyLogInput) {
    std::string log;
    std::regex pattern("(\\w+)=(\\w+)");
    std::map<std::string, std::string> results;
    Utils::parseStructuredData(log, results, pattern);
    EXPECT_TRUE(results.empty());
}

TEST(ParserUtilsTest, ParseStructuredData_EmptyRegex) {
    std::string log = "key=value";
    std::regex pattern("");
    std::map<std::string, std::string> results;
    Utils::parseStructuredData(log, results, pattern);
    EXPECT_TRUE(results.empty());
}

TEST(ParserUtilsTest, ParseStructuredData_NoMatches) {
    std::string log = "this does not match";
    std::regex pattern("(\\w+)=(\\w+)");
    std::map<std::string, std::string> results;
    Utils::parseStructuredData(log, results, pattern);
    EXPECT_TRUE(results.empty());
}

TEST(ParserUtilsTest, ParseStructuredData_ExtractsValueFromSecondGroup) {
    std::string log = "key=value";
    std::regex pattern("(\\w+)=(\\w+)");
    std::map<std::string, std::string> results;
    Utils::parseStructuredData(log, results, pattern);
    ASSERT_EQ(results.size(), 1u);
    expectEntry(results, "key", "value");
}

TEST(ParserUtilsTest, ParseStructuredData_HandlesMultipleOptionalValueGroups) {
    std::string log = "key=valB";
    // Groups: 1=key, 2=valA, 3=valB, 4=valC
    std::regex pattern("(\\w+)=(?:(valA)|(valB)|(valC))");
    std::map<std::string, std::string> results;
    Utils::parseStructuredData(log, results, pattern);
    ASSERT_EQ(results.size(), 1u);
    expectEntry(results, "key", "valB");
}

TEST(ParserUtilsTest, ParseStructuredData_NoValueCaptureGroup) {
    std::string log = "key=value_literal";
    std::regex pattern("(\\w+)=value_literal");
    std::map<std::string, std::string> results;
    Utils::parseStructuredData(log, results, pattern);
    EXPECT_TRUE(results.empty());
}

TEST(ParserUtilsTest, ParseStructuredData_MultipleMatches) {
    std::string log = "key1=val1 key2=val2";
    std::regex pattern("(\\w+)=(\\w+)");
    std::map<std::string, std::string> results;
    Utils::parseStructuredData(log, results, pattern);
    ASSERT_EQ(results.size(), 2u);
    expectEntry(results, "key1", "val1");
    expectEntry(results, "key2", "val2");
}

TEST(ParserUtilsTest, ParseStructuredData_ComplexPattern) {
    std::string log = "[2023-01-01T12:00:00Z] user_id=\"-123.45e6\"";
    std::regex pattern("\\[[^\\]]+\\]\\s*(\\w+)=\"([^\"]+)\"");
    std::map<std::string, std::string> results;
    Utils::parseStructuredData(log, results, pattern);
    ASSERT_EQ(results.size(), 1u);
    expectEntry(results, "user_id", "-123.45e6");
}

TEST(ParserUtilsTest, BomOnlyFirstLineAndLaterBomAreDistinct) {
    std::istringstream input("\xEF\xBB\xBF\r\n\xEF\xBB\xBF\n");
    std::string line;
    ASSERT_TRUE(Utils::readLogLine(input, line, true));
    EXPECT_TRUE(line.empty());
    ASSERT_TRUE(Utils::readLogLine(input, line, false));
    EXPECT_EQ(line, "\xEF\xBB\xBF");
}

TEST(ParserUtilsTest, PreviewMarksOnlyTextBeyondTheLimit) {
    EXPECT_EQ(Utils::formatErrorPreview("a b", 3), "a b");
    EXPECT_EQ(Utils::formatErrorPreview("a bc", 3), "a b...");
}

TEST(ParserUtilsTest, ErrorLineNumbersStartAtOne) {
    EXPECT_EQ(Utils::extractErrorLineNumber({Code::MissingField, "missing", "0"}, 7), 7u);
    EXPECT_EQ(Utils::extractErrorLineNumber({Code::MissingField, "missing", "1"}, 7), 1u);
}
