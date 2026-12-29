// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "helper.h"
#include "count_allocations.h"
#include "analyzer/core.h"
#include "core/log/parser.h"
#include "export/core.h"

// =============================================================================================================
// Exporter::exportAsText and formatEntryForText Tests
// =============================================================================================================
TEST(ExporterTextTest, BasicExport) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    auto now = std::chrono::system_clock::now();
    entries.push_back(createLogEntry(1, LogLevel::INFO, "Message 1", now));
    entries.push_back(createLogEntry(2, LogLevel::WARNING, "Message 2"));

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::PLAINTEXT;
    settings.textFormatString = "[{id}] {timestamp} {level}: {message}";
    settings.useAnsiColors = false;

    exporter.exportLogEntries(ss, entries, settings);
    std::string expectedOutput =
        "[1] " + Utils::formatTimestamp(now) + " INFO: Message 1\n"
        "[2]  WARNING: Message 2\n"; // Empty timestamp for second entry
    ASSERT_EQ(ss.str(), expectedOutput);
}

TEST(ExporterTextTest, TimestampFormatsApplyOnlyToTheirOwnPlaceholder) {
    using namespace std::chrono;
    const auto entry = createLogEntry(1, LogLevel::INFO, "{timestamp:%N}", system_clock::time_point{123'456'789ns});
    const auto missing = createLogEntry(2, LogLevel::INFO, "missing");
    ExportSettings settings;
    settings.textFormatString = "{timestamp:%H:%M:%S.%3NZ}|{timestamp:%6NZ}|{timestamp:%S.%NZ}|{timestamp:%YZ}|{message}";
    std::ostringstream out;
    Exporter{}.exportLogEntries(out, {entry, missing}, settings);
    EXPECT_EQ(out.str(), "00:00:00.123Z|123456Z|00.123456789Z|1970Z|{timestamp:%N}\n||||missing\n");
}

TEST(ExporterTextTest, ColorFormatting) {
    Exporter exporter;
    std::vector<LogEntry> entries;
    entries.push_back(createLogEntry(1, LogLevel::FATAL, "Fatal error"));
    entries.push_back(createLogEntry(2, LogLevel::ERROR, "Error occurred"));
    entries.push_back(createLogEntry(3, LogLevel::WARNING, "Warning message"));
    entries.push_back(createLogEntry(4, LogLevel::INFO, "Info event"));
    entries.push_back(createLogEntry(5, LogLevel::DEBUG, "Debug trace"));
    entries.push_back(createLogEntry(6, LogLevel::TRACE, "Trace detail"));
    entries.push_back(createLogEntry(7, LogLevel::UNKNOWN, "Unknown level"));


    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::PLAINTEXT;
    settings.textFormatString = "{level}: {message}";
    settings.useAnsiColors = true;

    exporter.exportLogEntries(ss, entries, settings);
    std::string output = ss.str();

    // Check for RED color on FATAL/CRITICAL/ERROR
    ASSERT_TRUE(output.find(Utils::AnsiColor::RED.data() + std::string("FATAL") + Utils::AnsiColor::RESET.data()) != std::string::npos);
    ASSERT_TRUE(output.find(Utils::AnsiColor::RED.data() + std::string("ERROR") + Utils::AnsiColor::RESET.data()) != std::string::npos);

    std::stringstream criticalSs;
    exporter.exportLogEntry(criticalSs, createLogEntry(8, LogLevel::CRITICAL, "Critical error"), settings);
    EXPECT_EQ(criticalSs.str(),
        std::string(Utils::AnsiColor::RED) + "CRITICAL" + std::string(Utils::AnsiColor::RESET) + ": Critical error\n");
    
    // Check for YELLOW color on WARN
    ASSERT_TRUE(output.find(Utils::AnsiColor::YELLOW.data() + std::string("WARNING") + Utils::AnsiColor::RESET.data()) != std::string::npos);

    // Check for CYAN color on INFO
    ASSERT_TRUE(output.find(Utils::AnsiColor::CYAN.data() + std::string("INFO") + Utils::AnsiColor::RESET.data()) != std::string::npos);

    // Check for GREEN color on DEBUG/TRACE
    ASSERT_TRUE(output.find(Utils::AnsiColor::GREEN.data() + std::string("DEBUG") + Utils::AnsiColor::RESET.data()) != std::string::npos);
    ASSERT_TRUE(output.find(Utils::AnsiColor::GREEN.data() + std::string("TRACE") + Utils::AnsiColor::RESET.data()) != std::string::npos);

    // UNKNOWN should not have color
    ASSERT_TRUE(output.find(std::string("UNKNOWN")) != std::string::npos); // Should not contain AnsiColor codes around UNKNOWN
    ASSERT_FALSE(output.find(Utils::AnsiColor::RED.data() + std::string("UNKNOWN")) != std::string::npos);
    ASSERT_FALSE(output.find(Utils::AnsiColor::YELLOW.data() + std::string("UNKNOWN")) != std::string::npos);
    ASSERT_FALSE(output.find(Utils::AnsiColor::CYAN.data() + std::string("UNKNOWN")) != std::string::npos);
    ASSERT_FALSE(output.find(Utils::AnsiColor::GREEN.data() + std::string("UNKNOWN")) != std::string::npos);
}

