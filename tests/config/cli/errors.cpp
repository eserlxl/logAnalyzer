// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "cli_helper.h"
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>

namespace {

class ScopedStdinFd {
public:
    explicit ScopedStdinFd(int newFd) : saved_(::dup(STDIN_FILENO)) {
        if (saved_ >= 0) {
            ::dup2(newFd, STDIN_FILENO);
        }
    }
    ~ScopedStdinFd() {
        if (saved_ >= 0) {
            ::dup2(saved_, STDIN_FILENO);
            ::close(saved_);
        }
    }
    ScopedStdinFd(const ScopedStdinFd&) = delete;
    ScopedStdinFd& operator=(const ScopedStdinFd&) = delete;

private:
    int saved_ = -1;
};

} // namespace

TEST_F(CLIConfigTest, EmptyArgumentListReturnsDefaults) {
    const auto result = CLIConfig::parseCLI(0, nullptr);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    EXPECT_EQ(result->first.lineParsePattern, DEFAULT_LOG_REGEX_PATTERN_INTERNAL);
    EXPECT_EQ(result->first.fieldMappings.size(), LogAnalyzerSettings{}.fieldMappings.size());
    EXPECT_TRUE(result->second.filePaths.empty());
    EXPECT_EQ(result->second.outputFormat, "text");
}

TEST_F(CLIConfigTest, NoArgsReturnsError) {
    const int masterFd = ::posix_openpt(O_RDWR | O_NOCTTY);
    ASSERT_TRUE(masterFd >= 0 && ::grantpt(masterFd) == 0 && ::unlockpt(masterFd) == 0);
    const int slaveFd = ::open(::ptsname(masterFd), O_RDWR | O_NOCTTY);
    ASSERT_GE(slaveFd, 0);
    for (const std::vector<std::string>& args : {std::vector<std::string>{"log_analyzer"}, {"log_analyzer", "--format", "json"}}) {
        ScopedStdinFd guard(slaveFd);
        auto result = parse(args);
        ASSERT_FALSE(result.has_value());
        ASSERT_EQ(result.error().code, Code::InvalidArgument);
        EXPECT_NE(result.error().message.find("or pipe data into the program"), std::string::npos);
    }
    ::close(masterFd);
    ::close(slaveFd);
}

TEST_F(CLIConfigTest, StdinAndFileError) {
    auto result = parse({"log_analyzer", "--stdin", "dummy_log_file.log"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidArgument);
}

TEST_F(CLIConfigTest, OptionValueMissing) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--level"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption); // CLI11 throws RequiredError
}

TEST_F(CLIConfigTest, BracketedLevelsAndStatisticsAreValidatedAsSingleValues) {
    for (const auto& [option, value] : {std::pair{"--level", "[ERROR,WARNING]"},
                                       std::pair{"--stats", "[unique_messages,entry_rate]"}}) {
        SCOPED_TRACE(option);
        const auto result = parse({"log_analyzer", "-", option, value});
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().code, Code::InvalidCLIOption);
        EXPECT_TRUE(result.error().message.contains(value)) << result.error().message;
    }
}

TEST_F(CLIConfigTest, OnlyFieldListsSplitBracketedValues) {
    for (const auto* fields : {"a,b", "[a,b]"}) {
        const auto result = parse({"log_analyzer", "-", "--dedup-field=[[aa]]",
                                   "--csv-fields", fields, "--json-fields", fields});
        ASSERT_TRUE(result.has_value()) << result.error().message;
        EXPECT_EQ(result->second.dedupField, "[[aa]]");
        EXPECT_EQ(result->second.csvFields, (std::vector<std::string>{"a", "b"}));
        EXPECT_EQ(result->second.jsonFields, result->second.csvFields);
    }
}

TEST_F(CLIConfigTest, EmptyValuesAreRejectedBeforeTheyCanConsumeAFileName) {
    for (const std::string option : {"--config", "--keyword", "--exclude-keyword", "--regex", "--exclude-regex",
                                     "--pattern", "--multiline-start-pattern", "--field-map", "--map-level",
                                     "--text-format", "--output", "--csv-fields", "--json-fields", "--csv-sep",
                                     "--stats", "--stats-output", "--dedup-field", "--expression", "--since", "--duration"}) {
        SCOPED_TRACE(option);
        for (const auto& args : {std::vector<std::string>{"log_analyzer", option, "", "dummy_log_file.log"},
                                 std::vector<std::string>{"log_analyzer", option + "=", "dummy_log_file.log"}}) {
            auto result = parse(args);
            ASSERT_FALSE(result.has_value());
            EXPECT_EQ(result.error().code, Code::InvalidCLIOption);
            EXPECT_NE(result.error().message.find(option), std::string::npos);
        }
    }
}

