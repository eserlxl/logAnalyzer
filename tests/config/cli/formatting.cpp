// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "cli_helper.h"
#include <pty.h>
#include <unistd.h>
#include "config/cli_helpers.h"
#include "config/common_types.h"
#include "utils/core.h"
#include "utils/string.h"
#include "export/core.h"
#include "filter/types.h" // For SortBy, SortOrder

using namespace filter;

TEST_F(CLIConfigTest, OutputJsonOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--format", "json"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();

    ASSERT_EQ(options.outputFormat, "json");
    ASSERT_EQ(settings.exportSettings.format, ExportFormat::JSON);
}

TEST_F(CLIConfigTest, OutputTextOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--format", "text"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();

    ASSERT_EQ(options.outputFormat, "text");
    ASSERT_EQ(settings.exportSettings.format, ExportFormat::PLAINTEXT);
}

TEST_F(CLIConfigTest, OutputXmlOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--format", "xml"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();

    ASSERT_EQ(options.outputFormat, "xml");
    ASSERT_EQ(settings.exportSettings.format, ExportFormat::XML);
}

TEST_F(CLIConfigTest, NoColorOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--color", "never"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();

    ASSERT_EQ(options.colorOption, CLIConfig::ColorOption::NEVER);
    ASSERT_EQ(settings.exportSettings.useAnsiColors, false);
}

TEST_F(CLIConfigTest, SortByTimestampAsc) {
    auto result = parse({"log_analyzer", "--sort-by", "time", "--order", "asc", "dummy_log_file.log"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::TIMESTAMP);
    ASSERT_TRUE(options.sortOrder.has_value());
    ASSERT_EQ(options.sortOrder.value(), SortOrder::ASCENDING);
    // Verify LogAnalyzerSettings through ExportSettings
    ASSERT_TRUE(settings.exportSettings.sortBy.has_value());
    ASSERT_EQ(settings.exportSettings.sortBy.value(), SortBy::TIMESTAMP);
    ASSERT_TRUE(settings.exportSettings.sortOrder.has_value());
    ASSERT_EQ(settings.exportSettings.sortOrder.value(), SortOrder::ASCENDING);
}

TEST_F(CLIConfigTest, SortAliasesMatchLibraryAndConfiguration) {
    for (const auto& [name, field] : Config::SortByMap) {
        SCOPED_TRACE(name);
        const auto cli = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", name});
        ASSERT_TRUE(cli);
        EXPECT_EQ(cli->second.sortBy, field);
        EXPECT_EQ(Utils::stringToSortBy(name), field);
        const nlohmann::json config = {{"sortBy", " " + name + " "}};
        EXPECT_EQ(config.get<ExportSettings>().sortBy, field);
    }
    for (const auto& [name, order] : Config::SortOrderMap) {
        SCOPED_TRACE(name);
        const auto cli = parse({"log_analyzer", "dummy_log_file.log", "--order", name});
        ASSERT_TRUE(cli);
        EXPECT_EQ(cli->second.sortOrder, order);
        EXPECT_EQ(Utils::stringToSortOrder(name), order);
        const nlohmann::json config = {{"sortOrder", " " + name + " "}};
        EXPECT_EQ(config.get<ExportSettings>().sortOrder, order);
    }
    const nlohmann::json badField = {{"sortBy", "priority"}};
    const nlohmann::json badOrder = {{"sortOrder", "random"}};
    EXPECT_THROW(badField.get<ExportSettings>(), ExportException);
    EXPECT_THROW(badOrder.get<ExportSettings>(), ExportException);
}

TEST_F(CLIConfigTest, SortByCaseInsensitivity) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", "TIME"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::TIMESTAMP);
}

TEST_F(CLIConfigTest, SortByTimestampAlias) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", "timestamp"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::TIMESTAMP);
}

TEST_F(CLIConfigTest, SortByLevel) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", "level"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::LEVEL);
}