TEST(ExporterTextTest, ExtendedPlaceholderSubstitution) {
    Exporter exporter;
    LogEntry entry = createLogEntry(
        42,
        LogLevel::INFO,
        "Ready",
        std::nullopt,
        {},
        "service.log",
        77
    );
    entry.threadId = "thr-1";
    entry.module = "auth";
    entry.host = "node-a";

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::PLAINTEXT;
    settings.textFormatString =
        "{sourceFile}:{lineNumber} [{threadId}] ({module}@{host}) {message}";
    settings.useAnsiColors = false;

    exporter.exportLogEntries(ss, {entry}, settings);
    EXPECT_EQ(
        ss.str(),
        "service.log:77 [thr-1] (auth@node-a) Ready\n"
    );
}

TEST(ExporterTextTest, RawIsLiteralAndIndependentOfCustomFields) {
    LogAnalyzerSettings settings(R"(^prefix (.*)$)");
    settings.addFieldMapping(LogEntryField::MESSAGE, 1);
    settings.exportSettings.textFormatString = "{custom.raw}|{raw}|{raw}|{customFields}";
    const std::string line = "prefix raw=value {level} {raw}  ";
    std::istringstream input(line);
    auto [entries, report] = LogAnalyzer(settings).parseAndReport(input, "app", ParserErrorAction::Throw);
    ASSERT_EQ(report.successfulParses, 1u);
    std::ostringstream out;
    Exporter{}.exportLogEntries(out, entries, settings.exportSettings);
    EXPECT_EQ(out.str(), "value|" + line + "|" + line + "|raw:value\n");
}

TEST(ExporterTextTest, RawPreservesInputOnPartialEntriesFromParseLine) {
    LogAnalyzerSettings settings;
    settings.parserErrorAction = ParserErrorAction::Ignore;
    settings.exportSettings.textFormatString = "{raw}";
    LogAnalyzer analyzer(settings);
    auto entry = analyzer.getCurrentParser()->parseLine("unrecognized line", 1, "app");
    ASSERT_TRUE(entry);
    ASSERT_TRUE(entry->hasParsingErrors());
    std::ostringstream out;
    Exporter{}.exportLogEntry(out, *entry, settings.exportSettings);
    EXPECT_EQ(out.str(), "unrecognized line\n");
}