TEST_F(CLIConfigTest, EmptyRepeatedValueIsRejectedButLiteralEqualsSignsArePreserved) {
    auto invalid = parse({"log_analyzer", "--keyword", "first", "--keyword", "", "dummy_log_file.log"});
    ASSERT_FALSE(invalid.has_value());
    EXPECT_NE(invalid.error().message.find("--keyword"), std::string::npos);

    auto valid = parse({"log_analyzer", "--keyword", "--output=", "--keyword=key=", "--", "--config="});
    ASSERT_TRUE(valid.has_value()) << valid.error().message;
    EXPECT_EQ(valid->second.filterKeywords, (std::vector<std::string>{"--output=", "key="}));
    EXPECT_EQ(valid->second.filePaths, (std::vector<std::string>{"--config="}));
}

TEST_F(CLIConfigTest, UnknownOptionError) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--unknown-option"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption); // CLI11 throws Error
}

TEST_F(CLIConfigTest, HelpOption) {
    auto result = parse({"log_analyzer", "--help"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_TRUE(options.exitAfterParse);
}

TEST_F(CLIConfigTest, VersionOption) {
    // CLI11's standard behavior for --version is to print the version and exit gracefully.
    // This test is updated to reflect that CLIConfig should not flag it as an error.
    auto result = parse({"log_analyzer", "--version"});
    ASSERT_TRUE(result.has_value()); // Expecting a successful parse or non-error outcome
    auto& [settings, options] = result.value();
    ASSERT_TRUE(options.exitAfterParse);
}

TEST_F(CLIConfigTest, DurationWithoutTimeBoundariesError) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--duration", "1h"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "Error: --duration needs --start, --since or --end.");
}

TEST_F(CLIConfigTest, DurationWithBothStartAndEndError) {
    auto result = parse({"log_analyzer", "dummy_log_file.log",
                         "--start", "2023-01-01 00:00:00",
                         "--end", "2023-01-01 12:00:00",
                         "--duration", "1h"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidArgument);
    EXPECT_EQ(result.error().message, "Error: --duration cannot be combined with --end and a start (--start or --since).");
}

TEST_F(CLIConfigTest, OnParseErrorThrow) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--on-parse-error", "throw"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value();
    ASSERT_EQ(options.parserErrorAction, CLIConfig::ParserErrorAction::Throw);
    ASSERT_EQ(settings.parserErrorAction, CLIConfig::ParserErrorAction::Throw);
}

TEST_F(CLIConfigTest, OnParseErrorWarn) {
    for (const auto* name : {"warn", "log"}) {
        auto result = parse({"log_analyzer", "dummy_log_file.log", "--on-parse-error", name});
        ASSERT_TRUE(result.has_value()) << name;
        auto& [settings, options] = result.value();
        ASSERT_EQ(options.parserErrorAction, CLIConfig::ParserErrorAction::Warn);
        ASSERT_EQ(settings.parserErrorAction, CLIConfig::ParserErrorAction::Warn);
    }
}

TEST_F(CLIConfigTest, ParserErrorActionCaseInsensitivity) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--on-parse-error", "IGNORE"});
    ASSERT_TRUE(result.has_value());
    auto& [settings, options] = result.value(); // Use structured binding
    ASSERT_EQ(options.parserErrorAction, CLIConfig::ParserErrorAction::Ignore);
}

// Test for invalid enum value for --on-parse-error
TEST_F(CLIConfigTest, OnParseErrorInvalidEnum) {
    // Test with an unrecognized enum value to ensure robust error handling.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--on-parse-error", "fail_silently"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption); // Expecting an option parsing error
}

// Test for invalid value for --level
TEST_F(CLIConfigTest, LevelOptionInvalidValue) {
    // Test with an invalid string value for the --level option.
    // Assumes --level expects specific keywords like "info", "debug", etc.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--level", "debugg"}); // "debugg" is likely invalid
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption); // Expecting an option parsing error
}

// Test for invalid duration format
TEST_F(CLIConfigTest, DurationInvalidFormat) {
    // Without --start, the missing boundary would be the error.
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--start", "2026-01-01", "--duration", "invalid-time-format"});
    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(result.error().message.contains("invalid-time-format")) << result.error().message;
}

TEST_F(CLIConfigTest, TailIntervalMustBePositive) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--tail", "--tail-interval", "-10"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, StatsWindowMustBePositive) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--stats-window", "0"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, FindGapsMustBePositive) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--find-gaps", "-1"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, CsvFieldsRejectEmptyFieldName) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--csv-fields", "level, ,message"});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, CsvFieldsRejectMissingAliasAfterAs) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--csv-fields", "level as "});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}

TEST_F(CLIConfigTest, JsonFieldsRejectMissingAliasAfterAs) {
    auto result = parse({"log_analyzer", "dummy_log_file.log", "--json-fields", "timestamp as "});
    ASSERT_FALSE(result.has_value());
    ASSERT_EQ(result.error().code, Code::InvalidCLIOption);
}
