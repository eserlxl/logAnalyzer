// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"
#include "config/settings.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <iterator>
#include <sstream>

namespace {

using json = nlohmann::json;

std::string readOutput(const std::string& path) {
    std::ifstream file(path);
    return {std::istreambuf_iterator<char>(file), {}};
}

TEST(CliConfigFileTest, SettingsMatchEquivalentCommandLineOptions) {
    TempDir dir;
    const auto logPath = dir.write("app.log",
        "2026-01-01 10:00:00 [ERROR] api database zulu\n"
        "2026-01-01 10:00:01 [WARNING] api database warning\n"
        "2026-01-01 10:00:02 [ERROR] api network timeout\n"
        "2026-01-01 10:00:03 [ERROR] web database ignored\n"
        "2026-01-01 10:00:04 [ERROR] web database alpha\n");
    const auto outPath = (dir.path() / "from-config.json").string();
    const auto cliOutPath = (dir.path() / "from-cli.json").string();
    const std::string pattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) \[(\w+)\] (\w+) (.*)$)";
    const json config = {
        {"lineParsePattern", pattern},
        {"fieldMappings", {
            {{"field", "timestamp"}, {"groupIndex", 1}},
            {{"field", "level"}, {"groupIndex", 2}},
            {{"field", "tag"}, {"groupIndex", 3}},
            {{"field", "message"}, {"groupIndex", 4}},
        }},
        {"filterRules", {
            {{"field", "level"}, {"op", "EQUALS"}, {"value", "ERROR"}},
            {{"field", "message"}, {"op", "CONTAINS"}, {"value", "database"}},
        }},
        {"rootFilterExpression", {
            {"condition", {{"field", "message"}, {"op", "NOT_CONTAINS"}, {"value", "ignored"}}},
        }},
        {"exportSettings", {
            {"format", "json"}, {"outputPath", outPath}, {"jsonIndent", 4},
            {"sortBy", "message"}, {"sortOrder", "desc"},
            {"fieldsToExport", {
                {{"field", "message"}, {"customHeader", "Body"}},
                {{"field", "tag"}, {"customHeader", "Subsystem"}},
            }},
        }},
        {"statisticConfigs", {{{"type", "UNIQUE_MESSAGES"}}}},
    };

    const auto loaded = runProgram({logPath, "--config", dir.write("app.json", config.dump())});
    ASSERT_FALSE(loaded.timedOut);
    ASSERT_EQ(loaded.exitCode, 0) << loaded.err;
    EXPECT_TRUE(loaded.out.empty());

    const auto cli = runProgram({logPath, "--pattern", pattern,
        "--field-map", "1=timestamp", "--field-map", "2=level", "--field-map", "3=tag", "--field-map", "4=message",
        "--level", "ERROR", "--keyword", "database", "--expression", R"(message not contains "ignored")",
        "--format", "json", "--output", cliOutPath, "--json-fields", "message as Body,tag as Subsystem",
        "--sort-by", "message", "--order", "desc", "--pretty", "--stats", "unique_messages"});
    ASSERT_FALSE(cli.timedOut);
    ASSERT_EQ(cli.exitCode, 0) << cli.err;
    const auto output = readOutput(outPath);
    EXPECT_EQ(output, readOutput(cliOutPath));
    EXPECT_EQ(loaded.err, cli.err);
    EXPECT_NE(loaded.err.find("\"total_unique_messages\": 2"), std::string::npos) << loaded.err;
    const auto report = json::parse(output);
    EXPECT_EQ(report.at("summary").at("count"), 2);
    EXPECT_EQ(report.at("entries"), (json{
        {{"Body", "database zulu"}, {"Subsystem", "api"}},
        {{"Body", "database alpha"}, {"Subsystem", "web"}},
    }));
}

TEST(CliConfigFileTest, CommandLineOverridesOutputAndExpressionSettings) {
    TempDir dir;
    const auto logPath = dir.write("app.log",
        "2026-01-01 10:00:00 INFO: Alpha\n"
        "2026-01-01 10:00:01 ERROR: Zulu\n");
    const auto configuredOut = dir.write("unused.json", "preserve me\n");
    const auto outPath = (dir.path() / "actual.json").string();
    const json config = {
        {"rootFilterExpression", {
            {"condition", {{"field", "message"}, {"op", "EQUALS"}, {"value", "unmatched"}}},
        }},
        {"exportSettings", {
            {"format", "csv"}, {"outputPath", configuredOut}, {"jsonIndent", 2},
            {"sortBy", "message"}, {"sortOrder", "desc"}, {"includeSummary", false},
            {"fieldsToExport", {{{"field", "message"}}}},
        }},
    };
    const auto configPath = dir.write("app.json", config.dump());
    const auto result = runProgram({logPath, "--config", configPath, "--format", "json",
        "--output", outPath, "--pretty", "--include-summary", "--order", "asc",
        "--json-fields", "level", "--expression", "message is present"});
    ASSERT_FALSE(result.timedOut);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_TRUE(result.out.empty());
    EXPECT_EQ(readOutput(configuredOut), "preserve me\n");
    const auto output = readOutput(outPath);
    EXPECT_NE(output.find("\n    \"entries\""), std::string::npos);
    const auto report = json::parse(output);
    EXPECT_EQ(report.at("entries"), (json{{{"LEVEL", "INFO"}}, {{"LEVEL", "ERROR"}}}));
    EXPECT_EQ(report.at("summary").at("count"), 2);

    const auto noSummary = runProgram({logPath, "--config", configPath, "--format", "json",
        "--output", outPath, "--expression", "message is present"});
    ASSERT_EQ(noSummary.exitCode, 0) << noSummary.err;
    const auto configuredReport = json::parse(readOutput(outPath));
    EXPECT_FALSE(configuredReport.contains("summary"));
    EXPECT_EQ(configuredReport.at("entries").at(0).at("MESSAGE"), "Zulu");
}

TEST(CliConfigFileTest, SummaryCanBeSwitchedOnAndOff) {
    TempDir dir;
    const auto path = dir.write("app.log", "2026-01-01 10:00:00 INFO: Message\n");
    const auto config = dir.write("app.json", R"({"exportSettings": {"format": "json", "includeSummary": true}})");
    const auto on = runProgram({path, "--config", config});
    ASSERT_EQ(on.exitCode, 0) << on.err;
    EXPECT_EQ(json::parse(on.out).at("summary").at("count"), 1);
    const auto off = runProgram({path, "--config", config, "--include-summary=false"});
    ASSERT_EQ(off.exitCode, 0) << off.err;
    EXPECT_FALSE(json::parse(off.out).contains("summary"));
}

TEST(CliConfigFileTest, FieldMapsReplaceBuiltInMappingsAndUpdateFileMappings) {
    TempDir dir;
    const auto singleField = dir.write("single.log", "message\n");
    const auto standalone = runProgram({singleField, "--pattern", R"(^(\w+)$)", "--field-map", "1=message",
        "--on-parse-error", "fail", "--text-format", "{message}"});
    ASSERT_EQ(standalone.exitCode, 0) << standalone.err;
    EXPECT_EQ(standalone.out, "message\n");
    const auto builtInPattern = runProgram({dir.write("plain.log", "2026-01-01 10:00:00 INFO: text\n"),
        "--field-map", "3=message", "--text-format", "{level} {message}"});
    ASSERT_EQ(builtInPattern.exitCode, 0) << builtInPattern.err;
    EXPECT_EQ(builtInPattern.out, "UNKNOWN text\n");

    const auto logPath = dir.write("app.log", "ERROR old new\n");
    const auto configPath = dir.write("app.json", R"json({
        "lineParsePattern": "^([A-Z]+) ([a-z]+) ([a-z]+)$",
        "fieldMappings": [{"field": "level", "groupIndex": 1}, {"field": "message", "groupIndex": 2}],
        "exportSettings": {"textFormatString": "{level} {message}"}
    })json");
    const auto updated = runProgram({logPath, "--config", configPath, "--field-map", "3=message",
        "--on-parse-error", "fail"});
    ASSERT_EQ(updated.exitCode, 0) << updated.err;
    EXPECT_EQ(updated.out, "ERROR new\n");

    // The mappings of the file count the groups of its own pattern.
    const auto other = runProgram({logPath, "--config", configPath, "--pattern", R"(^\w+ (\w+) (\w+)$)", "--field-map", "1=host",
        "--field-map", "2=message", "--text-format", "{level} {host} {message}", "--on-parse-error", "fail"});
    ASSERT_EQ(other.exitCode, 0) << other.err;
    EXPECT_EQ(other.out, "UNKNOWN old new\n");
}