TEST(ExporterTextTest, OnlyActiveRawTemplatesRetainInput) {
    LogAnalyzerSettings settings(R"(^prefix (.*)$)");
    settings.addFieldMapping(LogEntryField::MESSAGE, 1);
    const auto parse = [&] {
        std::istringstream input("prefix hello");
        return LogAnalyzer(settings).parseAndReport(input, "app", ParserErrorAction::Throw).first;
    };
    settings.exportSettings.textFormatString = "<{raw}>";
    const auto text = settings.exportSettings;
    const auto retained = parse();
    ASSERT_EQ(retained.size(), 1u);
    for (const auto format : {ExportFormat::PLAINTEXT, ExportFormat::JSON, ExportFormat::NDJSON,
                              ExportFormat::CSV, ExportFormat::XML}) {
        SCOPED_TRACE(static_cast<int>(format));
        settings.exportSettings.format = format;
        settings.exportSettings.textFormatString = format == ExportFormat::PLAINTEXT ? "{message}" : "{raw}";
        const auto entries = parse();
        ASSERT_EQ(entries.size(), 1u);
        std::ostringstream out;
        Exporter{}.exportLogEntries(out, entries, text);
        EXPECT_EQ(out.str(), "<>\n");

        std::ostringstream withRaw, withoutRaw;
        Exporter{}.exportLogEntries(withRaw, retained, settings.exportSettings);
        Exporter{}.exportLogEntries(withoutRaw, entries, settings.exportSettings);
        EXPECT_EQ(withRaw.str(), withoutRaw.str());
    }
}

TEST(ExporterTextTest, RawInAFieldListRetainsInput) {
    LogAnalyzerSettings settings(R"(^prefix (.*)$)");
    settings.addFieldMapping(LogEntryField::MESSAGE, 1);
    settings.exportSettings.fieldsToExport = nlohmann::json::parse(R"([{"field":"Raw"},{"field":"custom.raw"}])")
        .get<std::vector<ExportFieldMapping>>();
    const std::pair<ExportFormat, std::string_view> cases[] = {
        {ExportFormat::JSON, R"({"entries":[{"RAW":"prefix raw=1 <\"b\">","custom.raw":"1"}],"summary":{"count":1}})" "\n"},
        {ExportFormat::NDJSON, R"({"RAW":"prefix raw=1 <\"b\">","custom.raw":"1"})" "\n"},
        {ExportFormat::CSV, "RAW,custom.raw\n\"prefix raw=1 <\"\"b\"\">\",1\n"},
        {ExportFormat::XML, "<RAW>prefix raw=1 &lt;&quot;b&quot;&gt;</RAW>"},
    };
    for (const auto& [format, expected] : cases) {
        SCOPED_TRACE(static_cast<int>(format));
        settings.exportSettings.format = format;
        std::istringstream input(R"(prefix raw=1 <"b">)");
        const auto entries = LogAnalyzer(settings).parseAndReport(input, "app", ParserErrorAction::Throw).first;
        std::ostringstream out;
        Exporter{}.exportLogEntries(out, entries, settings.exportSettings);
        if (format == ExportFormat::XML) {
            EXPECT_TRUE(out.str().contains(expected)) << out.str();
        } else {
            EXPECT_EQ(out.str(), expected);
        }
    }
    settings.exportSettings.format = ExportFormat::PLAINTEXT;
    EXPECT_FALSE(settings.exportSettings.usesRawText()); // Text output ignores the field list.
    settings.exportSettings.format.reset();
    EXPECT_FALSE(settings.exportSettings.usesRawText());
}

TEST(ExporterTextTest, CustomFieldsPlaceholder) {
    Exporter exporter;
    LogEntry entry = createLogEntry(
        7,
        LogLevel::INFO,
        "msg",
        std::nullopt,
        {{"k1", "v1"}, {"k2", "v2"}}
    );

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::PLAINTEXT;
    settings.textFormatString = "{customFields}";
    settings.useAnsiColors = false;

    exporter.exportLogEntries(ss, {entry}, settings);
    EXPECT_EQ(ss.str(), "k1:v1;k2:v2\n");
}

// A field value that itself contains a placeholder token must be emitted
// literally — log data must never be re-interpreted as a format placeholder.
TEST(ExporterTextTest, FieldValueContainingPlaceholderIsNotReinterpreted) {
    Exporter exporter;
    LogEntry entry = createLogEntry(1, LogLevel::INFO, "literal {host} and {level}");
    entry.host = "node-z";

    std::stringstream ss;
    ExportSettings settings;
    settings.format = ExportFormat::PLAINTEXT;
    settings.textFormatString = "{message}";
    settings.useAnsiColors = false;

    exporter.exportLogEntries(ss, {entry}, settings);
    // The {host}/{level} inside the message value are not substituted.
    EXPECT_EQ(ss.str(), "literal {host} and {level}\n");
}

