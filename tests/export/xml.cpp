// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "export/core.h"

#include <cstdint>
#include <spanstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool isValidXml10Char(uint32_t cp) {
    return cp == 0x09 || cp == 0x0A || cp == 0x0D ||
           (cp >= 0x20 && cp <= 0xD7FF) ||
           (cp >= 0xE000 && cp <= 0xFFFD) ||
           (cp >= 0x10000 && cp <= 0x10FFFF);
}

bool isValidNcName(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    const auto isAsciiAlpha = [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    };
    const auto isAsciiDigit = [](unsigned char c) {
        return c >= '0' && c <= '9';
    };
    const auto first = static_cast<unsigned char>(name.front());
    if (!isAsciiAlpha(first) && first != '_') {
        return false;
    }
    for (char ch : name) {
        const auto uc = static_cast<unsigned char>(ch);
        if (!isAsciiAlpha(uc) && !isAsciiDigit(uc) && uc != '_' && uc != '-' && uc != '.') {
            return false;
        }
    }
    return true;
}

// Walks XML output, rejecting invalid UTF-8, forbidden XML 1.0 characters,
// invalid element names (including colons), unescaped entities, and unbalanced tags.
testing::AssertionResult checkWellFormedXml(std::string_view xml) {
    // 1. Validate UTF-8 and XML 1.0 character set.
    const size_t n = xml.size();
    for (size_t i = 0; i < n;) {
        const auto b0 = static_cast<unsigned char>(xml[i]);
        uint32_t cp = 0;
        size_t len = 0;
        if (b0 < 0x80) {
            cp = b0;
            len = 1;
        } else if ((b0 & 0xE0) == 0xC0) {
            len = 2;
            if (i + 1 >= n || (static_cast<unsigned char>(xml[i + 1]) & 0xC0) != 0x80) {
                return testing::AssertionFailure() << "Invalid 2-byte UTF-8 at offset " << i;
            }
            cp = ((b0 & 0x1F) << 6) | (static_cast<unsigned char>(xml[i + 1]) & 0x3F);
            if (cp < 0x80) {
                return testing::AssertionFailure() << "Overlong 2-byte UTF-8 at offset " << i;
            }
        } else if ((b0 & 0xF0) == 0xE0) {
            len = 3;
            if (i + 2 >= n ||
                (static_cast<unsigned char>(xml[i + 1]) & 0xC0) != 0x80 ||
                (static_cast<unsigned char>(xml[i + 2]) & 0xC0) != 0x80) {
                return testing::AssertionFailure() << "Invalid 3-byte UTF-8 at offset " << i;
            }
            cp = ((b0 & 0x0F) << 12) |
                 ((static_cast<unsigned char>(xml[i + 1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(xml[i + 2]) & 0x3F);
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) {
                return testing::AssertionFailure() << "Invalid 3-byte code point at offset " << i;
            }
        } else if ((b0 & 0xF8) == 0xF0) {
            len = 4;
            if (i + 3 >= n ||
                (static_cast<unsigned char>(xml[i + 1]) & 0xC0) != 0x80 ||
                (static_cast<unsigned char>(xml[i + 2]) & 0xC0) != 0x80 ||
                (static_cast<unsigned char>(xml[i + 3]) & 0xC0) != 0x80) {
                return testing::AssertionFailure() << "Invalid 4-byte UTF-8 at offset " << i;
            }
            cp = ((b0 & 0x07) << 18) |
                 ((static_cast<unsigned char>(xml[i + 1]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(xml[i + 2]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(xml[i + 3]) & 0x3F);
            if (cp < 0x10000 || cp > 0x10FFFF) {
                return testing::AssertionFailure() << "Invalid 4-byte code point at offset " << i;
            }
        } else {
            return testing::AssertionFailure() << "Invalid UTF-8 lead byte at offset " << i;
        }

        if (!isValidXml10Char(cp)) {
            return testing::AssertionFailure() << "Forbidden XML 1.0 code point U+" << std::hex << cp << " at offset " << std::dec << i;
        }
        i += len;
    }

    // 2. Walk markup and verify balanced tags, valid names, and escaped character data.
    size_t pos = 0;
    if (xml.substr(0, 5) == "<?xml") {
        const size_t declEnd = xml.find("?>", 5);
        if (declEnd == std::string_view::npos) {
            return testing::AssertionFailure() << "Unterminated XML declaration";
        }
        pos = declEnd + 2;
    }

    std::vector<std::string> openTags;
    int rootCount = 0;

    while (pos < n) {
        if (xml[pos] == '<') {
            if (pos + 1 >= n) {
                return testing::AssertionFailure() << "Truncated tag at end of document";
            }
            if (xml.substr(pos, 9) == "<![CDATA[") {
                const size_t cdataEnd = xml.find("]]>", pos + 9);
                if (cdataEnd == std::string_view::npos) {
                    return testing::AssertionFailure() << "Unterminated CDATA section";
                }
                pos = cdataEnd + 3;
                continue;
            }
            const size_t close = xml.find('>', pos + 1);
            if (close == std::string_view::npos) {
                return testing::AssertionFailure() << "Unclosed tag starting at offset " << pos;
            }
            const std::string_view inside = xml.substr(pos + 1, close - pos - 1);
            if (inside.empty()) {
                return testing::AssertionFailure() << "Empty tag <> at offset " << pos;
            }
            if (inside.front() == '/') {
                const std::string_view name = inside.substr(1);
                if (!isValidNcName(name)) {
                    return testing::AssertionFailure() << "Invalid closing tag name: " << name;
                }
                if (openTags.empty() || openTags.back() != name) {
                    return testing::AssertionFailure() << "Mismatched closing tag </" << name << ">";
                }
                openTags.pop_back();
            } else if (inside.back() == '/') {
                const std::string_view name = inside.substr(0, inside.size() - 1);
                if (!isValidNcName(name)) {
                    return testing::AssertionFailure() << "Invalid self-closing tag name: " << name;
                }
                if (openTags.empty()) {
                    ++rootCount;
                }
            } else {
                if (!isValidNcName(inside)) {
                    return testing::AssertionFailure() << "Invalid opening tag name: " << inside;
                }
                if (openTags.empty()) {
                    ++rootCount;
                }
                openTags.emplace_back(inside);
            }
            pos = close + 1;
        } else {
            if (xml[pos] == '>') {
                return testing::AssertionFailure() << "Unescaped '>' in text at offset " << pos;
            }
            if (xml[pos] == '&') {
                const size_t semi = xml.find(';', pos + 1);
                if (semi == std::string_view::npos) {
                    return testing::AssertionFailure() << "Unescaped '&' at offset " << pos;
                }
                const std::string_view entity = xml.substr(pos, semi - pos + 1);
                if (entity != "&amp;" && entity != "&lt;" && entity != "&gt;" &&
                    entity != "&quot;" && entity != "&apos;" && entity != "&#13;") {
                    return testing::AssertionFailure() << "Unexpected entity reference: " << entity;
                }
                pos = semi + 1;
                continue;
            }
            if (openTags.empty() && xml[pos] != ' ' && xml[pos] != '\t' && xml[pos] != '\n' && xml[pos] != '\r') {
                return testing::AssertionFailure() << "Character data outside root element at offset " << pos;
            }
            ++pos;
        }
    }

    if (!openTags.empty()) {
        return testing::AssertionFailure() << "Unclosed tag <" << openTags.back() << ">";
    }
    if (rootCount != 1) {
        return testing::AssertionFailure() << "Expected exactly 1 root element, found " << rootCount;
    }
    return testing::AssertionSuccess();
}

LogEntry makePlainEntry(size_t id, LogLevel level, std::string message) {
    LogEntry entry;
    entry.id = id;
    entry.level = level;
    entry.message = std::move(message);
    return entry;
}

std::string exportXml(const std::vector<LogEntry>& entries, const ExportSettings& settings) {
    Exporter exporter;
    std::ostringstream oss;
    exporter.exportLogEntries(oss, entries, settings);
    return oss.str();
}

} // namespace

TEST(ExportXmlTest, CheckerRejectsForbiddenCharactersAndUnbalancedTags) {
    EXPECT_FALSE(checkWellFormedXml("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<log>\x1B</log>\n"));
    EXPECT_FALSE(checkWellFormedXml("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<log>\xEF\xBF\xBE</log>\n"));
    EXPECT_FALSE(checkWellFormedXml("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<log><entry></log>\n"));
    EXPECT_FALSE(checkWellFormedXml("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<log><ns:tag>x</ns:tag></log>\n"));
}

TEST(ExportXmlTest, PlainValidTextWithoutStructuredDataIsUnchanged) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;

    const std::string output = exportXml({makePlainEntry(1, LogLevel::INFO, "Hello world")}, settings);
    const std::string expected =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<log>\n"
        "  <entry>\n"
        "    <ID>1</ID>\n"
        "    <TIMESTAMP></TIMESTAMP>\n"
        "    <LEVEL>INFO</LEVEL>\n"
        "    <MESSAGE>Hello world</MESSAGE>\n"
        "  </entry>\n"
        "</log>\n";

    EXPECT_EQ(output, expected);
    EXPECT_TRUE(checkWellFormedXml(output));
}

TEST(ExportXmlTest, ReplacesForbiddenControlCharsNonCharsAndInvalidUtf8WithReplacementChar) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = {ExportFieldMapping(LogEntryField::MESSAGE)};

    // Mix ANSI ESC (\x1B), NUL (\x00), white space (\t \n, and \r as a reference), U+FFFE, U+FFFF,
    // invalid UTF-8 (\xFF, truncated \xE2\x82, surrogate \xED\xA0\x80, overlong \xC0\xAF), and valid UTF-8 (café, €).
    std::string raw = "\x1B[31merr\x1B[0m";
    raw.push_back('\0');
    raw += "\t\n\r";
    raw += "\x0B\x0C";
    raw += "\xEF\xBF\xBE"; // U+FFFE
    raw += "\xEF\xBF\xBF"; // U+FFFF
    raw += "\xFF";
    raw += "\xE2\x82";     // truncated 3-byte sequence followed by 'A'
    raw += "A";
    raw += "\xED\xA0\x80"; // UTF-8 surrogate U+D800
    raw += "\xC0\xAF";     // a slash in two bytes
    raw += "caf\xC3\xA9 \xE2\x82\xAC";

    const std::string output = exportXml({makePlainEntry(1, LogLevel::ERROR, raw)}, settings);
    const std::string expectedMsg =
        "\xEF\xBF\xBD[31merr\xEF\xBF\xBD[0m"
        "\xEF\xBF\xBD"
        "\t\n&#13;"
        "\xEF\xBF\xBD\xEF\xBF\xBD"
        "\xEF\xBF\xBD"
        "\xEF\xBF\xBD"
        "\xEF\xBF\xBD"
        "\xEF\xBF\xBD"
        "A"
        "\xEF\xBF\xBD\xEF\xBF\xBD"
        "caf\xC3\xA9 \xE2\x82\xAC";
    const std::string expected =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<log>\n"
        "  <entry>\n"
        "    <MESSAGE>" + expectedMsg + "</MESSAGE>\n"
        "  </entry>\n"
        "</log>\n";

    EXPECT_EQ(output, expected);
    EXPECT_TRUE(checkWellFormedXml(output));
}

TEST(ExportXmlTest, NonJsonStructuredDataWithCdataTerminatorIsXmlEscaped) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = {ExportFieldMapping(LogEntryField::STRUCTURED_FIELD)};

    LogEntry entry = makePlainEntry(1, LogLevel::INFO, "msg");
    entry.structuredData = "prefix ]]> <injected/> & \x1B";

    const std::string output = exportXml({entry}, settings);
    const std::string expected =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<log>\n"
        "  <entry>\n"
        "    <STRUCTURED_FIELD>prefix ]]&gt; &lt;injected/&gt; &amp; \xEF\xBF\xBD</STRUCTURED_FIELD>\n"
        "  </entry>\n"
        "</log>\n";

    EXPECT_EQ(output, expected);
    EXPECT_TRUE(checkWellFormedXml(output));
}

TEST(ExportXmlTest, DeepArraysAndObjectsAreEscapedAsText) {
    constexpr std::size_t depth = 200'000;
    auto array = makePlainEntry(2, LogLevel::INFO, "array");
    array.structuredData = std::string(depth, '[') + "0" + std::string(depth, ']');
    auto object = makePlainEntry(3, LogLevel::INFO, "object");
    object.structuredData.emplace();
    std::string escapedObject;
    for (std::size_t i = 0; i < depth; ++i) {
        *object.structuredData += R"({"key":)";
        escapedObject += "{&quot;key&quot;:";
    }
    const auto suffix = "0" + std::string(depth, '}');
    *object.structuredData += suffix;
    escapedObject += suffix;

    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = {{LogEntryField::MESSAGE}, {LogEntryField::STRUCTURED_FIELD}};
    // Bound the output even if deeply nested containers are accidentally expanded.
    std::vector<char> buffer(array.structuredData->size() + escapedObject.size() + 1024);
    std::ospanstream out(buffer);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    Exporter exporter;
    exporter.exportLogEntries(out, {makePlainEntry(1, LogLevel::INFO, "first"), array, object,
                                    makePlainEntry(4, LogLevel::INFO, "last")}, settings);

    const std::string_view xml(out.span().data(), out.span().size());
    const auto first = xml.find("<MESSAGE>first</MESSAGE>");
    const auto arrayText = xml.find("<STRUCTURED_FIELD>" + *array.structuredData + "</STRUCTURED_FIELD>");
    const auto objectText = xml.find("<STRUCTURED_FIELD>" + escapedObject + "</STRUCTURED_FIELD>");
    const auto last = xml.find("<MESSAGE>last</MESSAGE>");
    ASSERT_NE(last, std::string_view::npos);
    EXPECT_LT(first, arrayText);
    EXPECT_LT(arrayText, objectText);
    EXPECT_LT(objectText, last);
    EXPECT_TRUE(checkWellFormedXml(xml));
}

TEST(ExportXmlTest, ExpandsStructuredDataThroughDepth256) {
    LogEntry atLimit;
    atLimit.structuredData = std::string(256, '[') + "7" + std::string(256, ']');
    LogEntry overLimit;
    overLimit.structuredData = std::string(257, '[') + "8" + std::string(257, ']');

    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = {{LogEntryField::STRUCTURED_FIELD}};
    const auto output = exportXml({atLimit, overLimit}, settings);
    EXPECT_NE(output.find("<item>7</item>"), std::string::npos);
    EXPECT_NE(output.find("<STRUCTURED_FIELD>" + *overLimit.structuredData + "</STRUCTURED_FIELD>"),
              std::string::npos);
}

TEST(ExportXmlTest, SanitizesColonsLeadingDigitsAndNonAsciiInFieldNames) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = {
        ExportFieldMapping(std::string("ns:field")),
        ExportFieldMapping(std::string("1digit:key")),
        ExportFieldMapping(std::string("caf\xC3\xA9")),
        ExportFieldMapping(LogEntryField::STRUCTURED_FIELD),
    };

    LogEntry entry = makePlainEntry(1, LogLevel::INFO, "msg");
    entry.customFields = {
        {"ns:field", "v1"},
        {"1digit:key", "v2"},
        {"caf\xC3\xA9", "v3"},
    };
    entry.structuredData = R"({"0num":"a","xml:bad":"b"})";

    const std::string output = exportXml({entry}, settings);
    const std::string expected =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<log>\n"
        "  <entry>\n"
        "    <ns_field>v1</ns_field>\n"
        "    <_1digit_key>v2</_1digit_key>\n"
        "    <caf__>v3</caf__>\n"
        "    <STRUCTURED_FIELD>\n"
        "      <_0num>a</_0num>\n"
        "      <xml_bad>b</xml_bad>\n"
        "    </STRUCTURED_FIELD>\n"
        "  </entry>\n"
        "</log>\n";

    EXPECT_EQ(output, expected);
    EXPECT_TRUE(checkWellFormedXml(output));
}