TEST(CliConfigFileTest, StructuredFieldTriesFormatsInOrderForEachEntryInBothModes) {
    TempDir dir;
    const auto log = dir.write("pairs.log", "a=1\na:2\na=3 a:4\n");
    for (bool reverse : {false, true}) {
        std::vector<std::string> formats{"(a)=(.)", "  ", "(a):(.)"};
        if (reverse) std::swap(formats.front(), formats.back());
        const json config = {
            {"lineParsePattern", "(.*)"},
            {"fieldMappings", {{{"field", "structured_field"}, {"groupIndex", 1}, {"formats", formats}}}}
        };
        const auto path = dir.write("pairs.json", config.dump());
        for (bool stream : {false, true}) {
            SCOPED_TRACE(::testing::Message() << "reverse=" << reverse << " stream=" << stream);
            std::vector<std::string> args{log, "--config", path, "--format", "ndjson", "--json-fields", "line,a"};
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args);
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, std::string(R"({"LINE_NUMBER":1,"a":"1"})" "\n"
                                              R"({"LINE_NUMBER":2,"a":"2"})" "\n") +
                                  (reverse ? R"({"LINE_NUMBER":3,"a":"4"})" : R"({"LINE_NUMBER":3,"a":"3"})") + "\n");
        }
    }
}

TEST(CliConfigFileTest, BuiltInPatternCanBeAnExplicitOverride) {
    TempDir dir;
    const std::string line = "2026-01-01 10:00:00 INFO: Message\n";
    const auto path = dir.write("app.log", line);
    const auto config = dir.write("app.json", R"({"lineParsePattern": "^custom (.+) ([A-Z]+): (.*)$"})");
    const auto result = runProgram({path, "--config", config, "--pattern",
        std::string(DEFAULT_LOG_REGEX_PATTERN_INTERNAL), "--on-parse-error", "fail"});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, line);
}

TEST(CliConfigFileTest, CaseInsensitiveParsingCoversBothPatterns) {
    TempDir dir;
    const auto config = dir.write("case.json", R"({"caseSensitiveParsing":false,"logEntryStartPattern":"^\\S+ \\S+ [A-Z]+:"})");
    const ProgramOptions input{.input = "2026-01-01 10:00:00 INFO: a\n  more\n2026-01-01 10:00:01 error: b\n"};
    for (const bool stream : {false, true}) {
        std::vector<std::string> args{"-", "--config", config, "--level", "ERROR"};
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args, input);
        EXPECT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "2026-01-01 10:00:01 ERROR: b\n");
    }
}

TEST(CliConfigFileTest, CustomSortPreservesKeySpellingAndCommandLineOverrides) {
    TempDir dir;
    const auto log = dir.write("requests.log",
        "2026-01-01 10:00:00 INFO: tag=a MS=4 custom.MS=10 ms=1\n"
        "2026-01-01 10:00:01 INFO: tag=c MS=5 ms=20\n"
        "2026-01-01 10:00:02 INFO: tag=b MS=6 ms=2\n");
    const auto config = dir.write("custom.json", R"({"exportSettings":{
        "sortBy":"custom.MS","sortOrder":"desc","textFormatString":"{custom.tag}"}})");
    const auto settings = LogAnalyzerSettings::fromFile(config);
    ASSERT_TRUE(settings) << settings.error().front();
    EXPECT_EQ(json::parse(settings->toJson()).at("exportSettings").at("sortBy"), "custom.MS");
    const auto configured = runProgram({log, "--config", config});
    ASSERT_EQ(configured.exitCode, 0) << configured.err;
    EXPECT_EQ(configured.out, "a\nb\nc\n");
    const auto ascending = runProgram({log, "--config", config, "--order", "asc"});
    EXPECT_EQ(ascending.exitCode, 0) << ascending.err;
    EXPECT_EQ(ascending.out, "c\nb\na\n") << ascending.err;
    const auto standard = runProgram({log, "--config", config, "--sort-by", "time"});
    EXPECT_EQ(standard.exitCode, 0) << standard.err;
    EXPECT_EQ(standard.out, "b\nc\na\n") << standard.err;

    const auto byTime = dir.write("standard.json", R"({"exportSettings":{
        "sortBy":"time","sortOrder":"desc","textFormatString":"{custom.tag}"}})");
    const auto custom = runProgram({log, "--config", byTime, "--sort-by", "custom.ms"});
    EXPECT_EQ(custom.exitCode, 0) << custom.err;
    EXPECT_EQ(custom.out, "c\nb\na\n") << custom.err;
    const auto empty = LogAnalyzerSettings::fromJson(R"({"exportSettings":{"sortBy":"custom."}})");
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error(), std::vector<std::string>{
        "Error parsing 'exportSettings': Invalid 'sortBy' value. Use a standard field or custom.KEY."});
}

TEST(CliConfigFileTest, StreamingWarnsOnceForConfiguredSorts) {
    TempDir dir;
    const std::string lines =
        "2026-01-01 10:00:01 INFO: first\n"
        "2026-01-01 10:00:00 INFO: earlier\n";
    const auto log = dir.write("app.log", lines);
    for (const json& settings : {json{{"sortBy", "time"}}, json{{"sortBy", "custom.ms"}}, json{{"sortOrder", "ascending"}},
                                 json{{"sortBy", "TIMESTAMP"}, {"sortOrder", "ASC"}}}) {
        SCOPED_TRACE(settings.dump());
        const auto config = dir.write("app.json", json{{"exportSettings", settings}}.dump());
        const auto result = runProgram({log, "--config", config, "--stream"});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, lines);
        EXPECT_EQ(result.err, "Warning: --sort-by/--order are ignored in --stream mode "
                              "(sorting requires buffering all entries).\n");
    }
}

TEST(CliConfigFileTest, StreamAcceptsConfiguredXmlOnlyForCounts) {
    TempDir dir;
    const ProgramOptions input{.input = "2026-01-01 10:00:00 INFO: ready\n"};
    for (const char* format : {"json", "xml"}) {
        SCOPED_TRACE(format);
        const auto output = dir.write("result", "old results\n");
        const json config = {{"exportSettings", {{"format", format}, {"outputPath", output}}}};
        const auto path = dir.write("config.json", config.dump());
        const auto rows = runProgram({"-", "--stream", "--config", path}, input);
        if (std::string_view(format) == "xml") {
            EXPECT_EQ(rows.exitCode, 1);
            EXPECT_TRUE(rows.err.contains("Streaming mode only supports")) << rows.err;
            EXPECT_EQ(readOutput(output), "old results\n");
        } else {
            EXPECT_EQ(rows.exitCode, 0) << rows.err;
            EXPECT_EQ(json::parse(readOutput(output))["summary"]["count"], 1);
        }

        const auto count = runProgram({"-", "--stream", "--config", path, "--count"}, input);
        EXPECT_EQ(count.exitCode, 0) << count.err;
        EXPECT_EQ(readOutput(output), "1\n");
    }
}