TEST_F(CLIConfigTest, SortByMessage) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", "message"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::MESSAGE);
}

TEST_F(CLIConfigTest, SortByMsgAlias) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", "msg"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::MESSAGE);
}

TEST_F(CLIConfigTest, SortBySource) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", "source"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::SOURCE);
}

TEST_F(CLIConfigTest, SortBySourceFileAlias) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", "source_file"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::SOURCE);
}

TEST_F(CLIConfigTest, SortByThreadId) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", "thread_id"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::THREAD_ID);
}

TEST_F(CLIConfigTest, SortByThreadAlias) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", "thread"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::THREAD_ID);
}

TEST_F(CLIConfigTest, SortOrderCaseInsensitivity) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--order", "DESC"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_TRUE(options.sortOrder.has_value());
    ASSERT_EQ(options.sortOrder.value(), SortOrder::DESCENDING);
}

TEST_F(CLIConfigTest, CustomTextOutputFormat) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--text-format", "{level}: {message}"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(options.textOutputFormat, "{level}: {message}");
    ASSERT_EQ(settings.exportSettings.textFormatString, "{level}: {message}");
}

TEST_F(CLIConfigTest, IncludeSummary) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--include-summary"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_TRUE(options.includeSummary);
    ASSERT_TRUE(settings.exportSettings.includeSummary);
}

TEST_F(CLIConfigTest, PrettyPrint) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--pretty"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_TRUE(options.prettyPrint);
    ASSERT_EQ(settings.exportSettings.jsonIndent, 4);
}

TEST_F(CLIConfigTest, ColorOptionAuto) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--color", "auto"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(options.colorOption, CLIConfig::ColorOption::AUTO);
    ASSERT_TRUE(settings.exportSettings.useAnsiColors.has_value());
}

TEST_F(CLIConfigTest, CsvSeparatorAndFields) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--csv-sep", ";", "--csv-fields", "level,message"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(options.csvSeparator, ';');
    ASSERT_EQ(options.csvFields.size(), 2);
    ASSERT_EQ(options.csvFields[0], "level");
    ASSERT_EQ(options.csvFields[1], "message");
    ASSERT_EQ(settings.exportSettings.separator, ';');
}

TEST_F(CLIConfigTest, CsvFieldsWithAliases) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--csv-fields", "timestamp as Time, level as Severity"});
    ASSERT_TRUE(result.has_value());
    const auto& fields = result->second.csvFields;
    ASSERT_EQ(fields.size(), 2);
    ASSERT_EQ(CLIConfigHelpers::parseFieldAlias(fields[0]), (std::pair<std::string, std::string>{"timestamp", "Time"}));
    ASSERT_EQ(CLIConfigHelpers::parseFieldAlias(fields[1]), (std::pair<std::string, std::string>{"level", "Severity"}));
}

TEST_F(CLIConfigTest, CsvFieldsWithAliasFlexibleWhitespaceAndCase) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--csv-fields", "timestamp\tAS   Time"});
    ASSERT_TRUE(result.has_value());
    const auto& fields = result->second.csvFields;
    ASSERT_EQ(fields.size(), 1);
    const auto [field, alias] = CLIConfigHelpers::parseFieldAlias(fields[0]);
    ASSERT_EQ(field, "timestamp");
    ASSERT_EQ(alias, "Time");
}

TEST_F(CLIConfigTest, JsonFields) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--json-fields", "timestamp,level"});
    ASSERT_TRUE(result.has_value());
    auto& options = result.value().second;
    ASSERT_EQ(options.jsonFields.size(), 2);
    ASSERT_EQ(options.jsonFields[0], "timestamp");
    ASSERT_EQ(options.jsonFields[1], "level");
}