TEST(ExportXmlTest, JsonObjectAndArrayPrimitivesWriteUnquotedStringsAndDumpedScalars) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = {ExportFieldMapping(LogEntryField::STRUCTURED_FIELD)};

    LogEntry entry = makePlainEntry(1, LogLevel::INFO, "msg");
    entry.structuredData = R"({"active":true,"age":30,"items":["bob",7,false,null],"name":"bob","none":null})";

    const std::string output = exportXml({entry}, settings);
    const std::string expected =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<log>\n"
        "  <entry>\n"
        "    <STRUCTURED_FIELD>\n"
        "      <active>true</active>\n"
        "      <age>30</age>\n"
        "      <items>\n"
        "        <item>bob</item>\n"
        "        <item>7</item>\n"
        "        <item>false</item>\n"
        "        <item>null</item>\n"
        "      </items>\n"
        "      <name>bob</name>\n"
        "      <none>null</none>\n"
        "    </STRUCTURED_FIELD>\n"
        "  </entry>\n"
        "</log>\n";

    EXPECT_EQ(output, expected);
    EXPECT_TRUE(checkWellFormedXml(output));
}

TEST(ExportXmlTest, TopLevelJsonPrimitivesAreEmitted) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = {ExportFieldMapping(LogEntryField::STRUCTURED_FIELD)};

    const std::vector<std::pair<std::string, std::string>> cases = {
        {"42", "42"},
        {"\"bob & <co>\"", "bob &amp; &lt;co&gt;"},
        {"true", "true"},
        {"null", "null"},
        {"1e309", "1e309"}, // Valid JSON, but too large for a number.
        {R"("a\rb")", "a&#13;b"},
    };

    for (const auto& [jsonInput, expectedText] : cases) {
        LogEntry entry = makePlainEntry(1, LogLevel::INFO, "msg");
        entry.structuredData = jsonInput;

        const std::string output = exportXml({entry}, settings);
        const std::string expected =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<log>\n"
            "  <entry>\n"
            "    <STRUCTURED_FIELD>" + expectedText + "</STRUCTURED_FIELD>\n"
            "  </entry>\n"
            "</log>\n";

        EXPECT_EQ(output, expected) << "input=" << jsonInput;
        EXPECT_TRUE(checkWellFormedXml(output)) << "input=" << jsonInput;
    }
}