TEST(CliConfigFileTest, JsonIndentBoundaryForEntriesAndStatistics) {
    TempDir dir;
    const auto config = dir.write("export.json", R"({"exportSettings":{"jsonIndent":1024}})");
    const auto stats = (dir.path() / "stats.json").string();
    const ProgramOptions input{.input = "2026-01-01 10:00:00 INFO: first\n2026-01-01 10:00:01 INFO: second\n"};
    const auto result = runProgram({"-", "--config", config, "--format", "json",
                                    "--stats", "unique_messages", "--stats-output", stats}, input);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    const auto document = json::parse(result.out);
    EXPECT_EQ(document.at("entries").at(1).at("MESSAGE"), "second");
    EXPECT_EQ(result.out, document.dump(1024) + '\n');
    const auto output = readOutput(stats);
    const auto report = json::parse(output);
    EXPECT_EQ(report.at("counts").at("first"), 1);
    EXPECT_EQ(output, report.dump(1024) + '\n');

    for (const bool stream : {false, true}) {
        std::vector<std::string> args{"-", "--config", config, "--format", "ndjson"};
        if (stream) args.emplace_back("--stream");
        EXPECT_EQ(std::ranges::count(runProgram(args, input).out, '\n'), 2);
        args.insert(args.end(), {"--json-fields", "message"});
        const auto lines = runProgram(args, input);
        ASSERT_EQ(lines.exitCode, 0) << lines.err;
        EXPECT_EQ(lines.out, R"({"MESSAGE":"first"})" "\n" R"({"MESSAGE":"second"})" "\n");
    }

    const auto tooWide = dir.write("invalid.json", R"({"exportSettings":{"jsonIndent":1025}})");
    const auto rejected = runProgram({"-", "--config", tooWide, "--format", "json"});
    EXPECT_EQ(rejected.exitCode, 1);
    EXPECT_TRUE(rejected.out.empty());
    EXPECT_TRUE(rejected.err.contains("jsonIndent")) << rejected.err;
    EXPECT_TRUE(rejected.err.contains("0 to 1024")) << rejected.err;
}

TEST(CliConfigFileTest, ConfiguredCsvFieldsSeparatorAndHeaderApplyInBothModes) {
    TempDir dir;
    const auto path = dir.write("app.log", "2026-01-01 10:00:00 INFO: Message\n");
    const auto configPath = dir.write("csv.json", R"({
        "exportSettings": {
            "format": "csv", "includeHeader": false, "separator": "|",
            "fieldsToExport": [{"field": "timestamp", "datetimeFormat": "%Y"}, {"field": "message"}]
        }
    })");
    for (const bool stream : {false, true}) {
        std::vector<std::string> args{path, "--config", configPath};
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "2026|Message\n");
        args.insert(args.end(), {"--csv-sep", "/"});
        const auto override = runProgram(args);
        ASSERT_EQ(override.exitCode, 0) << override.err;
        EXPECT_EQ(override.out, "2026/Message\n");
    }
}

TEST(CliConfigFileTest, LiteralZExportsTheSameInstantInUtc) {
    TempDir dir;
    const auto config = dir.write("export.json", R"({
        "exportSettings": {
            "fieldsToExport": [{"field": "timestamp", "datetimeFormat": "%Y-%m-%dT%H:%M:%SZ"}]
        }
    })");
    const ProgramOptions options{.input = "2026-01-01 00:00:00 INFO: midnight\n", .env = {"TZ=Asia/Kathmandu"}};
    for (const char* format : {"csv", "json", "ndjson", "xml"}) {
        SCOPED_TRACE(format);
        const auto result = runProgram({"-", "--config", config, "--format", format}, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_NE(result.out.find("2025-12-31T18:15:00Z"), std::string::npos) << result.out;
    }
}

TEST(CliConfigFileTest, ParserErrorActionIsAppliedAndCanBeOverridden) {
    TempDir dir;
    const auto path = dir.write("bad.log", "invalid line\n2026-01-01 10:00:00 INFO: Valid entry\n");
    const auto configPath = dir.write("parse.json", R"({"parserErrorAction": "fail"})");
    for (const bool stream : {false, true}) {
        std::vector<std::string> args{path, "--config", configPath};
        if (stream) args.emplace_back("--stream");
        const auto failed = runProgram(args);
        ASSERT_FALSE(failed.timedOut);
        EXPECT_EQ(failed.exitCode, 1);
        EXPECT_NE(failed.err.find(path), std::string::npos) << failed.err;
        EXPECT_NE(failed.err.find("Line does not match log pattern"), std::string::npos) << failed.err;

        args.insert(args.end(), {"--on-parse-error", "skip"});
        const auto skipped = runProgram(args);
        ASSERT_EQ(skipped.exitCode, 0) << skipped.err;
        EXPECT_TRUE(skipped.err.empty());
        EXPECT_EQ(skipped.out, "2026-01-01 10:00:00 INFO: Valid entry\n");
    }

    const auto misspelt = runProgram({path, "--config", dir.write("parse.json", R"({"parserErrorAction": "fial"})")});
    EXPECT_EQ(misspelt.exitCode, 1);
    EXPECT_TRUE(misspelt.out.empty());
    EXPECT_NE(misspelt.err.find("Invalid value for 'parserErrorAction': fial"), std::string::npos) << misspelt.err;
}

TEST(CliConfigFileTest, ExpandsStringsInMainAndIncludedFiles) {
    TempDir dir;
    const auto path = dir.write("app.log", "2026-01-01 10:00:00 INFO: Message\n");
    const auto configPath = dir.write("main.json", R"({
        "includes": ["${LA_TEST_INCLUDE}"],
        "exportSettings": {"outputPath": "${LA_TEST_OUTPUT}"}
    })");
    dir.write("nested/output.json", R"({
        "includes": ["$LA_TEST_NESTED"],
        "exportSettings": {"useAnsiColors": true}
    })");
    dir.write("nested/text.json", R"({
        "exportSettings": {"textFormatString": "${LA_TEST_LABEL}$LA_TEST_MISSING [{level}] {message}"}
    })");
    const auto outPath = (dir.path() / "a\"b\\c.txt").string();
    const ProgramOptions options{.env = {"LA_TEST_INCLUDE=nested/output.json", "LA_TEST_NESTED=text.json",
        R"(LA_TEST_LABEL=Quote " and backslash \)", "LA_TEST_MISSING", "LA_TEST_OUTPUT=" + outPath}};
    const auto result = runProgram({path, "--config", configPath}, options);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_TRUE(result.out.empty());
    const auto output = readOutput(outPath);
    EXPECT_TRUE(output.starts_with("Quote \" and backslash \\ [\033[")) << output;
    EXPECT_TRUE(output.ends_with("INFO\033[0m] Message\n")) << output;
    EXPECT_EQ(result.err, "Warning: The environment variable 'LA_TEST_MISSING' in " + configPath + " or a file that it includes is not set. Its value is empty.\n");

    auto blank = options;
    blank.env.push_back("LA_TEST_MISSING=");
    EXPECT_EQ(runProgram({path, "--config", configPath}, blank).err, "");
    // The value stands in front of the error that it causes.
    blank.env.push_back("LA_TEST_OUTPUT");
    EXPECT_TRUE(runProgram({path, "--config", configPath}, blank).err.starts_with("Warning: The environment variable 'LA_TEST_OUTPUT' in "));

    const auto base = dir.write("base.json", R"({"includes": ["${LA_TEST_MISSING}other.json"]})");
    const auto unset = "Warning: The environment variable 'LA_TEST_MISSING' in " + base;
    const auto absent = runProgram({path, "--config", base}, options);
    EXPECT_EQ(absent.exitCode, 1);
    EXPECT_TRUE(absent.err.starts_with(unset + " is not set. Its value is empty.\nConfiguration error in ")) << absent.err;
    dir.write("other.json", "{}");
    EXPECT_EQ(runProgram({path, "--config", base}, options).err, unset + " or a file that it includes is not set. Its value is empty.\n");

    const auto override = runProgram({path, "--config", configPath, "--color", "auto",
        "--text-format", "{message}"}, options);
    ASSERT_EQ(override.exitCode, 0) << override.err;
    EXPECT_EQ(readOutput(outPath), "Message\n");
}

