// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"
#include "config/cli_helpers.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        lines.push_back(line);
    }
    return lines;
}

} // namespace

TEST(CliBasicsTest, DefaultTextOutputSortedByTime) {
    TempDir dir;
    const std::string logPath = dir.write("unsorted.log",
        "2026-01-01 10:00:02 INFO: Second entry\n"
        "2026-01-01 10:00:01 ERROR: First entry\n"
        "2026-01-01 10:00:03 WARNING: Third entry\n");

    const auto res = runProgram({logPath});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;

    const auto lines = splitLines(res.out);
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[0], "2026-01-01 10:00:01 ERROR: First entry");
    EXPECT_EQ(lines[1], "2026-01-01 10:00:02 INFO: Second entry");
    EXPECT_EQ(lines[2], "2026-01-01 10:00:03 WARNING: Third entry");
}

TEST(CliBasicsTest, BracketedTextFormatIsLiteral) {
    const ProgramOptions input{.input = "2026-01-01 10:00:00 INFO: a=one b=two\n"};
    const auto text = runProgram({"-", "--text-format", "[[aa]]"}, input);
    ASSERT_EQ(text.exitCode, 0) << text.err;
    EXPECT_EQ(text.out, "[[aa]]\n");

    const auto csv = runProgram({"-", "--format", "csv", "--csv-fields", "a,b"}, input);
    ASSERT_EQ(csv.exitCode, 0) << csv.err;
    EXPECT_EQ(csv.out, "a,b\none,two\n");
}

TEST(CliBasicsTest, LevelFilter) {
    TempDir dir;
    const std::string logPath = dir.write("levels.log",
        "2026-01-01 10:00:01 INFO: Info msg\n"
        "2026-01-01 10:00:02 ERROR: Error msg\n"
        "2026-01-01 10:00:03 WARNING: Warn msg\n"
        "2026-01-01 10:00:04 CRITICAL: Critical msg\n");

    const auto res = runProgram({logPath, "--level", "ERROR"});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;

    const auto lines = splitLines(res.out);
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_EQ(lines[0], "2026-01-01 10:00:02 ERROR: Error msg");
    const auto critical = runProgram({logPath, "--level", "critical"});
    ASSERT_EQ(critical.exitCode, 0) << critical.err;
    EXPECT_EQ(critical.out, "2026-01-01 10:00:04 CRITICAL: Critical msg\n");
}

TEST(CliBasicsTest, CountOption) {
    TempDir dir;
    const std::string logPath = dir.write("count.log",
        "2026-01-01 10:00:01 INFO: One\n"
        "2026-01-01 10:00:02 ERROR: Two\n"
        "2026-01-01 10:00:03 ERROR: Three\n");

    const auto res = runProgram({logPath, "--level", "ERROR", "--count"});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(res.out, "2\n");
}

TEST(CliBasicsTest, NdjsonFormatOutputsJsonObjectsPerLine) {
    TempDir dir;
    const std::string logPath = dir.write("ndjson.log",
        "2026-01-01 10:00:01 INFO: Alpha\n"
        "2026-01-01 10:00:02 ERROR: Beta\n");

    const auto res = runProgram({logPath, "--format", "ndjson"});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;

    const auto lines = splitLines(res.out);
    ASSERT_EQ(lines.size(), 2u);
    for (const auto& line : lines) {
        const auto parsed = nlohmann::json::parse(line);
        ASSERT_TRUE(parsed.is_object());
        EXPECT_TRUE(parsed.contains("LEVEL"));
        EXPECT_TRUE(parsed.contains("MESSAGE"));
    }
    EXPECT_EQ(nlohmann::json::parse(lines[0]).at("MESSAGE"), "Alpha");
    EXPECT_EQ(nlohmann::json::parse(lines[1]).at("MESSAGE"), "Beta");
}

TEST(CliBasicsTest, CsvFormatHeaderLine) {
    TempDir dir;
    const std::string logPath = dir.write("csv.log",
        "2026-01-01 10:00:01 INFO: Hello\n");

    const auto res = runProgram({logPath, "--format", "csv"});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;

    const auto lines = splitLines(res.out);
    ASSERT_GE(lines.size(), 2u);
    EXPECT_EQ(lines[0], "ID,TIMESTAMP,LEVEL,MESSAGE");
}