TEST(ExportXmlTest, KeepsValidNamesAndShortestThreeAndFourByteCharacters) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    auto entry = makePlainEntry(1, LogLevel::INFO, "ok");
    // A tab, U+0800, and U+10000 are all legal XML character data.
    const std::string value = "\t\xE0\xA0\x80\xF0\x90\x80\x80";
    entry.customFields["part-9"] = value;
    const auto xml = exportXml({entry}, settings);
    EXPECT_NE(xml.find("<part-9>" + value + "</part-9>"), std::string::npos) << xml;
}

TEST(ExportXmlTest, SelectedAliasesPreserveCustomValuesAndExpandOnlyStructuredData) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = {{"raw", "payload"}, {LogEntryField::STRUCTURED_FIELD, "payload"},
                               {"custom.payload"}, {"missing", "absent"}};
    auto entry = makePlainEntry(7, LogLevel::INFO, "msg");
    entry.customFields = {{"raw", R"({"n":1})"}, {"custom.payload", "kept"}};
    entry.structuredData = R"({"n":2})";

    const auto output = exportXml({entry}, settings);
    EXPECT_TRUE(checkWellFormedXml(output));
    EXPECT_TRUE(output.contains("<custom.custom.payload>{&quot;n&quot;:1}</custom.custom.payload>"));
    EXPECT_TRUE(output.contains("<payload>\n      <n>2</n>\n    </payload>"));
    EXPECT_TRUE(output.contains("<custom.payload>kept</custom.payload>"));
    EXPECT_TRUE(output.contains("<absent></absent>"));
}