TEST(CliConfigFileTest, ConfigPathsRejectNulButAllowLiteralBackslashU0000) {
    TempDir dir;
    const auto keep = dir.write("keep", "original\n");
    const ProgramOptions options{.env = {"LA_TEST_OUTPUT=" + keep, "LA_TEST_INCLUDE=base"}};
    const auto run = [&](const char* config) {
        return runProgram({"-", "--config", dir.write("config.json", config), "--count"}, options);
    };

    const auto output = run(R"({"exportSettings": {"outputPath": "${LA_TEST_OUTPUT}\u0000.new"}})");
    EXPECT_EQ(output.exitCode, 1);
    EXPECT_TRUE(output.err.contains("outputPath")) << output.err;
    EXPECT_EQ(readOutput(keep), "original\n");

    dir.write("base", "{}");
    const auto include = run(R"({"includes": ["${LA_TEST_INCLUDE}\u0000.json"]})");
    EXPECT_EQ(include.exitCode, 1);
    EXPECT_TRUE(include.err.contains("includes")) << include.err;
    EXPECT_TRUE(include.out.empty());

    dir.write(R"(base\u0000.json)", R"({"exportSettings": {"outputPath": "${LA_TEST_OUTPUT}\\u0000.new"}})");
    const auto literal = run(R"({"includes": ["${LA_TEST_INCLUDE}\\u0000.json"]})");
    ASSERT_EQ(literal.exitCode, 0) << literal.err;
    EXPECT_EQ(readOutput(keep + R"(\u0000.new)"), "0\n");
    EXPECT_EQ(readOutput(keep), "original\n");
}

TEST(CliConfigFileTest, OutputPathFromConfigCannotOverwriteInput) {
    TempDir dir;
    constexpr const char* line = "2026-01-01 10:00:00 INFO: Keep this line\n";
    const auto path = dir.write("app.log", line);
    const json config = {{"exportSettings", {{"outputPath", path}}}};
    const auto result = runProgram({path, "--config", dir.write("config.json", config.dump())});
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_NE(result.err.find("--output cannot overwrite input file"), std::string::npos) << result.err;
    EXPECT_EQ(readOutput(path), line);
}

TEST(CliConfigFileTest, ReadsAConfigurationFromAPipe) {
    TempDir dir;
    const auto logPath = dir.write("app.log", "2026-01-01 10:00:00 INFO: Message\n");
    ProgramOptions options;
    options.input = R"({"exportSettings": {"format": "CSV", "fieldsToExport": [{"field": "MESSAGE"}]}})";
    const auto result = runProgram({logPath, "--config", "/dev/stdin"}, options);
    EXPECT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, "MESSAGE\nMessage\n") << result.err;

    // A log given by mistake can be long: its first error ends the reading.
    const auto refused = runProgram({logPath, "--config", "/dev/stdin"},
                                    {.input = "2026-01-01 10:00:00 INFO: Message\n", .keepStdinOpen = true});
    EXPECT_FALSE(refused.timedOut);
    EXPECT_EQ(refused.exitCode, 1);
}

TEST(CliConfigFileTest, InvalidConfigurationDiagnosticsNameTheFailingFile) {
    TempDir dir;
    const auto logPath = dir.write("app.log", "2026-01-01 10:00:00 INFO: Message\n");
    const auto expectError = [&](const std::string& config, const std::string& file, const std::string& detail) {
        const auto result = runProgram({logPath, "--config", config});
        ASSERT_FALSE(result.timedOut);
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_NE(result.err.find(file), std::string::npos) << result.err;
        EXPECT_NE(result.err.find(detail), std::string::npos) << result.err;
    };

    const auto missing = (dir.path() / "missing.json").string();
    expectError(missing, missing, "does not exist");
    const auto invalid = dir.write("invalid.json", "{");
    expectError(invalid, invalid, "JSON parsing error");
    const auto badIncludes = dir.write("bad-includes.json", R"({"includes": "invalid.json"})");
    expectError(badIncludes, badIncludes, "array of strings");
    const auto badPath = dir.write("bad-path.json", R"({"includes": [42]})");
    expectError(badPath, badPath, "Include path must be a string");

    for (const auto indent : {-4294967294LL, -1LL, 4294967296LL}) {
        const json config = {{"exportSettings", {{"jsonIndent", indent}}}};
        const auto path = dir.write("export.json", config.dump());
        expectError(path, path, "'jsonIndent' must be an integer from 0 to 1024");
    }
    for (const char sep : {'"', '\r', '\n', '\0'}) {
        const json config = {{"exportSettings", {{"format", "csv"}, {"separator", std::string(1, sep)}}}};
        const auto path = dir.write("export.json", config.dump());
        expectError(path, path, "separator");
    }

    const auto array = dir.write("array.json", "[42]");
    expectError(dir.write("include-array.json", R"({"includes": ["array.json"]})"), array, "JSON object");
    expectError(dir.write("include-invalid.json", R"({"includes": ["invalid.json"]})"), invalid, "JSON parsing error");
    expectError(dir.write("include-missing.json", R"({"includes": ["missing.json"]})"), missing, "Failed to resolve include path");
    expectError(dir.path().string(), dir.path().string(), "directory");
    const auto incDot = dir.write("include-dot.json", R"({"includes": ["."]})");
    expectError(incDot, std::filesystem::canonical(dir.path()).string(), "directory");
    const auto incEmpty = dir.write("include-empty.json", R"({"includes": [""]})");
    expectError(incEmpty, incEmpty, "empty");

    const auto incUnset = dir.write("include-unset.json", R"({"includes": ["${LA_TEST_UNSET_INCLUDE}"]})");
    const auto unsetRes = runProgram({logPath, "--config", incUnset}, {.env = {"LA_TEST_UNSET_INCLUDE"}});
    ASSERT_FALSE(unsetRes.timedOut);
    EXPECT_EQ(unsetRes.exitCode, 1);
    EXPECT_NE(unsetRes.err.find(incUnset), std::string::npos) << unsetRes.err;
    EXPECT_NE(unsetRes.err.find("empty"), std::string::npos) << unsetRes.err;
}

TEST(CliConfigFileTest, MisspeltConfigurationKeysFailBeforeExport) {
    TempDir dir;
    const auto path = dir.write("app.log", "2026-01-01 10:00:00 INFO: Message\n");
    const std::pair<const char*, const char*> cases[] = {
        {"filterRule", R"({"filterRule": []})"},
        {"outputFile", R"({"exportSettings": {"outputFile": "out.json"}})"},
        {"casesensitive", R"({"rootFilterExpression": {"condition": {
            "field": "message", "op": "CONTAINS", "value": "message", "casesensitive": true}}})"},
    };
    for (const auto& [key, content] : cases) {
        SCOPED_TRACE(key);
        const auto config = dir.write("config.json", content);
        const auto result = runProgram({path, "--config", config});
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_TRUE(result.out.empty());
        EXPECT_NE(result.err.find(key), std::string::npos) << result.err;
    }

    const auto included = dir.write("base.json", R"({"exportSettings": {"outputFile": null}})");
    const auto config = dir.write("config.json", R"({"includes": ["base.json"]})");
    const auto result = runProgram({path, "--config", config});
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.out.empty());
    EXPECT_NE(result.err.find(included), std::string::npos) << result.err;
    EXPECT_NE(result.err.find("outputFile"), std::string::npos) << result.err;
}