TEST(CliBasicsTest, CsvCanSelectCustomAndStandardIdTogether) {
    ProgramOptions opts;
    opts.input = "42 INFO: a id=5\n";
    const auto result = runProgram(
        {"-", "--pattern", R"(^(\d+) (\w+): (.*)$)", "--field-map", "1=id",
         "--field-map", "2=level", "--field-map", "3=message",
         "--format", "csv", "--csv-fields", "custom.id,id"}, opts);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, "custom.id,ID\n5,42\n");
}

TEST(CliBasicsTest, SelectedCustomKeyUsesTheLiteralNameBeforeFallingBackPerEntry) {
    using json = nlohmann::json;
    const ProgramOptions input{
        .input = "2026-01-01 10:00:00 INFO: x=\"1\" custom.x=A\n"
                 "2026-01-01 10:00:01 INFO: x=\"1\" custom.x=B\n"
                 "2026-01-01 10:00:02 INFO: x=C y=other\n",
        .env = {"TZ=UTC0"}};
    const std::string fields = "custom.x,custom.x as y";
    const json expected = {{{"custom.x", "A"}, {"y", "A"}}, {{"custom.x", "B"}, {"y", "B"}},
                           {{"custom.x", "C"}, {"y", "C"}}};
    const auto batch = runProgram({"-", "--format", "json", "--json-fields", fields}, input);
    ASSERT_EQ(batch.exitCode, 0) << batch.err;
    EXPECT_EQ(json::parse(batch.out).at("entries"), expected);

    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> csvArgs{"-", "--format", "csv", "--csv-fields", fields};
        std::vector<std::string> ndjsonArgs{"-", "--format", "ndjson", "--json-fields", fields};
        if (stream) {
            csvArgs.emplace_back("--stream");
            ndjsonArgs.emplace_back("--stream");
        }
        const auto csv = runProgram(csvArgs, input);
        ASSERT_EQ(csv.exitCode, 0) << csv.err;
        EXPECT_EQ(csv.out, "custom.x,y\nA,A\nB,B\nC,C\n");
        const auto ndjson = runProgram(ndjsonArgs, input);
        ASSERT_EQ(ndjson.exitCode, 0) << ndjson.err;
        json rows = json::array();
        for (const auto& line : splitLines(ndjson.out)) rows.push_back(json::parse(line));
        EXPECT_EQ(rows, expected);
    }
}

TEST(CliBasicsTest, JsonFieldListsSelectAliasedAndPlainCustomKeys) {
    using json = nlohmann::json;
    ProgramOptions opts;
    opts.input = "2026-01-01 10:00:00 INFO: a id=5 user=bob custom.x=literal\n";
    const json expected = {{"i", "5"}, {"user", "bob"}, {"custom.custom.x", "literal"}};
    const std::vector<std::string> fields{"-", "--json-fields", "custom.id as i,user,custom.custom.x"};
    for (const std::vector<std::string>& mode : {std::vector<std::string>{"--format", "json"},
                                                {"--format", "ndjson"}, {"--format", "ndjson", "--stream"}}) {
        auto args = fields;
        args.insert(args.end(), mode.begin(), mode.end());
        const auto result = runProgram(args, opts);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        const auto parsed = json::parse(result.out);
        EXPECT_EQ(mode[1] == "json" ? parsed.at("entries").at(0) : parsed, expected);
    }
}

TEST(CliBasicsTest, ConfigurationSelectsCustomIdWithoutAlias) {
    TempDir dir;
    const auto path = dir.write("export.json", R"({
        "exportSettings": {"format": "JSON", "fieldsToExport": [{"field": "custom.id"}]}
    })");
    ProgramOptions opts;
    opts.input = "2026-01-01 10:00:00 INFO: a id=5\n";
    const auto result = runProgram({"-", "--config", path}, opts);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(nlohmann::json::parse(result.out).at("entries").at(0).at("custom.id"), "5");
}

TEST(CliBasicsTest, ExportFieldListsRejectMissingFieldNames) {
    for (const std::string option : {"--csv-fields", "--json-fields"}) {
        for (const auto* field : {"custom.", "as Alias"}) {
            const auto result = runProgram({"-", option, field});
            EXPECT_EQ(result.exitCode, 1);
            EXPECT_NE(result.err.find(option), std::string::npos) << result.err;
            EXPECT_NE(result.err.find(field), std::string::npos) << result.err;
        }
    }
}