TEST_F(CLIConfigTest, OutputFormatCaseInsensitivity) {
    for (const auto& [name, expected] : {std::pair{"TEXT", ExportFormat::PLAINTEXT},
                                         std::pair{"JSON", ExportFormat::JSON},
                                         std::pair{"NdJson", ExportFormat::NDJSON},
                                         std::pair{"Csv", ExportFormat::CSV},
                                         std::pair{"Xml", ExportFormat::XML}}) {
        SCOPED_TRACE(name);
        const auto result = parse({"log_analyzer", "-", "--format", name});
        ASSERT_TRUE(result) << result.error().message;
        const auto& [settings, options] = *result;
        EXPECT_EQ(options.outputFormat, Utils::toLower(name));
        EXPECT_EQ(settings.exportSettings.format, expected);
    }
    // PLAINTEXT is a configuration spelling. Only text is accepted on the command line.
    EXPECT_EQ(Utils::stringToExportFormat("PLAINTEXT"), ExportFormat::PLAINTEXT);
    EXPECT_FALSE(parse({"log_analyzer", "-", "--format", "PLAINTEXT"}));
}

TEST_F(CLIConfigTest, ColorOptionCaseInsensitivity) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--color", "ALWAYS"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(options.colorOption, CLIConfig::ColorOption::ALWAYS);
    ASSERT_EQ(settings.exportSettings.useAnsiColors, true);
}

// --- New Tests based on Audit Report ---

// --- Error Handling for Invalid CLI Options ---

TEST_F(CLIConfigTest, InvalidFormatOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--format", "invalid_format"});
    ASSERT_FALSE(result.has_value());
}

TEST_F(CLIConfigTest, InvalidColorOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--color", "instant"});
    ASSERT_FALSE(result.has_value());
}

TEST_F(CLIConfigTest, InvalidSortByOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--sort-by", "priority"});
    ASSERT_FALSE(result.has_value());
}

TEST_F(CLIConfigTest, InvalidSortOrderOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--order", "random"});
    ASSERT_FALSE(result.has_value());
}

TEST_F(CLIConfigTest, MalformedTextFormat) {
    // Missing closing brace for format string should cause a parsing error.
    // Note: This assumes the CLI parser validates the format string syntax.
    // If it only accepts a raw string, this test would need to be moved to
    // a different testing layer where the format string is processed.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--text-format", "{level: {message"});
    ASSERT_FALSE(result.has_value());
}

TEST_F(CLIConfigTest, MalformedCsvFields) {
    // A trailing comma is currently ignored by the CLI parser's simple delimiter logic,
    // rather than causing a failure. This test verifies that parsing succeeds.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--csv-fields", "level, message,"});
    ASSERT_TRUE(result.has_value());
    const auto& fields = result->second.csvFields;
    ASSERT_EQ(fields.size(), 2);
    ASSERT_EQ(fields[0], "level");
    ASSERT_EQ(CLIConfigHelpers::parseFieldAlias(fields[1]).first, "message");
}

TEST_F(CLIConfigTest, MissingCsvSeparator) {
    // --csv-sep option requires a value
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--csv-sep"});
    ASSERT_FALSE(result.has_value());
}

TEST_F(CLIConfigTest, MissingLogFileArgument) {
    int masterFd = -1;
    int slaveFd = -1;
    ASSERT_EQ(::openpty(&masterFd, &slaveFd, nullptr, nullptr, nullptr), 0);
    const int savedStdin = ::dup(STDIN_FILENO);
    ASSERT_GE(savedStdin, 0);
    ASSERT_GE(::dup2(slaveFd, STDIN_FILENO), 0);

    auto result = parse({"log_analyzer", "--format", "json"});

    ::dup2(savedStdin, STDIN_FILENO);
    ::close(savedStdin);
    ::close(masterFd);
    ::close(slaveFd);

    ASSERT_FALSE(result.has_value());
}

TEST_F(CLIConfigTest, ConflictingFormatOptions) {
    // Test mutual exclusivity if applicable. CLI11 can be configured for this.
    // Assuming --format cannot be specified multiple times with different values.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--format", "json", "--format", "text"});
    ASSERT_FALSE(result.has_value());
}