TEST(CliConfigFileTest, MisspeltStatisticParameterFailsBeforeExport) {
    const ProgramOptions options{.input = "2026-01-01 10:00:00 INFO: Message\n"};
    const auto result = runProgram({"-", "--stats", "type=TOP_MESSAGES,topn=5"}, options);
    EXPECT_EQ(result.exitCode, 1);
    EXPECT_TRUE(result.out.empty());
    EXPECT_NE(result.err.find("topn"), std::string::npos) << result.err;
}

TEST(CliConfigFileTest, StatisticShorthandsAndLegacyFlagsStillWork) {
    TempDir dir;
    const auto path = dir.write("app.log",
        "2026-01-01 10:00:00 INFO: First n=1\n"
        "2026-01-01 10:00:01 INFO: First n=1\n"
        "2026-01-01 10:00:02 INFO: Second n=3\n");
    const auto output = (dir.path() / "stats.json").string();
    const auto readReports = [&] {
        std::istringstream lines(readOutput(output));
        auto reports = json::object();
        for (std::string line; std::getline(lines, line);) {
            auto report = json::parse(line);
            const auto name = report.at("name").get<std::string>();
            reports[name] = std::move(report);
        }
        return reports;
    };
    const auto shorthand = runProgram({path, "--stats", "top_messages:1", "--stats", "percentile_stats:n",
        "--stats", "time_bucket_histogram:30", "--stats", "find_gaps:500", "--stats-output", output});
    ASSERT_EQ(shorthand.exitCode, 0) << shorthand.err;
    const auto reports = readReports();
    ASSERT_EQ(reports.size(), 4u);
    EXPECT_EQ(reports.at("top_messages").at("top_n"), 1);
    EXPECT_EQ(reports.at("percentile_stats").at("field"), "n");
    EXPECT_EQ(reports.at("time_bucket_histogram").at("bucket_seconds"), 30);
    EXPECT_EQ(reports.at("gap_detector").at("threshold_ms"), 500);

    std::filesystem::remove(output);
    const auto legacy = runProgram({path, "--stats", "top_messages", "--top-n", "1",
        "--stats", "percentile_stats:n", "--stats-window", "30", "--find-gaps", "500",
        "--stats-output", output});
    ASSERT_EQ(legacy.exitCode, 0) << legacy.err;
    EXPECT_EQ(readReports(), reports);

    std::filesystem::remove(output);
    const auto withoutThreshold = runProgram({path, "--stats", "find_gaps", "--stats-output", output});
    ASSERT_EQ(withoutThreshold.exitCode, 0) << withoutThreshold.err;
    EXPECT_EQ(readReports().at("gap_detector").at("threshold_ms"), 1000);
}

TEST(CliConfigFileTest, PercentileListsAcceptLineEndsInFilesAndOptions) {
    TempDir dir;
    const auto config = dir.write("stats.json", R"({"statisticConfigs":[{"type":"PERCENTILE_STATS",
        "params":{"field":"message","percentiles":"50,\n90\r\n"}}]})");
    const ProgramOptions options{.input = "2026-01-01 10:00:00 INFO: 7\n",
                                 .env = {"HOME=" + dir.path().string(), "TZ=UTC0"}};
    for (const auto& result : {
             runProgram({"-", "--count", "--config", config}, options),
             runProgram({"-", "--count", "--stats", "type=PERCENTILE_STATS,field=message,percentiles=50;90\r"}, options)}) {
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "1\n");
        EXPECT_TRUE(result.err.contains(R"("p50":7.0,"p90":7.0)")) << result.err;
        EXPECT_FALSE(result.err.contains("p95"));
    }
}

TEST(CliConfigFileTest, PercentilesIncludeRatesAndNumericMessagesInBothModes) {
    TempDir dir;
    const auto output = (dir.path() / "reports.json").string();
    const ProgramOptions options{
        .input = "2026-01-01 10:00:00 INFO: rate=5MB/s\n"
                 "2026-01-01 10:00:01 INFO: 42\n"
                 "2026-01-01 10:00:02 INFO: transfer complete\n",
        .env = {"TZ=UTC0"}};
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{"-", "--stats", "percentile_stats:rate", "--stats",
                                      "percentile_stats:message", "--stats-output", output};
        if (stream) args.emplace_back("--stream");
        std::filesystem::remove(output);
        const auto result = runProgram(args, options);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        json rate, message;
        std::ifstream(output) >> rate >> message;
        EXPECT_EQ(rate.at("count"), 1);
        EXPECT_EQ(rate.at("p50"), 5);
        EXPECT_EQ(message.at("count"), 1);
        EXPECT_EQ(message.at("p50"), 42);
    }
}

TEST(CliConfigFileTest, FractionalTimestampsDriveRatesAndGapsInBothModes) {
    TempDir dir;
    const auto config = dir.write("stats.json", R"json({
        "lineParsePattern": "^(\\S+) ([A-Z]+): (.*)$",
        "fieldMappings": [{"field": "timestamp", "groupIndex": 1}, {"field": "level", "groupIndex": 2},
                          {"field": "message", "groupIndex": 3}],
        "statisticConfigs": [{"type": "ENTRY_RATE"}, {"type": "FIND_GAPS", "params": {"threshold_ms": 2}}]
    })json");
    const auto output = (dir.path() / "reports.json").string();
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{"-", "--config", config, "--stats-output", output};
        if (stream) args.emplace_back("--stream");
        for (const bool exact : {false, true}) {
            const std::string input = "2026-01-01T10:00:00.0000Z INFO: start\n2026-01-01T10:00:00.002"
                + std::string(exact ? "0" : "5") + "Z INFO: end\n";
            std::filesystem::remove(output);
            const auto result = runProgram(args, {.input = input, .env = {"TZ=UTC0"}});
            ASSERT_EQ(result.exitCode, 0) << result.err;
            json rate, gaps;
            std::ifstream(output) >> rate >> gaps;
            EXPECT_EQ(rate.at("duration_sec"), 0);
            EXPECT_EQ(rate.at("average_rate_per_sec"), exact ? 1000 : 800);
            EXPECT_EQ(gaps.at("gap_count"), exact ? 0 : 1);
            if (exact) EXPECT_TRUE(gaps.at("gaps").empty());
            else EXPECT_EQ(gaps.at("gaps").at(0).at("duration_ms"), 2.5);
        }
    }
}