TEST(ExportXmlTest, DefaultFieldsReserveLegalNamesWithinEachEntry) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    LogEntry first, second;
    first.customFields = {{"1", "a"}, {"_1", "b"}, {"_1_2", "c"}};
    second.customFields = {{"1", "d"}, {"_1", "e"}};

    const auto output = exportXml({first, second}, settings);
    EXPECT_TRUE(checkWellFormedXml(output));
    EXPECT_TRUE(output.contains("    <_1_3>a</_1_3>\n    <_1>b</_1>\n    <_1_2>c</_1_2>\n")) << output;
    EXPECT_TRUE(output.contains("    <_1_2>d</_1_2>\n    <_1>e</_1>\n")) << output;
}

TEST(ExportXmlTest, DefaultEmptyKeyGetsAnUnusedTag) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    LogEntry entry;
    entry.customFields = {{"", "a&b"}, {"_", "one"}, {"__2", "two"}};

    const auto output = exportXml({entry}, settings);
    EXPECT_TRUE(checkWellFormedXml(output));
    EXPECT_TRUE(output.contains("<__3>a&amp;b</__3>")) << output;
    EXPECT_TRUE(output.contains("<_>one</_>")) << output;
    EXPECT_TRUE(output.contains("<__2>two</__2>")) << output;

    settings.fieldsToExport = {{""}, {"_"}};
    const auto selected = exportXml({entry}, settings);
    EXPECT_FALSE(selected.contains("a&amp;b"));
    EXPECT_TRUE(selected.contains("<_>one</_>"));
}