TEST_F(CLIConfigTest, ConflictingColorOptions) {
    // Test mutual exclusivity for color options.
    // Assuming --color cannot be specified multiple times with different values.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--color", "never", "--color", "always"});
    ASSERT_FALSE(result.has_value());
}

// --- Edge Cases for CSV/JSON Fields ---

TEST_F(CLIConfigTest, EmptyCsvFieldsOptionIsInvalid) {
    // Passing an empty string to --csv-fields is now considered invalid by the parser.
    // The correct way to have no fields is to omit the option.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--csv-fields", ""});
    ASSERT_FALSE(result.has_value());
}

TEST_F(CLIConfigTest, EmptyJsonFieldsOptionIsInvalid) {
    // Passing an empty string to --json-fields is now considered invalid.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--json-fields", ""});
    ASSERT_FALSE(result.has_value());
}

TEST_F(CLIConfigTest, FieldListsRejectIncompleteAliases) {
    for (const std::string option : {"--csv-fields", "--json-fields"}) {
        for (const auto* fields : {"as Alias", " as Alias", "level,AS\tAlias", "level as"}) {
            auto result = parse({"log_analyzer", "dummy_log_file.log", option, fields});
            ASSERT_FALSE(result.has_value()) << option << " " << fields;
            EXPECT_NE(result.error().message.find(option), std::string::npos);
        }
    }
}

// --- Default Option Behavior ---