TEST(CliConfigFileTest, InvalidFilterValuesFailBeforeTheFirstLine) {
    TempDir dir;
    const auto logPath = dir.write("app.log", "malformed first line\n");
    const auto expectError = [&](const json& config, const char* key, const char* value) {
        const auto path = dir.write("config.json", config.dump());
        const auto result = runProgram({logPath, "--config", path, "--on-parse-error", "fail"}, {.env = {"TZ=UTC"}});
        ASSERT_EQ(result.exitCode, 1) << result.err;
        EXPECT_TRUE(result.out.empty());
        EXPECT_NE(result.err.find(key), std::string::npos) << result.err;
        EXPECT_NE(result.err.find(value), std::string::npos) << result.err;
        EXPECT_EQ(result.err.find("Line does not match"), std::string::npos) << result.err;
    };
    expectError({{"filterRules", {{{"field", "level"}, {"op", "IN"}, {"value", "ERROR,INFO"}}}}},
                "filterRules[0]", "ERROR,INFO");
    expectError({{"filterRules", {{{"field", "level"}, {"op", "NOT_IN"}, {"value", R"(["EROR"])"}}}}},
                "filterRules[0]", "EROR");
    expectError({{"filterRules", {{{"field", "timestamp"}, {"op", "GREATER_THAN"}, {"value", "2026-02-30"}}}}},
                "filterRules[0]", "2026-02-30");
    expectError({{"filterRules", {{{"field", "line"}, {"op", "LTE"}, {"value", 1}}}}}, "filterRules", "'value'. Expected string.");
    expectError({{"filterRules", {{{"field", "level"}, {"op", "EQUALS"}, {"value", {"INFO"}}}}}}, "filterRules", "'value'. Expected string.");
    expectError({{"filterRules", {{{"field", "level"}, {"op", "IN"}}}}}, "filterRules", "Missing required key: 'value'");
    expectError({{"filterRules", {{{"field", "message"}, {"op", "IS_PRESENT"}, {"value", "false"}}}}}, "filterRules[0]", "takes no value");
    expectError({{"filterRules", {{{"field", "level"}, {"op", "EQUALS"}, {"value", "INFO"}, {"caseSensitive", "yes"}}}}},
                "filterRules", "'caseSensitive'. Expected boolean.");
    expectError(json::parse(R"({"rootFilterExpression":{"operator":"AND","operands":[{},
        {"condition":{"field":"message","op":"EQUALS","value_type":"BOOL","value":"maybe"}}
    ]}})"), "/operands[1]/condition/value", "Invalid boolean value: maybe");
    for (const char* type : {"IP_ADDRESS", "VERSION"}) {
        expectError({{"rootFilterExpression", {{"condition", {
            {"field", "message"}, {"op", "EQUALS"}, {"value_type", type}, {"value", "not-an-ip"}
        }}}}}, "rootFilterExpression", "not-an-ip");
    }
}

TEST(CliConfigFileTest, NegativeRegexConditionMatchesExcludeRegexBeforeNodeNegation) {
    TempDir dir;
    const auto path = dir.write("app.log", "2026-01-01 00:00:00 INFO: ok\n2026-01-01 00:00:01 INFO: retry\n");
    const auto excluded = runProgram({path, "--exclude-regex", "^retry$", "--text-format", "{message}"});
    ASSERT_EQ(excluded.exitCode, 0) << excluded.err;
    EXPECT_EQ(excluded.out, "ok\n");

    for (bool negated : {false, true}) {
        const json config = {{"rootFilterExpression", {
            {"condition", {{"field", "message"}, {"op", "NOT_EQUALS"}, {"value", "^retry$"}, {"value_type", "REGEX"}}},
            {"negated", negated}
        }}};
        const auto result = runProgram({path, "--config", dir.write("config.json", config.dump()), "--text-format", "{message}"});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_TRUE(result.err.empty()) << result.err;
        EXPECT_EQ(result.out, negated ? "retry\n" : excluded.out);
    }
}

TEST(CliConfigFileTest, TimestampRulesUseStartTimeFormats) {
    TempDir dir;
    const auto logPath = dir.write("app.log",
        "2026-01-01 00:00:00 INFO: midnight\n"
        "2026-01-01 09:00:00 INFO: morning\n"
        "2026-01-01 10:00:00 ERROR: later\n");
    const std::pair<const char*, const char*> cases[] = {
        {"2026-01-01", "morning\nlater\n"},
        {"2026-01-01T09:00:00Z", "later\n"},
        {"2026-01-01T11:00:00+02:00", "later\n"},
        {"1767258000", "later\n"},
        {"1767258000000", "later\n"},
    };
    for (const auto& [time, expected] : cases) {
        SCOPED_TRACE(time);
        const json config = {{"filterRules", {
            {{"field", "timestamp"}, {"op", "GREATER_THAN"}, {"value", time}},
            {{"field", "level"}, {"op", "IN"}, {"value", R"(["INFO","error"])"}},
        }}};
        const auto result = runProgram({logPath, "--config", dir.write("config.json", config.dump()),
                                        "--text-format", "{message}"}, {.env = {"TZ=UTC"}});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_TRUE(result.err.empty()) << result.err;
        EXPECT_EQ(result.out, expected);
    }
}

TEST(CliConfigFileTest, AutoTimestampConditionAgreesWithExpressionAndStart) {
    TempDir dir;
    const auto path = dir.write("app.log",
        "2025-12-31 23:59:59 INFO: before\n"
        "2026-01-01 00:00:01 INFO: after\n");
    const ProgramOptions options{.env = {"TZ=UTC"}};
    const json bounds[] = {"2026-01-01T00:00:00Z", "2026-01-01T02:00:00+02:00",
                           "2026-01-01 00:00:00", "1767225600", 1767225600};
    for (const auto& bound : bounds) {
        const auto text = bound.is_string() ? bound.get<std::string>() : bound.dump();
        SCOPED_TRACE(bound.dump());
        const json config = {{"rootFilterExpression", {{"condition", {
            {"field", "timestamp"}, {"op", "GTE"}, {"value", bound}
        }}}}};
        const auto loaded = runProgram({path, "--config", dir.write("config.json", config.dump()), "--count"}, options);
        const auto query = runProgram({path, "--expression", "timestamp >= '" + text + "'", "--count"}, options);
        const auto range = runProgram({path, "--start", text, "--count"}, options);
        ASSERT_EQ(loaded.exitCode, 0) << loaded.err;
        ASSERT_EQ(query.exitCode, 0) << query.err;
        ASSERT_EQ(range.exitCode, 0) << range.err;
        EXPECT_TRUE(loaded.err.empty()) << loaded.err;
        EXPECT_EQ(loaded.out, "1\n");
        EXPECT_EQ(loaded.out, query.out);
        EXPECT_EQ(loaded.out, range.out);
    }
}

TEST(CliConfigFileTest, TextRangesRespectCaseSensitivityInBothFilterForms) {
    TempDir dir;
    const auto path = dir.write("app.log", "2026-01-01 00:00:00 INFO: A\n");
    const json flags[] = {nullptr, false, true};
    for (const auto& flag : flags) {
        json condition = {{"field", "message"}, {"op", "LESS_THAN"}, {"value", "a"}};
        if (flag.is_boolean()) condition["caseSensitive"] = flag;
        for (const auto& config : {json{{"filterRules", {condition}}},
                                   json{{"rootFilterExpression", {{"condition", condition}}}}}) {
            SCOPED_TRACE(config.dump());
            const auto result = runProgram({path, "--config", dir.write("config.json", config.dump()), "--count"});
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_TRUE(result.err.empty()) << result.err;
            EXPECT_EQ(result.out, flag == true ? "1\n" : "0\n");
        }
    }
}

TEST(CliConfigFileTest, BothFilterFormsTakeArraysAndPresenceOperatorsWithoutValue) {
    TempDir dir;
    const auto path = dir.write("app.log", R"({"ts":1,"level":"INFO","msg":"7","host":"web"})" "\n"
                                           R"({"ts":2,"level":"ERROR","msg":"\"b\""})" "\n" R"({"ts":3,"level":"DEBUG","msg":"x"})" "\n");
    for (const auto& [condition, expected] : {
             std::pair<std::string, const char*>{R"("field": "level", "op": "IN", "value": ["info", "ERROR"])", "7\n\"b\"\n"},
             {R"("field": "level", "op": "NOT_IN", "value": ["INFO"])", "\"b\"\nx\n"},
             {R"("field": "message", "op": "IN", "value": [7, "\"b\""])", "7\n\"b\"\n"},
             {R"("field": "message", "op": "IN", "value": [])", ""},
             {R"("field": "host", "op": "IS_PRESENT")", "7\n"},
             {R"("field": "host", "op": "IS_NOT_NULL", "value": null)", "7\n"},
             {R"("field": "host", "op": "IS_ABSENT")", "\"b\"\nx\n"},
             {R"("field": "host", "op": "IS_NULL")", "\"b\"\nx\n"}}) {
        for (const auto& config : {R"({"filterRules": [{)" + condition + "}]}", R"({"rootFilterExpression": {"condition": {)" + condition + "}}}"}) {
            SCOPED_TRACE(config);
            const auto result = runProgram({path, "--config", dir.write("config.json", config), "--text-format", "{message}"});
            EXPECT_EQ(result.exitCode, 0);
            EXPECT_EQ(result.err, "");
            EXPECT_EQ(result.out, expected);
        }
    }
}