TEST(CliBasicsTest, EmptyOptionValuesNameTheOptionAndExitWithAnError) {
    for (const std::string option : {"--since", "--duration", "--expression", "--config", "--output",
                                     "--keyword", "--dedup-field", "--pattern", "--csv-sep"}) {
        SCOPED_TRACE(option);
        const auto result = runProgram({"-", option, ""});
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_NE(result.err.find(option), std::string::npos) << result.err;
    }
}

TEST(CliBasicsTest, CsvSeparatorMustBeOneUsableCharacter) {
    for (const auto* separator : {"\"", "\r", "\n", "00", "10", "||"}) {
        const auto result = runProgram({"-", "--format", "csv", "--csv-sep", separator});
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_NE(result.err.find("--csv-sep"), std::string::npos) << result.err;
        EXPECT_TRUE(result.out.empty());
    }
    const auto tab = runProgram({"-", "--format", "csv", "--csv-sep", "\t", "--csv-fields", "level,message"});
    ASSERT_EQ(tab.exitCode, 0) << tab.err;
    EXPECT_EQ(tab.out, "LEVEL\tMESSAGE\n");
}

TEST(CliBasicsTest, ExplicitAliasEqualToFieldNameKeepsItsSpelling) {
    const ProgramOptions opts{.input = "2026-01-01 10:00:00 INFO: hello\n"};
    const auto csv = runProgram({"-", "--format", "csv", "--csv-fields", "level as level,message"}, opts);
    ASSERT_EQ(csv.exitCode, 0) << csv.err;
    EXPECT_EQ(csv.out, "level,MESSAGE\nINFO,hello\n");

    const auto json = runProgram({"-", "--format", "json", "--json-fields", "level as level,message"}, opts);
    ASSERT_EQ(json.exitCode, 0) << json.err;
    EXPECT_EQ(nlohmann::json::parse(json.out).at("entries").at(0),
              (nlohmann::json{{"level", "INFO"}, {"MESSAGE", "hello"}}));
}

TEST(CliBasicsTest, MissingSelectedFieldLeavesAnEmptyNdjsonObject) {
    const auto missing = runProgram({"-", "--format", "ndjson", "--json-fields", "nokey"},
                                    {.input = "2026-01-01 10:00:00 INFO: hello\n"});
    ASSERT_EQ(missing.exitCode, 0) << missing.err;
    EXPECT_EQ(missing.out, "{}\n");
}

TEST(CliBasicsTest, ExitCodeReturnsOneWhenNothingMatches) {
    TempDir dir;
    const std::string logPath = dir.write("nomatch.log",
        "2026-01-01 10:00:01 INFO: Hello\n");

    const auto noMatch = runProgram({logPath, "--level", "ERROR", "--exit-code"});
    ASSERT_FALSE(noMatch.timedOut);
    EXPECT_EQ(noMatch.exitCode, 1);

    const auto hasMatch = runProgram({logPath, "--level", "INFO", "--exit-code"});
    ASSERT_FALSE(hasMatch.timedOut);
    EXPECT_EQ(hasMatch.exitCode, 0);

    const auto counted = runProgram({logPath, "--count", "--level", "INFO", "--exit-code"});
    EXPECT_EQ(counted.exitCode, 0) << counted.err;
    EXPECT_EQ(counted.out, "1\n");
}

TEST(CliBasicsTest, ExitCodeTellsErrorsFromAnEmptyResult) {
    TempDir dir;
    const std::string log = dir.write("app.log", "2026-01-01 10:00:01 INFO: Hello\nno entry\n");
    const std::vector<std::vector<std::string>> failing{
        {log + ".missing"}, {log, "--no-such-option"}, {log, "--expression", "level ="}, {log, "--on-parse-error", "fail"},
        {log, "--output", log}, {log, "--config", log}};
    for (const auto& command : failing) {
        for (const bool stream : {false, true}) {
            auto args = command;
            if (stream) args.push_back("--stream");
            SCOPED_TRACE(::testing::PrintToString(args));
            EXPECT_EQ(runProgram(args).exitCode, 1);
            for (const char* option : {"--exit-code", "--exit-code=true", "--exit-code=false"}) {
                args.push_back(option);
                const auto result = runProgram(args);
                EXPECT_EQ(result.exitCode, std::string_view(option).ends_with("false") ? 1 : 2) << option;
                EXPECT_NE(result.err, "");
                args.pop_back();
            }
        }
    }
    EXPECT_EQ(runProgram({"--help", "--exit-code"}).exitCode, 0);
    EXPECT_EQ(runProgram({"--no-such-option", "--", "--exit-code.log"}).exitCode, 1);
}