TEST(ExporterTextTest, BracesAroundPlaceholdersAreText) {
    const auto entry = createLogEntry(1, LogLevel::INFO, "up", std::chrono::system_clock::time_point{}, {{"a", "1"}});
    ExportSettings settings;
    settings.textFormatString = R"({timestamp: "{timestamp:%YZ}", level: "{level}"} {custom.{custom.a}})";
    std::ostringstream out;
    Exporter{}.exportLogEntry(out, entry, settings);
    EXPECT_EQ(out.str(), "{timestamp: \"1970Z\", level: \"INFO\"} {custom.1}\n");
}

TEST(ExporterTextTest, CustomKeyPlaceholderPresentAndAbsent) {
    Exporter exporter;
    const auto withKey = createLogEntry(1, LogLevel::INFO, "has key", std::nullopt, {{"user", "alice"}});
    const auto withoutKey = createLogEntry(2, LogLevel::INFO, "no key");

    ExportSettings settings;
    settings.format = ExportFormat::PLAINTEXT;
    settings.textFormatString = "[{custom.user}] {message} {unknown}";
    settings.useAnsiColors = false;

    std::stringstream ss;
    exporter.exportLogEntries(ss, {withKey, withoutKey}, settings);
    EXPECT_EQ(ss.str(),
        "[alice] has key {unknown}\n"
        "[] no key {unknown}\n");
}

TEST(ExporterTextTest, RepeatedTokensDoNotExpandBracesInValues) {
    const auto entry = createLogEntry(7, LogLevel::INFO, "{level}", std::nullopt,
                                      {{"a", "{message}"}, {"b", "{id}"}});
    ExportSettings settings;
    settings.useAnsiColors = true;
    settings.textFormatString = "{level} {message}{message} {custom.a}{custom.a} {customFields} {customFields} {{id}}";
    std::ostringstream out;
    Exporter{}.exportLogEntry(out, entry, settings);
    EXPECT_EQ(out.str(), "\033[36mINFO\033[0m {level}{level} {message}{message} a:{message};b:{id} a:{message};b:{id} {7}\n");
}

TEST(ExporterTextTest, IdOnlyDoesNotCopyUnusedMessage) {
    LogEntry entry;
    entry.id = 7;
    entry.message.assign(largeAllocationSize, 'm');
    ExportSettings settings;
    settings.format = ExportFormat::PLAINTEXT;
    settings.textFormatString = "{id}";
    std::ostringstream out;

    const auto before = largeAllocations;
    Exporter{}.exportLogEntry(out, entry, settings);
    EXPECT_EQ(largeAllocations, before);
    EXPECT_EQ(out.str(), "7\n");
}

TEST(ExporterTextTest, EmptyOptionalFields) {
    LogEntry entry;
    entry.level = LogLevel::DEBUG;
    entry.message = "Minimal entry.";
    ExportSettings settings;
    settings.format = ExportFormat::PLAINTEXT;
    settings.textFormatString =
        "{timestamp} [{level}] {message} {id}|{sourceFile}|{lineNumber}|{threadId}|{module}|{host}|{customFields}|";
    std::ostringstream out;

    Exporter{}.exportLogEntry(out, entry, settings);
    EXPECT_EQ(out.str(), " [DEBUG] Minimal entry. |||||||\n");
}

TEST(ExporterTextTest, EmptyAndLiteralFormatStrings) {
    const auto entry = createLogEntry(1, LogLevel::INFO, "This is a test message.");
    ExportSettings settings;
    settings.format = ExportFormat::PLAINTEXT;

    settings.textFormatString = "";
    std::ostringstream emptyOut;
    Exporter{}.exportLogEntry(emptyOut, entry, settings);
    EXPECT_EQ(emptyOut.str(), "\n");

    settings.textFormatString = "Just a plain string.";
    std::ostringstream plainOut;
    Exporter{}.exportLogEntry(plainOut, entry, settings);
    EXPECT_EQ(plainOut.str(), "Just a plain string.\n");
}