TEST(CliConfigFileTest, ExplicitStringRangesRunWithoutWarningsInBothModes) {
    TempDir dir;
    const auto path = dir.write("app.log",
        "2026-01-01 00:00:00 INFO: a\n"
        "2026-01-01 00:00:01 INFO: b\n"
        "2026-01-01 00:00:02 INFO: 10\n"
        "2026-01-01 00:00:03 INFO: 2\n");
    const struct { const char* op; const char* bound; const char* expected; } cases[] = {
        {"LESS_THAN", "b", "a\n10\n2\n"},
        {"LESS_THAN_OR_EQUAL", "10", "10\n"},
        {"GREATER_THAN", "10", "a\nb\n2\n"},
        {"GREATER_THAN_OR_EQUAL", "b", "b\n"},
    };
    for (const auto& [op, bound, expected] : cases) {
        SCOPED_TRACE(op);
        const json config = {{"rootFilterExpression", {{"condition", {
            {"field", "message"}, {"op", op}, {"value", bound}, {"value_type", "STRING"}
        }}}}};
        const auto configPath = dir.write("config.json", config.dump());
        for (bool stream : {false, true}) {
            SCOPED_TRACE(stream);
            std::vector<std::string> args{path, "--config", configPath, "--text-format", "{message}"};
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args);
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_TRUE(result.err.empty()) << result.err;
            EXPECT_EQ(result.out, expected);
        }
    }
}

TEST(CliConfigFileTest, WarningAliasesAgreeAcrossLevelFilters) {
    TempDir dir;
    const auto path = dir.write("app.log", "2026-01-01 00:00:00 WARN: retry\n");
    const auto check = [&](const char* option, const std::string& value, const char* expected) {
        SCOPED_TRACE(value);
        const auto result = runProgram({path, option, value, "--count"});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_TRUE(result.err.empty()) << result.err;
        EXPECT_EQ(result.out, expected);
    };
    check("--level", "warn", "1\n");
    check("--expression", "level = warn", "1\n");
    check("--expression", "level equals_i warn", "1\n");
    check("--expression", "level in (warn)", "1\n");
    check("--expression", "level not_equals_i warn", "0\n");

    for (const char* value : {"WARN", "WARNING"}) {
        for (bool inverse : {false, true}) {
            const json condition = {{"field", "level"}, {"op", inverse ? "NOT_EQUALS_I" : "EQUALS_I"}, {"value", value}};
            for (const auto& config : {json{{"filterRules", {condition}}},
                                       json{{"rootFilterExpression", {{"condition", condition}}}}}) {
                SCOPED_TRACE(config.dump());
                check("--config", dir.write("config.json", config.dump()), inverse ? "0\n" : "1\n");
            }
        }
    }
}

TEST(CliConfigFileTest, FilterRuleMatchesOnlyTheMaximumUnsignedId) {
    TempDir dir;
    const auto logPath = dir.write("app.log", "18446744073709551614\n18446744073709551615\n");
    const auto config = dir.write("config.json", R"json({
        "lineParsePattern": "^([0-9]+)$",
        "fieldMappings": [{"field": "id", "groupIndex": 1}],
        "filterRules": [{"field": "id", "op": "EQUALS", "value": "18446744073709551615"}]
    })json");
    const auto result = runProgram({logPath, "--config", config, "--text-format", "{id}"});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_TRUE(result.err.empty()) << result.err;
    EXPECT_EQ(result.out, "18446744073709551615\n");
}

TEST(CliConfigFileTest, TopNIsAFallbackForConfiguredAndCommandLineCollectors) {
    TempDir dir;
    const auto log = dir.write("app.log",
        "2026-01-01 10:00:00 INFO: x\n"
        "2026-01-01 10:00:01 INFO: x\n"
        "2026-01-01 10:00:02 INFO: y\n");
    const auto single = dir.write("single.json", R"({"statisticConfigs":[{"type":"TOP_MESSAGES"}]})");
    const auto mixed = dir.write("mixed.json", R"({"statisticConfigs":[
        {"type":"TOP_MESSAGES"}, {"type":"TOP_MESSAGES","params":{"top_n":"2"}}, {"type":"UNIQUE_MESSAGES"}
    ]})");
    const json first = {{"message", "x"}, {"count", 2}};
    const json second = {{"message", "y"}, {"count", 1}};

    for (const bool stream : {false, true}) {
        const auto reports = [&](std::vector<std::string> args) {
            const auto output = dir.write("stats.json", "");
            args.insert(args.end(), {log, "--top-n", "1", "--stats-output", output});
            if (stream) args.emplace_back("--stream");
            SCOPED_TRACE(::testing::PrintToString(args));
            const auto result = runProgram(args);
            EXPECT_EQ(result.exitCode, 0) << result.err;
            std::istringstream lines(readOutput(output));
            std::vector<json> parsed;
            for (std::string line; std::getline(lines, line);) parsed.push_back(json::parse(line));
            return parsed;
        };
        const auto cli = reports({"--stats", "top_messages"});
        ASSERT_EQ(cli.size(), 1u);
        EXPECT_EQ(cli[0].at("top_n"), 1);
        EXPECT_EQ(cli[0].at("messages"), json::array({first}));
        EXPECT_EQ(reports({"--config", single}), cli);

        const auto combined = reports({"--config", mixed, "--stats", "top_messages:3"});
        ASSERT_EQ(combined.size(), 4u);
        EXPECT_EQ(combined[0], cli[0]);
        EXPECT_EQ(combined[1].at("top_n"), 2);
        EXPECT_EQ(combined[1].at("messages"), json::array({first, second}));
        EXPECT_EQ(combined[2].at("top_n"), 3);
        EXPECT_EQ(combined[3].at("total_unique_messages"), 2);
    }
}

TEST(CliConfigFileTest, PaddedStatisticsFlagsAgreeWithInlineParameters) {
    TempDir dir;
    const auto path = dir.write("app.log",
        "1970-01-01 00:00:00 INFO: first\n"
        "1970-01-01 00:00:09 INFO: first\n"
        "1970-01-01 00:00:10 INFO: second\n");
    const auto output = (dir.path() / "stats.json").string();
    const auto shorthand = runProgram({path, "--stats", "time_bucket_histogram:010",
        "--stats", "find_gaps:010", "--stats", "top_messages:010", "--stats-output", output});
    ASSERT_EQ(shorthand.exitCode, 0) << shorthand.err;
    const auto reports = readOutput(output);
    std::istringstream lines(reports);
    json histogram;
    for (std::string line; std::getline(lines, line);) {
        const auto report = json::parse(line);
        if (report.at("name") == "time_bucket_histogram") histogram = report;
    }
    EXPECT_EQ(histogram.at("bucket_seconds"), 10);
    EXPECT_EQ(histogram.at("buckets"), (json{
        {{"start_time", 0}, {"count", 2}}, {{"start_time", 10}, {"count", 1}}}));

    std::filesystem::remove(output);
    const auto legacy = runProgram({path, "--stats-window", "010", "--find-gaps", "010",
        "--stats", "top_messages", "--top-n", "010", "--stats-output", output});
    ASSERT_EQ(legacy.exitCode, 0) << legacy.err;
    EXPECT_EQ(readOutput(output), reports);
}