TEST(CliBasicsTest, ExitCodeReturnsTwoOnOutputAndStatsWriteFailures) {
    if (::access("/dev/full", W_OK) != 0) GTEST_SKIP() << "Requires /dev/full";
    TempDir dir;
    const std::string log = dir.write("app.log", "2026-01-01 10:00:01 INFO: Hello\n");
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> outputFail{log, "--output", "/dev/full", "--exit-code"};
        std::vector<std::string> statsFail{log, "--stats", "count_by_level", "--stats-output", "/dev/full", "--exit-code"};
        if (stream) {
            outputFail.emplace_back("--stream");
            statsFail.emplace_back("--stream");
        }
        const auto outRes = runProgram(outputFail);
        EXPECT_EQ(outRes.exitCode, 2);
        EXPECT_FALSE(outRes.err.empty());

        const auto statsRes = runProgram(statsFail);
        EXPECT_EQ(statsRes.exitCode, 2);
        EXPECT_FALSE(statsRes.err.empty());
    }
}

TEST(CliBasicsTest, MissingFileExitsNonZeroWithStderr) {
    TempDir dir;
    const std::string missingPath = (dir.path() / "does_not_exist.log").string();

    const auto res = runProgram({missingPath});
    ASSERT_FALSE(res.timedOut);
    EXPECT_NE(res.exitCode, 0);
    EXPECT_FALSE(res.err.empty());
}

TEST(CliBasicsTest, HelpExitsZero) {
    const auto res = runProgram({"--help"});
    ASSERT_FALSE(res.timedOut);
    EXPECT_EQ(res.exitCode, 0);
    EXPECT_TRUE(res.out.contains("--level TEXT:{CRITICAL,DEBUG,ERROR,FATAL,INFO,TRACE,UNKNOWN,WARN,WARNING} ")) << res.out;
    EXPECT_FALSE(res.out.contains("->")) << res.out; // Numbers behind the names mean nothing to a user.
    std::istringstream examples(CLIConfigHelpers::usageExamples());
    for (std::string line; std::getline(examples, line);) {
        line.erase(0, line.find_first_not_of(' '));
        EXPECT_TRUE(res.out.contains(line)) << line; // The help breaks a line that is too long.
    }
    EXPECT_TRUE(res.out.contains("Only file paths can be listed together"));
    EXPECT_TRUE(res.out.contains("repeat the option for each value"));
    EXPECT_TRUE(res.out.contains("A comma-separated list is one argument"));
    EXPECT_TRUE(res.out.contains("docs/cli-reference.md in the source tree"));
    EXPECT_TRUE(res.out.contains("https://github.com/eserlxl/logAnalyzer/blob/main/docs/cli-reference.md"));
}

TEST(CliBasicsTest, HelpExplainsStatisticsAndDeduplication) {
    const auto result = runProgram({"--help"});
    ASSERT_EQ(result.exitCode, 0) << result.err;

    // CLI11 wraps descriptions between words.
    std::istringstream words(result.out);
    std::string help;
    for (std::string word; words >> word;) help += word + ' ';
    EXPECT_TRUE(help.contains("--stats-output TEXT Write only final JSON reports"));
    EXPECT_TRUE(help.contains("--stats-interval UINT:POSITIVE With --stream"));
    EXPECT_TRUE(help.contains("cumulative reports to stderr every N results after deduplication and pagination"));
    EXPECT_TRUE(help.contains("even with --count"));
    EXPECT_TRUE(help.contains("With --last, reports wait for EOF"));
    EXPECT_TRUE(help.contains("Standard names ignore case"));
    EXPECT_TRUE(help.contains("source (source_file, sourceFile)"));
    EXPECT_TRUE(help.contains("custom.sourceFile for sourceFile= in a message"));
}

TEST(CliBasicsTest, StreamMatchesBatchForSmallValidFile) {
    TempDir dir;
    const std::string logPath = dir.write("sorted.log",
        "2026-01-01 10:00:01 INFO: First\n"
        "2026-01-01 10:00:02 WARNING: Second\n"
        "2026-01-01 10:00:03 ERROR: Third\n");

    const auto batchRes = runProgram({logPath});
    const auto streamRes = runProgram({logPath, "--stream"});
    ASSERT_FALSE(batchRes.timedOut);
    ASSERT_FALSE(streamRes.timedOut);
    ASSERT_EQ(batchRes.exitCode, 0) << batchRes.err;
    ASSERT_EQ(streamRes.exitCode, 0) << streamRes.err;
    EXPECT_EQ(streamRes.out, batchRes.out);
}