TEST(ExportXmlTest, SelectedAliasesSkipReservedSuffixesInColumnOrder) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = {{"x", "a:b"}, {LogEntryField::ID, "a b"}, {"y", "a_b_2"},
                               {LogEntryField::MESSAGE, "a_b"}, {LogEntryField::LEVEL, "a_b"}};
    auto entry = makePlainEntry(7, LogLevel::INFO, "msg");
    entry.customFields = {{"x", "one"}, {"y", "two"}};

    const auto output = exportXml({entry}, settings);
    EXPECT_TRUE(checkWellFormedXml(output));
    EXPECT_TRUE(output.contains("    <a_b_3>one</a_b_3>\n"
                                "    <a_b_4>7</a_b_4>\n"
                                "    <a_b_2>two</a_b_2>\n"
                                "    <a_b>msg</a_b>\n"
                                "    <a_b_5>INFO</a_b_5>\n")) << output;
}

TEST(ExportXmlTest, StructuredObjectsHaveIndependentNamesAndKeepArrayItems) {
    ExportSettings settings;
    settings.format = ExportFormat::XML;
    settings.fieldsToExport = {{LogEntryField::STRUCTURED_FIELD, "data"}};
    LogEntry entry;
    entry.structuredData = R"({"1":"a","_1":"b","_1_2":"c","list":[{"1":"d","_1":"e"},{"1":"f"}],"x y":1,"x:y":2})";

    const auto output = exportXml({entry}, settings);
    EXPECT_TRUE(checkWellFormedXml(output));
    EXPECT_TRUE(output.contains("      <_1_3>a</_1_3>\n      <_1>b</_1>\n      <_1_2>c</_1_2>\n")) << output;
    EXPECT_TRUE(output.contains("        <item>\n          <_1_2>d</_1_2>\n          <_1>e</_1>\n        </item>\n"
                                "        <item>\n          <_1>f</_1>\n        </item>\n")) << output;
    EXPECT_TRUE(output.contains("      <x_y>1</x_y>\n      <x_y_2>2</x_y_2>\n")) << output;
}