TEST(CliConfigFileTest, StatsOutputWritesReportWhenNoEntriesMatchInBothModes) {
    TempDir dir;
    const auto log = dir.write("app.log", "2026-01-01 10:00:00 INFO: hello\n");
    const auto output = (dir.path() / "stats.json").string();
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::filesystem::remove(output);
        std::vector<std::string> args{log, "--level", "ERROR", "--stats", "count_by_level", "--stats-output", output};
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_TRUE(result.out.empty());
        EXPECT_TRUE(result.err.empty()) << result.err;
        const auto report = json::parse(readOutput(output));
        EXPECT_EQ(report.at("name"), "log_level_count");
        EXPECT_EQ(report.at("total_entries"), 0);
        EXPECT_TRUE(report.at("counts").is_object());
        EXPECT_TRUE(report.at("counts").empty());
    }
}

TEST(CliConfigFileTest, StatsIntervalWarnsInBatchAndEmitsCumulativeReportsInStream) {
    TempDir dir;
    const std::string entries =
        "2026-01-01 10:00:00 INFO: one\n"
        "2026-01-01 10:00:01 INFO: two\n"
        "2026-01-01 10:00:02 INFO: three\n"
        "2026-01-01 10:00:03 INFO: four\n"
        "2026-01-01 10:00:04 INFO: five\n";
    const auto log = dir.write("app.log", entries + "2026-01-01 10:00:05 DEBUG: skipped\n");
    const auto output = (dir.path() / "stats.json").string();

    std::filesystem::remove(output);
    const auto batch = runProgram({log, "--level", "INFO", "--stats", "count_by_level",
        "--stats-interval", "2", "--stats-output", output});
    ASSERT_EQ(batch.exitCode, 0) << batch.err;
    EXPECT_EQ(batch.out, entries);
    EXPECT_EQ(batch.err, "Warning: --stats-interval has no effect without --stream mode.\n");
    const auto batchReport = json::parse(readOutput(output));
    EXPECT_EQ(batchReport.at("total_entries"), 5);
    EXPECT_EQ(batchReport.at("counts"), (json{{"INFO", 5}}));

    std::filesystem::remove(output);
    const auto streamed = runProgram({log, "--stream", "--level", "INFO", "--stats", "count_by_level",
        "--stats-interval", "2", "--stats-output", output});
    ASSERT_EQ(streamed.exitCode, 0) << streamed.err;
    EXPECT_EQ(streamed.out, entries);
    std::vector<json> periodic;
    std::istringstream errLines(streamed.err);
    for (std::string line; std::getline(errLines, line);) {
        if (!line.empty()) periodic.push_back(json::parse(line));
    }
    ASSERT_EQ(periodic.size(), 2u) << streamed.err;
    EXPECT_EQ(periodic[0].at("total_entries"), 2);
    EXPECT_EQ(periodic[0].at("counts"), (json{{"INFO", 2}}));
    EXPECT_EQ(periodic[1].at("total_entries"), 4);
    EXPECT_EQ(periodic[1].at("counts"), (json{{"INFO", 4}}));

    const auto finalReport = json::parse(readOutput(output));
    EXPECT_EQ(finalReport.at("total_entries"), 5);
    EXPECT_EQ(finalReport.at("counts"), (json{{"INFO", 5}}));

    // Neither the skipped entry nor its repetition counts towards the interval.
    const auto page = runProgram({"-", "--stream", "--count", "--dedup-field", "req", "--offset", "1", "--limit", "2",
        "--stats", "count_by_level", "--stats-interval", "2", "--stats-output", "-"},
        {.input = "2026-01-01 10:00:00 INFO: req=a\n2026-01-01 10:00:01 ERROR: req=a\n"
                  "2026-01-01 10:00:02 WARNING: req=b\n2026-01-01 10:00:03 FATAL: req=c\n"});
    const std::string report = R"({"counts":{"FATAL":1,"WARNING":1},"name":"log_level_count","total_entries":2})" "\n";
    EXPECT_EQ(page.exitCode, 0) << page.err;
    EXPECT_EQ(page.out, "2\n" + report);
    EXPECT_EQ(page.err, report);
}

TEST(CliConfigFileTest, InvalidNumbersFailBeforeReadingAnOpenPipe) {
    for (const auto& args : {std::vector<std::string>{"-", "--stream", "--limit", " -1"},
                             {"-", "--stream", "--stats-interval", "18446744073709551616"}}) {
        const auto result = runProgram(args, {.keepStdinOpen = true});
        EXPECT_FALSE(result.timedOut);
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_TRUE(result.out.empty());
        EXPECT_NE(result.err.find(args[2]), std::string::npos) << result.err;
    }
}

TEST(CliConfigFileTest, FilterRulesSupportTypedRelationalComparisons) {
    TempDir dir;
    // Every rule excludes at least one line that all other rules keep.
    const auto logPath = dir.write("app.log",
        "2026-01-01 10:00:09 ERROR: msg 1\n"
        "2026-01-01 10:00:09 ERROR: msg 2\n"
        "2026-01-01 10:00:09 TRACE: msg 3\n"
        "2026-01-01 10:00:09 DEBUG: msg 4\n"
        "2026-01-01 10:00:08 ERROR: msg 5\n"
        "2026-01-01 10:00:08 WARNING: msg 6\n"
        "2026-01-01 10:00:08 WARNING: msg 7\n"
        "2026-01-01 10:00:08 WARNING: msg 8\n"
        "2026-01-01 10:00:09 WARNING: msg 9\n"
        "2026-01-01 10:00:10 ERROR: msg 10\n");

    const json orderingConfig = {
        {"filterRules", {
            {{"field", "line_number"}, {"op", "GREATER_THAN"}, {"value", "2"}},
            {{"field", "level"}, {"op", "GREATER_THAN"}, {"value", "TRACE"}},
            {{"field", "level"}, {"op", "NOT_CONTAINS"}, {"value", "DEBUG"}},
            {{"field", "timestamp"}, {"op", "GREATER_THAN_OR_EQUAL"}, {"value", "2026-01-01T10:00:09Z"}},
        }},
        {"exportSettings", {{"textFormatString", "{lineNumber} {level} {message}"}}},
    };
    const auto res = runProgram({logPath, "--config", dir.write("order.json", orderingConfig.dump())},
        {.env = {"TZ=UTC"}});
    ASSERT_FALSE(res.timedOut);
    ASSERT_EQ(res.exitCode, 0) << res.err;
    EXPECT_TRUE(res.err.empty()) << res.err;
    EXPECT_EQ(res.out, "9 WARNING msg 9\n10 ERROR msg 10\n");

    const json idAndAutoConfig = {
        {"lineParsePattern", R"(^(\d+) (\d+) (.*)$)"},
        {"fieldMappings", {
            {{"field", "id"}, {"groupIndex", 1}},
            {{"field", "thread_id"}, {"groupIndex", 2}},
            {{"field", "message"}, {"groupIndex", 3}},
        }},
        {"filterRules", {
            {{"field", "id"}, {"op", "GREATER_THAN"}, {"value", "2"}},
            {{"field", "thread_id"}, {"op", "GREATER_THAN"}, {"value", "2"}},
            {{"field", "message"}, {"op", "CONTAINS"}, {"value", "keep"}},
        }},
        {"exportSettings", {{"textFormatString", "{id} {threadId} {message}"}}},
    };
    const auto typedLog = dir.write("typed.log",
        "2 10 keep low-id\n"
        "10 2 keep low-thread\n"
        "10 10 skip text\n"
        "10 10 keep match\n");
    const auto typedRes = runProgram({typedLog, "--config", dir.write("typed.json", idAndAutoConfig.dump())});
    ASSERT_FALSE(typedRes.timedOut);
    ASSERT_EQ(typedRes.exitCode, 0) << typedRes.err;
    EXPECT_TRUE(typedRes.err.empty()) << typedRes.err;
    EXPECT_EQ(typedRes.out, "10 10 keep match\n");
}

} // namespace