TEST(CliBasicsTest, StdinStreamReadsStandardInput) {
    ProgramOptions opts;
    opts.input =
        "2026-01-01 10:00:01 INFO: From stdin\n"
        "2026-01-01 10:00:02 ERROR: Stdin error\n";

    const auto res = runProgram({"-", "--stream"}, opts);
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;

    const auto lines = splitLines(res.out);
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines[0], "2026-01-01 10:00:01 INFO: From stdin");
    EXPECT_EQ(lines[1], "2026-01-01 10:00:02 ERROR: Stdin error");
}

TEST(CliBasicsTest, HarnessStopsHangingProgramAtLimit) {
    ProgramOptions opts;
    opts.keepStdinOpen = true;
    opts.limit = std::chrono::seconds(1);

    const auto start = std::chrono::steady_clock::now();
    const auto res = runProgram({"-", "--stream"}, opts);
    const auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_TRUE(res.timedOut);
    EXPECT_GE(elapsed, std::chrono::milliseconds(800));
    EXPECT_LT(elapsed, std::chrono::seconds(30));
}

TEST(CliBasicsTest, HarnessHandlesLargeUnreadInputWithoutSigpipe) {
    ProgramOptions opts;
    opts.input.assign(1024 * 1024, 'x');

    const auto helpRes = runProgram({"--help"}, opts);
    ASSERT_FALSE(helpRes.timedOut);
    EXPECT_EQ(helpRes.exitCode, 0);

    TempDir dir;
    const auto missingRes = runProgram({(dir.path() / "missing.log").string()}, opts);
    ASSERT_FALSE(missingRes.timedOut);
    EXPECT_NE(missingRes.exitCode, 0);
    EXPECT_FALSE(missingRes.err.empty());
}

TEST(CliBasicsTest, TempDirRemovesDirectoryOnDestruction) {
    std::filesystem::path createdPath;
    {
        TempDir dir;
        createdPath = dir.path();
        ASSERT_TRUE(std::filesystem::exists(createdPath));
        const std::string filePath = dir.write("probe.txt", "hello");
        EXPECT_TRUE(std::filesystem::exists(filePath));
    }
    EXPECT_FALSE(std::filesystem::exists(createdPath));
}

TEST(CliBasicsTest, TimestampFieldMapRejectsOverflowAndFallsBackForIncompleteDate) {
    TempDir dir;
    const auto overflow = dir.write("overflow.log", "[12/Apr/2262:00:00:00] ERROR x\n");
    const auto yearOnly = dir.write("year.log", "[2023] ERROR x\n");
    ProgramOptions opts;
    opts.env = {"TZ=UTC0"};

    const auto outOfRange = runProgram(
        {overflow, "--pattern", R"(^\[([^\]]+)\] (\w+) (.*)$)",
         "--field-map", "1=timestamp:%d/%b/%Y:%H:%M:%S", "--field-map", "2=level",
         "--field-map", "3=message", "--on-parse-error", "fail"}, opts);
    EXPECT_EQ(outOfRange.exitCode, 1);
    EXPECT_TRUE(outOfRange.out.empty());
    EXPECT_NE(outOfRange.err.find("out of range"), std::string::npos) << outOfRange.err;

    const auto fallback = runProgram(
        {yearOnly, "--pattern", R"(^\[([^\]]+)\] (\w+) (.*)$)",
         "--field-map", "1=timestamp:%Y-%m-%d", "--field-map", "2=level",
         "--field-map", "3=message", "--on-parse-error", "fail"}, opts);
    EXPECT_EQ(fallback.exitCode, 0) << fallback.err;
    EXPECT_EQ(fallback.out, "1970-01-01 00:33:43 ERROR: x\n");
}

TEST(CliBasicsTest, LevelMappedToUnknownIsAcceptedInFailMode) {
    TempDir dir;
    const auto path = dir.write("alias.log", "2023-10-27 10:00:00 ALIAS: x\n");
    ProgramOptions opts;
    opts.env = {"TZ=UTC0"};
    const auto res = runProgram({path, "--map-level", "ALIAS=UNKNOWN", "--on-parse-error", "fail"}, opts);

    EXPECT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(res.out, "2023-10-27 10:00:00 UNKNOWN: x\n");
    EXPECT_TRUE(res.err.empty());
}