TEST_F(CLIConfigTest, DefaultOutputFormat) {
    auto result = parse({"log_analyzer", "dummy_log_file.log"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_FALSE(settings.exportSettings.format.has_value());
    ASSERT_EQ(options.outputFormat, "text");
}

TEST_F(CLIConfigTest, DefaultColorOption) {
    auto result = parse({"log_analyzer", "dummy_log_file.log"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(options.colorOption, CLIConfig::ColorOption::AUTO);
    ASSERT_FALSE(settings.exportSettings.useAnsiColors.has_value());
}

TEST_F(CLIConfigTest, DefaultSortOptions) {
    auto result = parse({"log_analyzer", "dummy_log_file.log"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    // Default sort options should not be present (std::nullopt).
    ASSERT_FALSE(options.sortBy.has_value());
    ASSERT_FALSE(options.sortOrder.has_value());
    ASSERT_FALSE(settings.exportSettings.sortBy.has_value());
    ASSERT_FALSE(settings.exportSettings.sortOrder.has_value());
}

TEST_F(CLIConfigTest, OmittedCsvJsonFieldsIsEmpty) {
    auto result = parse({"log_analyzer", "dummy_log_file.log"});
    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->second.csvFields.empty());
    ASSERT_TRUE(result->second.jsonFields.empty());
}

// --- Interaction Between Options ---

TEST_F(CLIConfigTest, JsonFormatWithPrettyPrint) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--format", "json", "--pretty"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(settings.exportSettings.format, ExportFormat::JSON);
    ASSERT_TRUE(options.prettyPrint);
    ASSERT_EQ(settings.exportSettings.jsonIndent, 4);
}

TEST_F(CLIConfigTest, TextFormatWithPrettyPrint) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--format", "text", "--pretty"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(settings.exportSettings.format, ExportFormat::PLAINTEXT);
    ASSERT_TRUE(options.prettyPrint);
    ASSERT_EQ(settings.exportSettings.jsonIndent, 4);
}

TEST_F(CLIConfigTest, TextFormatWithIncludeSummary) {
    // --include-summary should be active with text format.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--format", "text", "--include-summary"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(settings.exportSettings.format, ExportFormat::PLAINTEXT);
    ASSERT_TRUE(options.includeSummary);
    ASSERT_TRUE(settings.exportSettings.includeSummary);
}

TEST_F(CLIConfigTest, MultipleSortByOptions) {
    // Test precedence for multiple --sort-by options. CLI11 typically uses the last one.
    // Assuming 'level' is a valid SortBy enum value.
    auto result = parse({"log_analyzer", "--sort-by", "time", "--sort-by", "level", "dummy_log_file.log"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_TRUE(options.sortBy.has_value());
    ASSERT_EQ(options.sortBy.value(), SortBy::LEVEL); // Last --sort-by option wins
    ASSERT_TRUE(settings.exportSettings.sortBy.has_value());
    ASSERT_EQ(settings.exportSettings.sortBy.value(), SortBy::LEVEL);
}

TEST_F(CLIConfigTest, MultipleSortOrderOptions) {
    // Test precedence for multiple --sort-order options.
    auto result = parse({"log_analyzer", "--order", "asc", "--order", "desc", "dummy_log_file.log"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_TRUE(options.sortOrder.has_value());
    ASSERT_EQ(options.sortOrder.value(), SortOrder::DESCENDING); // Last --order option wins
    ASSERT_TRUE(settings.exportSettings.sortOrder.has_value());
    ASSERT_EQ(settings.exportSettings.sortOrder.value(), SortOrder::DESCENDING);
}

// --- Direct unit tests for CLIConfigHelpers::parseFieldAlias ---

TEST(CliHelpersParseFieldAlias, ParsesExplicitAlias) {
    const auto [field, alias] = CLIConfigHelpers::parseFieldAlias("timestamp as Time");
    EXPECT_EQ(field, "timestamp");
    EXPECT_EQ(alias, "Time");
}

TEST(CliHelpersParseFieldAlias, AsKeywordIsCaseInsensitive) {
    const auto [field, alias] = CLIConfigHelpers::parseFieldAlias("level AS L");
    EXPECT_EQ(field, "level");
    EXPECT_EQ(alias, "L");
}

TEST(CliHelpersParseFieldAlias, BareFieldHasNoAlias) {
    const auto [field, alias] = CLIConfigHelpers::parseFieldAlias("message");
    EXPECT_EQ(field, "message");
    EXPECT_EQ(alias, "");
}

TEST(CliHelpersParseFieldAlias, TrimsSurroundingWhitespace) {
    const auto [field, alias] = CLIConfigHelpers::parseFieldAlias("  host  as  H  ");
    EXPECT_EQ(field, "host");
    EXPECT_EQ(alias, "H");
}

TEST(CliHelpersParseFieldAlias, EmptyAliasYieldsEmptyPair) {
    using Parsed = std::pair<std::string, std::string>;
    EXPECT_EQ(CLIConfigHelpers::parseFieldAlias(" as "), (Parsed{"as", ""}));
    EXPECT_EQ(CLIConfigHelpers::parseFieldAlias("as as asn"), (Parsed{"as", "asn"}));
    const auto [field, alias] = CLIConfigHelpers::parseFieldAlias("x as ");
    EXPECT_EQ(field, "");
    EXPECT_EQ(alias, "");
}

TEST(CliHelpersParseFieldAlias, EmptyFieldYieldsEmptyPair) {
    const auto [field, alias] = CLIConfigHelpers::parseFieldAlias(" as Y");
    EXPECT_EQ(field, "");
    EXPECT_EQ(alias, "");
}

TEST(CliHelpersParseFieldAlias, SplitsOnFirstAs) {
    const auto [field, alias] = CLIConfigHelpers::parseFieldAlias("a as b as c");
    EXPECT_EQ(field, "a");
    EXPECT_EQ(alias, "b as c");
}

// --- CLIConfigHelpers::resolveExitCode (grep-style --exit-code) ---

TEST(CliHelpersResolveExitCode, ModeOffAlwaysZero) {
    EXPECT_EQ(CLIConfigHelpers::resolveExitCode(false, 0), 0);
    EXPECT_EQ(CLIConfigHelpers::resolveExitCode(false, 5), 0);
}

TEST(CliHelpersResolveExitCode, ModeOnNoMatchesIsOne) {
    EXPECT_EQ(CLIConfigHelpers::resolveExitCode(true, 0), 1);
}

TEST(CliHelpersResolveExitCode, ModeOnWithMatchesIsZero) {
    EXPECT_EQ(CLIConfigHelpers::resolveExitCode(true, 1), 0);
    EXPECT_EQ(CLIConfigHelpers::resolveExitCode(true, 1000), 0);
}

// --- CLIConfigHelpers::shouldUseColor (NO_COLOR-aware color decision) ---

TEST(CliHelpersShouldUseColor, AlwaysWinsOverNoColorAndRedirection) {
    using Config::ColorOption;
    EXPECT_TRUE(CLIConfigHelpers::shouldUseColor(ColorOption::ALWAYS, false, true, true));
    EXPECT_TRUE(CLIConfigHelpers::shouldUseColor(ColorOption::ALWAYS, true, false, false));
}

TEST(CliHelpersShouldUseColor, NeverIsAlwaysFalse) {
    using Config::ColorOption;
    EXPECT_FALSE(CLIConfigHelpers::shouldUseColor(ColorOption::NEVER, true, false, false));
    EXPECT_FALSE(CLIConfigHelpers::shouldUseColor(ColorOption::NEVER, true, false, true));
}

TEST(CliHelpersShouldUseColor, AutoColorsOnlyOnInteractiveTerminal) {
    using Config::ColorOption;
    // Terminal, not redirected, NO_COLOR unset -> color.
    EXPECT_TRUE(CLIConfigHelpers::shouldUseColor(ColorOption::AUTO, true, false, false));
    // NO_COLOR set suppresses auto color.
    EXPECT_FALSE(CLIConfigHelpers::shouldUseColor(ColorOption::AUTO, true, false, true));
    // Not a terminal -> no color.
    EXPECT_FALSE(CLIConfigHelpers::shouldUseColor(ColorOption::AUTO, false, false, false));
    // Output redirected to a file -> no color.
    EXPECT_FALSE(CLIConfigHelpers::shouldUseColor(ColorOption::AUTO, true, true, false));
}

// --- CLIConfigHelpers::usageExamples (--help examples block) ---

TEST(CliHelpersUsageExamples, ContainsRunnableExamples) {
    const std::string examples = CLIConfigHelpers::usageExamples();
    EXPECT_NE(examples.find("Examples:"), std::string::npos);
    EXPECT_NE(examples.find("logAnalyzer"), std::string::npos);
    EXPECT_NE(examples.find("--level"), std::string::npos);
    EXPECT_NE(examples.find("--expression"), std::string::npos);
    EXPECT_NE(examples.find("--stats"), std::string::npos);
    EXPECT_NE(examples.find("docs/cli-reference.md"), std::string::npos);
}

// --- Notes from Audit ---
// - TTY Detection Logic for --color auto: This unit test suite focuses on CLI argument parsing. The actual TTY
//   detection logic that --color auto relies on is likely handled by a lower-level library or system call,
//   which is difficult to mock and test in isolation within this unit test file. Correctness testing for
//   TTY detection would ideally be part of integration tests or system tests.

// --- Potential Refactoring (Medium Risk, String Literals) ---
// The audit report suggests replacing string literals like "json", "text", "xml", "never", "auto", "always",
// "TIME", "DESC" with defined constants or enums if they exist within CLIConfig or related modules.
// This would improve robustness against typos and enhance readability. For example, instead of using
// the raw string literal "json", a constant like `CLIArgs::Format::JSON_STRING` could be used in test definitions.
// However, the `parse` function itself typically expects string arguments for CLI options. If constants
// exist that map to these string representations (e.g., defined in `cli.h` or `common_types.h`),
// they should be used in the test definitions for better maintainability. This would require inspecting
// those header files for such definitions. For the current scope, the existing usage is clear and common for CLI parsing tests.