TEST(CliBasicsTest, DiagnosticsUsePhysicalLineAndOutputKeepsMappedLine) {
    TempDir dir;
    ProgramOptions opts;
    opts.input = "0 BAD x\ncontinuation\n42 INFO y\ncontinuation\n";
    const auto path = dir.write("mapped.log", opts.input);
    const std::vector<std::string> mapping{
        "--pattern", R"(^(\d+) (\w+) (.*)$)", "--field-map", "1=line_number",
        "--field-map", "2=level", "--field-map", "3=message"};
    for (bool stream : {false, true}) {
        for (bool multiline : {false, true}) {
            SCOPED_TRACE(::testing::Message() << "stream=" << stream << " multiline=" << multiline);
            std::vector<std::string> args{stream ? "-" : path};
            args.insert(args.end(), mapping.begin(), mapping.end());
            if (stream) args.push_back("--stream");
            if (multiline) {
                args.insert(args.end(), {"--multiline-start-pattern", R"(^\d+)"});
            }
            args.insert(args.end(), {"--on-parse-error", "fail"});
            const auto res = runProgram(args, opts);
            EXPECT_EQ(res.exitCode, 1);
            EXPECT_NE(res.err.find("Error: " + (stream ? std::string("stdin") : path) + " line 1:"),
                      std::string::npos) << res.err;
        }
    }

    std::vector<std::string> args{"-"};
    args.insert(args.end(), mapping.begin(), mapping.end());
    args.insert(args.end(), {"--stream", "--format", "ndjson", "--on-parse-error", "warn",
                             "--multiline-start-pattern", R"(^\d+)"});
    opts.input = "0 BAD x\ncontinuation\n";
    const auto res = runProgram(args, opts);
    ASSERT_EQ(res.exitCode, 0) << res.err;
    EXPECT_EQ(nlohmann::json::parse(res.out).at("LINE_NUMBER"), 0);
    EXPECT_NE(res.err.find("Failed to parse line 1 in stdin"), std::string::npos) << res.err;
}

TEST(CliBasicsTest, MultilineDiagnosticsEscapeAndLimitThePreview) {
    TempDir dir;
    const auto path = dir.write("controls.log", "bad\t\x1b\n" + std::string(210, 'a') + "TAIL\n");
    const auto preview = "bad\\t\\x1b\\n" + std::string(194, 'a') + "...\n";
    for (bool stream : {false, true}) {
        for (const std::string action : {"fail", "warn"}) {
            SCOPED_TRACE(::testing::Message() << "stream=" << stream << " action=" << action);
            std::vector<std::string> args{
                path, "--multiline-start-pattern", "^bad", "--on-parse-error", action};
            if (stream) args.push_back("--stream");
            const auto res = runProgram(args);
            EXPECT_EQ(res.exitCode, action == "fail" ? 1 : 0);
            EXPECT_TRUE(res.err.ends_with(preview)) << res.err;
            EXPECT_EQ(splitLines(res.err).size(), 1u);
            EXPECT_EQ(res.err.find_first_of("\t\x1b"), std::string::npos);
        }
    }
}

TEST(CliBasicsTest, BlankLinesAreCountedWithMultilineStartPattern) {
    ProgramOptions opts;
    opts.input = "\n";
    const std::vector<std::string> args{"-", "--stream", "--pattern", "^()()()$", "--count"};
    const auto singleLine = runProgram(args, opts);
    ASSERT_EQ(singleLine.exitCode, 0) << singleLine.err;
    EXPECT_EQ(singleLine.out, "1\n");

    auto multilineArgs = args;
    multilineArgs.insert(multilineArgs.end(), {"--multiline-start-pattern", "^$"});
    const auto atEof = runProgram(multilineArgs, opts);
    ASSERT_EQ(atEof.exitCode, 0) << atEof.err;
    EXPECT_EQ(atEof.out, "1\n");

    opts.input = "\n\n";
    const auto consecutive = runProgram(multilineArgs, opts);
    ASSERT_EQ(consecutive.exitCode, 0) << consecutive.err;
    EXPECT_EQ(consecutive.out, "2\n");
}
