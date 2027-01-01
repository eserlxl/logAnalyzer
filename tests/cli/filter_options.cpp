// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"
#include "utils/time.h"

#include <algorithm>
#include <gtest/gtest.h>
#include <limits>
#include <nlohmann/json.hpp>

namespace {

const std::string warningTimeout = "2026-01-01 10:00:00 WARNING: connection timeout\n";
const std::string errorRefused = "2026-01-01 10:00:01 ERROR: connection refused\n";
const std::string infoTimeout = "2026-01-01 10:00:02 INFO: earlier timeout\n";
const std::string warningOther = "2026-01-01 10:00:03 WARNING: closing connection\n";

TEST(CliFilterOptionsTest, CountUsesTheSamePageAndExitCodeWithOrWithoutAnExpression) {
    TempDir dir;
    const auto first = dir.write("first.log", warningOther + errorRefused);
    const auto second = dir.write("second.log", infoTimeout + warningTimeout + errorRefused + errorRefused);
    const ProgramOptions options{.env = {"HOME=" + dir.path().string()}};
    for (bool expression : {false, true}) {
        SCOPED_TRACE(expression);
        std::vector<std::string> args{first, second, "--min-level", "WARNING", "--count", "--exit-code",
                                      "--sort-by", "message", "--limit", "3"};
        if (expression) args.insert(args.end(), {"--expression", "level == WARNING"});
        args.insert(args.end(), {"--offset", "1"});
        auto page = runProgram(args, options);
        EXPECT_EQ(page.exitCode, 0);
        EXPECT_EQ(page.out, expression ? "1\n" : "3\n");
        EXPECT_TRUE(page.err.empty()) << page.err;

        args.back() = std::to_string(std::numeric_limits<size_t>::max());
        auto empty = runProgram(args, options);
        EXPECT_EQ(empty.exitCode, 1);
        EXPECT_EQ(empty.out, "0\n");
        EXPECT_TRUE(empty.err.empty()) << empty.err;
    }

    for (const auto& [offset, exitCode, count] : {std::tuple("1", 0, "1\n"), std::tuple("2", 1, "0\n")}) {
        const auto streamed = runProgram({first, "--stream", "--offset", offset, "--count", "--exit-code"}, options);
        EXPECT_EQ(streamed.exitCode, exitCode) << offset;
        EXPECT_EQ(streamed.out, count);
    }
}

TEST(CliFilterOptionsTest, ExpressionErrorsAreReportedOnlyForEntriesThatPassTheOtherFilters) {
    TempDir dir;
    const auto config = dir.write("filter.json", R"({
        "rootFilterExpression":{"condition":{"field":"n","op":"GREATER_THAN","value_type":"INT","value":"0"}}
    })");
    const auto first = dir.write("later.log",
        "2026-01-01 10:00:02 INFO: n=late\n"
        "2026-01-01 10:00:01 ERROR: n=hidden\n");
    const auto second = dir.write("earlier.log",
        "2026-01-01 10:00:00 INFO: n=early\n"
        "2026-01-01 10:00:03 INFO: n=2\n");
    const auto result = runProgram({first, second, "--config", config, "--level", "INFO",
                                    "--count", "--order", "desc"}, {.env = {"HOME=" + dir.path().string()}});
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.out, "1\n");
    const auto warning = [](const std::string& path, const std::string& value) {
        return "Warning: Failed to evaluate filter for line 1 in " + path +
               ": ConversionError: Field value is not a valid INT: " + value + "\n";
    };
    EXPECT_EQ(result.err, warning(first, "late") + warning(second, "early"));

    const auto printed = runProgram({first, second, "--config", config, "--level", "INFO", "--text-format", "{custom.n}"},
                                    {.env = {"HOME=" + dir.path().string()}});
    EXPECT_EQ(printed.exitCode, 0) << printed.err;
    EXPECT_EQ(printed.out, "2\n");
    EXPECT_EQ(printed.err, result.err);
}

TEST(CliFilterOptionsTest, ExpressionErrorsBeyondTheTenthAreOnlyCounted) {
    TempDir dir;
    const auto config = dir.write("filter.json", R"({
        "rootFilterExpression":{"condition":{"field":"n","op":"GREATER_THAN","value_type":"INT","value":"0"}}
    })");
    std::string lines = "2026-01-01 10:00:00 INFO: n=1\n";
    for (int i = 0; i < 12; ++i) {
        for (bool stream : {false, true}) {
            SCOPED_TRACE(i);
            std::vector<std::string> args{"-", "--config", config, "--count"};
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args, {.input = lines, .env = {"HOME=" + dir.path().string()}});
            EXPECT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, "1\n");
            EXPECT_EQ(std::ranges::count(result.err, '\n'), std::min(i, 11));
            EXPECT_EQ(result.err.contains(" more filter warning(s) suppressed.\n"), i > 10) << result.err;
            if (i > 10) EXPECT_TRUE(result.err.ends_with("Warning: 1 more filter warning(s) suppressed.\n")) << result.err;
        }
        lines += "2026-01-01 10:00:00 INFO: n=-\n";
    }
}

TEST(CliFilterOptionsTest, SavedOrWarnsOnlyWhenNoOperandMatches) {
    TempDir dir;
    const std::string error = "2026-01-01 10:00:00 ERROR: status=-\n";
    const std::string info = "2026-01-01 10:00:01 INFO: status=200\n";
    const std::string warning = "2026-01-01 10:00:02 WARNING: status=502\n";
    const std::string status = R"({"condition":{"field":"status","op":"GREATER_THAN_OR_EQUAL","value_type":"INT","value":500}})";
    const std::string level = R"({"condition":{"field":"level","op":"EQUALS","value":"ERROR"}})";
    for (const auto& operands : {status + "," + level, level + "," + status}) {
        const auto config = dir.write("filter.json",
            R"({"rootFilterExpression":{"operator":"OR","operands":[)" + operands + "]}}");
        for (bool stream : {false, true}) {
            SCOPED_TRACE(operands);
            SCOPED_TRACE(stream);
            std::vector<std::string> args{"-", "--config", config};
            if (stream) args.emplace_back("--stream");
            ProgramOptions options{.input = error + info + warning, .env = {"HOME=" + dir.path().string()}};
            const auto result = runProgram(args, options);
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, error + warning);
            EXPECT_TRUE(result.err.empty()) << result.err;

            options.input = "2026-01-01 10:00:03 INFO: status=-\n";
            const auto unmatched = runProgram(args, options);
            EXPECT_EQ(unmatched.exitCode, 0);
            EXPECT_TRUE(unmatched.out.empty());
            EXPECT_EQ(unmatched.err, "Warning: Failed to evaluate filter for line 1 in stdin: ConversionError: "
                                     "Field value is not a valid INT: -\n");
        }
    }
}

TEST(CliFilterOptionsTest, SavedTypesWarnOnInvalidFieldsAndRejectInvalidRegexOperatorsAtStartup) {
    TempDir dir;
    const auto check = [&](const std::string& type, const std::string& op, const nlohmann::json& value,
                           const std::string& field) {
        SCOPED_TRACE(type);
        const nlohmann::json condition = {{"field", "x"}, {"op", op}, {"value_type", type}, {"value", value}};
        const auto config = dir.write("filter.json", nlohmann::json{{"rootFilterExpression", {{"condition", condition}}}}.dump());
        const ProgramOptions options{.input = "2026-01-01 10:00:00 INFO: x=" + field + "\n",
                                     .env = {"HOME=" + dir.path().string(), "TZ=UTC0"}};
        for (bool stream : {false, true}) {
            SCOPED_TRACE(stream);
            std::vector<std::string> args{"-", "--config", config};
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args, options);
            EXPECT_TRUE(result.out.empty()) << result.out;
            if (type == "REGEX") {
                EXPECT_EQ(result.exitCode, 1);
                EXPECT_NE(result.err.find("STARTS_WITH"), std::string::npos) << result.err;
                EXPECT_NE(result.err.find("REGEX"), std::string::npos) << result.err;
            } else {
                EXPECT_EQ(result.exitCode, 0);
                EXPECT_EQ(result.err, "Warning: Failed to evaluate filter for line 1 in stdin: ConversionError: "
                                      "Field value is not a valid " + type + ": " + field + "\n");
            }
        }
    };
    check("INT", "GREATER_THAN", 1, "1.5");
    check("BOOL", "EQUALS", true, "maybe");
    check("LOG_LEVEL", "EQUALS", "UNKNOWN", "garbage");
    check("REGEX", "STARTS_WITH", "tail", "detail");
}

TEST(CliFilterOptionsTest, SyntaxErrorsNameTheMissingQuotes) {
    const auto error = [](const std::vector<std::string>& expression) {
        std::vector<std::string> args{"app.log", "--expression"};
        args.insert(args.end(), expression.begin(), expression.end());
        const auto result = runProgram(args);
        EXPECT_EQ(result.exitCode, 1);
        return result.err;
    };
    EXPECT_NE(error({"status", "=", "500"}).find("Quote the whole expression, as in 'level = ERROR'."), std::string::npos);
    const auto words = error({"message contains disk full"});
    EXPECT_NE(words.find("A value with spaces needs quotes. At position 22"), std::string::npos) << words;
    for (const std::string expression : {"message contains disk full", "level~ERROR"}) {
        EXPECT_EQ(error({expression}).find("Quote the whole"), std::string::npos) << expression;
    }
}

TEST(CliFilterOptionsTest, InvalidLevelNamesFailBeforeReadingInput) {
    TempDir dir;
    const ProgramOptions options{.input = "malformed first line\n", .env = {"HOME=" + dir.path().string()}};
    const auto check = [&](const std::string& option, const std::string& value) {
        for (bool stream : {false, true}) {
            std::vector<std::string> args{"-", option, value, "--on-parse-error", "fail"};
            if (stream) args.emplace_back("--stream");
            SCOPED_TRACE(::testing::PrintToString(args));
            const auto result = runProgram(args, options);
            EXPECT_EQ(result.exitCode, 1);
            EXPECT_TRUE(result.out.empty());
            EXPECT_NE(result.err.find("Unknown log level: EROR"), std::string::npos) << result.err;
            EXPECT_EQ(result.err.find("line 1"), std::string::npos) << result.err;
        }
    };
    for (const std::string op : {"equals_i", "not_equals_i"}) {
        const nlohmann::json condition = {{"field", "level"}, {"op", op}, {"value", "EROR"}};
        check("--expression", "level " + op + " EROR");
        check("--config", dir.write("rule.json", nlohmann::json{{"filterRules", {condition}}}.dump()));
        check("--config", dir.write("root.json", nlohmann::json{{"rootFilterExpression", {{"condition", condition}}}}.dump()));
    }
}

TEST(CliFilterOptionsTest, SavedCaseInsensitiveComparisonsRespectStringAndRegexTypes) {
    TempDir dir;
    const auto text = dir.write("text.json", R"({"rootFilterExpression":{"condition":{
        "field":"level","op":"NOT_EQUALS_I","value_type":"STRING","value":"foo"
    }}})");
    const auto regex = dir.write("regex.json", R"({"rootFilterExpression":{"condition":{
        "field":"message","op":"NOT_EQUALS_I","value_type":"REGEX","value":"^retry$","caseSensitive":true
    }}})");
    const ProgramOptions options{.input = "2026-01-01 10:00:00 WARNING: RETRY\n", .env = {"HOME=" + dir.path().string()}};
    for (bool stream : {false, true}) {
        std::vector<std::string> args{"-", "--config", text, "--count"};
        if (stream) args.emplace_back("--stream");
        const auto count = runProgram(args, options);
        ASSERT_EQ(count.exitCode, 0) << count.err;
        EXPECT_TRUE(count.err.empty()) << count.err;
        EXPECT_EQ(count.out, "1\n");

        args = {"-", "--config", regex};
        if (stream) args.emplace_back("--stream");
        const auto excluded = runProgram(args, options);
        ASSERT_EQ(excluded.exitCode, 0) << excluded.err;
        EXPECT_TRUE(excluded.err.empty()) << excluded.err;
        EXPECT_TRUE(excluded.out.empty()) << excluded.out;
    }
}

TEST(CliFilterOptionsTest, CountStatisticsDescribeTheSortedPage) {
    TempDir dir;
    const auto path = dir.write("access.log", warningOther + warningTimeout + infoTimeout + errorRefused);
    const auto result = runProgram({path, "--count", "--stats", "count_by_level",
                                    "--min-level", "WARNING", "--offset", "1", "--limit", "1"},
                                   {.env = {"HOME=" + dir.path().string()}});
    EXPECT_EQ(result.exitCode, 0);
    EXPECT_EQ(result.out, "1\n");
    EXPECT_EQ(result.err, "\n--- Statistics ---\n"
                          R"({"counts":{"ERROR":1},"name":"log_level_count","total_entries":1})" "\n");
}

TEST(CliFilterOptionsTest, DocumentedLevelsAndEitherKeyword) {
    TempDir dir;
    const auto path = dir.write("access.log", warningTimeout + errorRefused + infoTimeout + warningOther);
    const auto result = runProgram({path, "--level", "WARNING", "--level", "ERROR",
        "--keyword", "timeout", "--keyword", "refused", "--logic", "OR"});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, warningTimeout + errorRefused);
}

TEST(CliFilterOptionsTest, LevelBoundsApplyToEitherKeyword) {
    TempDir dir;
    const auto path = dir.write("access.log", warningTimeout + errorRefused + infoTimeout + warningOther);
    const auto minimum = runProgram({path, "--min-level", "WARNING",
        "--keyword", "timeout", "--keyword", "refused", "--logic", "OR"});
    ASSERT_EQ(minimum.exitCode, 0) << minimum.err;
    EXPECT_EQ(minimum.out, warningTimeout + errorRefused);

    const auto maximum = runProgram({path, "--max-level", "WARNING",
        "--keyword", "timeout", "--keyword", "refused", "--logic", "OR"});
    ASSERT_EQ(maximum.exitCode, 0) << maximum.err;
    EXPECT_EQ(maximum.out, warningTimeout + infoTimeout);
}

TEST(CliFilterOptionsTest, RangesThatNoEntryCanMatchWarn) {
    TempDir dir;
    const auto path = dir.write("app.log", errorRefused);
    const auto run = [&](std::vector<std::string> args) {
        args.insert(args.begin(), path);
        return runProgram(args);
    };
    for (const auto& args : std::vector<std::vector<std::string>>{
             {"--start", "2026-01-02", "--end", "2026-01-01"},
             {"--start", "2026-01-01", "--end", "2026-01-01"},
             {"--start", "2026-01-01", "--duration", "0s"},
             {"--min-level", "ERROR", "--max-level", "INFO"},
             {"--min-level", "UNKNOWN", "--max-level", "FATAL"}}) {
        SCOPED_TRACE(args[1] + " " + args[3]);
        const auto result = run(args);
        EXPECT_EQ(result.exitCode, 0);
        EXPECT_TRUE(result.out.empty());
        EXPECT_TRUE(result.err.starts_with("Warning: No entry can match: ")) << result.err;
        EXPECT_EQ(countLines(result.err), 1);
    }

    const auto matched = run({"--start", "2026-01-01", "--duration", "1d", "--min-level", "ERROR", "--max-level", "ERROR"});
    EXPECT_EQ(matched.exitCode, 0) << matched.err;
    EXPECT_EQ(matched.out, errorRefused);
    EXPECT_TRUE(matched.err.empty()) << matched.err;
}

TEST(CliFilterOptionsTest, AnEmptyResultNamesTheFieldsThatNoEntryHas) {
    TempDir tmp;
    const std::string lines =
        "2026-01-01 10:00:00 INFO: status=200 host=web-1\n"
        "2026-01-01 10:00:01 INFO: status=404 host=web-2 took=950ms\n"
        "2026-01-01 10:00:02 INFO: status=404 host=web-2 took=1.2s\n";
    const auto config = tmp.write("filter.json",
        R"({"rootFilterExpression": {"condition": {"field":"custom","customField":"statsu","op":"GTE","value":500}}})");
    const auto typed = tmp.write("typed.json",
        R"({"rootFilterExpression": {"condition": {"field":"custom","customField":"took","op":"GTE","value":500,"value_type":"INT"}}})");
    const auto rule = tmp.write("rule.json", R"({"filterRules": [{"field":"host","op":"EQUALS","value":"web-1"}]})");
    const auto prefixed = tmp.write("prefixed.json",
        R"({"rootFilterExpression": {"condition": {"field":"custom.host","op":"EQUALS","value":"web-1"}}})");
    const std::string noStatsu = "Warning: No entry has the field 'statsu' that the filter asks for.\r\n";
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        const auto messages = [&](std::vector<std::string> args, const std::string& input, bool terminal = true) {
            args.push_back("-");
            if (stream) args.push_back("--stream");
            const auto result = runProgram(args, {.input = input, .env = {"HOME=" + tmp.path().string()}, .terminalErrors = terminal});
            EXPECT_EQ(result.exitCode, 0) << result.err;
            return result.err;
        };
        const auto hint = [&](const std::string& expression) { return messages({"--expression", expression}, lines); };
        EXPECT_EQ(hint("statsu >= 500"), noStatsu);
        EXPECT_EQ(hint("statsu >= 500 and statsu < 600"), noStatsu);
        EXPECT_EQ(hint("not (statsu is null)"), noStatsu);
        EXPECT_EQ(hint("!(statsu is absent)"), noStatsu);
        EXPECT_EQ(hint("not (statsu is absent or status = 500)"), noStatsu);
        EXPECT_EQ(hint("not (statsu is present) and status = 500"), "");
        EXPECT_EQ(hint("not not (statsu is absent) and status = 500"), "");
        EXPECT_EQ(hint("not (status is null) and level = ERROR"), "");
        EXPECT_EQ(hint("not (statsu is absent) or status = 200"), "");
        EXPECT_EQ(messages({"--expression", "not (statsu is null)"}, lines, false), "");
        const std::string both = "custom.file is present and custom.custom.file is present";
        const auto missing = hint(both);
        EXPECT_EQ(countLines(missing), 2u) << missing;
        EXPECT_TRUE(missing.contains("field 'custom.file'")) << missing;
        EXPECT_TRUE(missing.contains("field 'custom.custom.file'")) << missing;
        EXPECT_TRUE(messages({"--expression", both}, "2026-01-01 10:00:00 INFO: file=a.go\n").starts_with(
            "Warning: No entry has the field 'custom.custom.file'"));
        EXPECT_TRUE(hint("custom.CUSTOM.file is present").contains("field 'custom.CUSTOM.file'"));
        EXPECT_EQ(messages({"--config", config}, lines), noStatsu);
        const auto failures = messages({"--config", typed}, lines); // They say why already.
        EXPECT_TRUE(failures.contains("Failed to evaluate filter") && !failures.contains("no value of")) << failures;
        for (const auto& [expression, field] : {std::pair{"host = web-1 and status = 200", "host"}, {"thread = 7", "thread_id"}}) {
            EXPECT_EQ(hint(expression), "Warning: No entry has the field '" + std::string(field) + "' that the filter asks for. "
                                        "A pair NAME=VALUE in a message is custom.NAME in --expression.\r\n");
        }
        // A file cannot use the name custom.host, but --expression can, next to the rules of a file.
        for (const auto& [file, field] : {std::pair{rule, "host"}, {prefixed, "custom.host"}}) {
            EXPECT_EQ(messages({"--config", file}, lines),
                      "Warning: No entry has the field '" + std::string(field) + "' that the filter asks for. A pair NAME=VALUE in a message is "
                      "\"field\": \"CUSTOM\", \"customField\": \"NAME\" in rootFilterExpression.\r\n");
        }
        EXPECT_EQ(messages({"--config", rule, "--expression", "status = 200"}, lines), hint("host = web-1"));
        for (const std::string op : {">", "<", ">=", "<="}) {
            EXPECT_EQ(hint("took " + op + " 500"),
                      "Warning: The filter can compare no value of 'took', for example '950ms'.\r\n") << op;
        }
        EXPECT_EQ(messages({"--count", "--expression", "ms > 500"},
                           "2026-01-01 00:00:00 INFO: ms=950ms\n2026-01-01 00:00:00 INFO: ms=10\n"), "");
        EXPECT_EQ(messages({"--count", "--expression", "ms > 500"}, "2026-01-01 00:00:00 INFO: ms=950ms\n"),
                  "Warning: The filter can compare no value of 'ms', for example '950ms'.\r\n");
        EXPECT_EQ(messages({"--expression", "message > 5"}, "2026-01-01 10:00:00 INFO: \x1b[2J" + std::string(300, 'x') + '\n'),
                  "Warning: The filter can compare no value of 'message', for example '\\x1b[2J" + std::string(196, 'x') + "...'.\r\n");
        // The field exists, some entry matches, there is no entry, or nobody watches.
        for (const char* expression : {"status >= 500", "status > 500", "status < 100", "status <= 100", "status > 100 and status < 100", "status = 500", "took = 950", "custom.host contains x",
                                       "statsu >= 500 or status = 200", "statsu is null and status = 404",
                                       "statsu is null and status = 500", "statsu is absent and status = 500",
                                       "not (statsu = 5) and status = 500", "not (statsu = 5 or not (status = 500))"}) {
            EXPECT_EQ(hint(expression), "") << expression;
        }
        EXPECT_EQ(hint("not (status > 1 and not (statsu = 5))"), noStatsu);
        EXPECT_EQ(messages({"--expression", "statsu >= 500"}, ""), "");
        EXPECT_EQ(messages({"--expression", "statsu >= 500"}, lines, false), "");

        const std::vector<std::string> onlyMessages{"--pattern", "^(.*)$", "--field-map", "1=message"};
        const auto messagesOnly = [&](const std::string& option, const std::string& value) {
            auto args = onlyMessages;
            args.insert(args.end(), {option, value});
            return messages(args, lines);
        };
        EXPECT_EQ(messagesOnly("--start", "2026-01-01"), "Warning: No entry has the field 'timestamp' that the filter asks for.\r\n");
        EXPECT_EQ(messagesOnly("--end", "2026-01-02"), "Warning: No entry has the field 'timestamp' that the filter asks for.\r\n");
        const std::string noLevel = "Warning: No entry has the field 'level' that the filter asks for. "
                                    "A pair NAME=VALUE in a message is custom.NAME in --expression.\r\n";
        for (const char* option : {"--level", "--min-level", "--max-level"}) EXPECT_EQ(messagesOnly(option, "INFO"), noLevel);
        EXPECT_EQ(messagesOnly("--level", "UNKNOWN"), "");
        EXPECT_EQ(messagesOnly("--expression", "level = ERROR"), noLevel);
        const std::string unknownLevel = "Warning: No entry has a known level. Use --map-level for other names.\r\n";
        EXPECT_EQ(messages({"--on-parse-error", "skip", "--level", "ERROR"}, "2026-01-01 10:00:00 NOTE: x\n2026-01-01 10:00:00 : x\n"), unknownLevel);
        EXPECT_EQ(messages({"--input-format", "json", "--on-parse-error", "skip", "--level", "ERROR"}, R"({"level":"NOTE"})" "\n{}\n"), unknownLevel);
        for (const char* expression : {"level = UNKNOWN and message = x", "level != ERROR and message = x", "level not in (ERROR) and message = x",
                                       "level is null", "level is absent"}) {
            EXPECT_EQ(messagesOnly("--expression", expression), "") << expression;
        }
        EXPECT_EQ(messages({"--pattern", "^(.*)$", "--field-map", "1=message", "--level", "UNKNOWN", "--keyword", "xyz"}, lines), "");
        EXPECT_EQ(messages({"--level", "ERROR", "--start", "2026-01-01"}, lines), "");

        const auto json = [&](const std::string& expression) {
            return messages({"--input-format", "json", "--expression", expression},
                            R"({"timestamp":"2026-01-01 10:00:00","level":"INFO","message":"x module=a","host":"web"})" "\n");
        };
        EXPECT_EQ(json("custom.host = web"), "Warning: No entry has the field 'custom.host' that the filter asks for.\r\n");
        EXPECT_EQ(json("module = a"), "Warning: No entry has the field 'module' that the filter asks for. "
                                      "A key NAME that fills no standard field is custom.NAME in --expression.\r\n");
        // The reader takes these keys for standard fields, so no entry has them under their own names.
        EXPECT_EQ(json("hostname = web and custom.log.level = INFO"),
                  "Warning: No entry has the field 'hostname' that the filter asks for. In JSON and logfmt, the key 'hostname' is read as 'host'.\r\n"
                  "Warning: No entry has the field 'log.level' that the filter asks for. In JSON and logfmt, the key 'log.level' is read as 'level'.\r\n");
        EXPECT_EQ(messages({"--expression", "hostname = web"}, "ts=1 level=info msg=x hostname=db\n"),
                  "Warning: No entry has the field 'hostname' that the filter asks for. In JSON and logfmt, the key 'hostname' is read as 'host'.\r\n");
        // Without the known layouts, a line is text also when it looks like JSON or logfmt.
        for (const std::vector<std::string>& text : {std::vector<std::string>{"--input-format", "text"}, {"--pattern", "^(.*)$", "--field-map", "1=message"}}) {
            std::vector<std::string> args{"--expression", "hostname = web"};
            args.insert(args.end(), text.begin(), text.end());
            EXPECT_EQ(messages(args, lines), "Warning: No entry has the field 'hostname' that the filter asks for.\r\n");
        }
        EXPECT_EQ(messages({"--input-format", "json", "--field-map", "host=site", "--field-map", "log=message", "--expression", "host = web and custom.log = x"},
                           R"({"timestamp":"2026-01-01 10:00:00","level":"INFO","log":"x","host":"web"})" "\n"),
                  "Warning: No entry has the field 'host' that the filter asks for. A key NAME that fills no standard field is custom.NAME in --expression."
                  " In JSON and logfmt, the key 'host' is read as 'site'.\r\n"
                  "Warning: No entry has the field 'log' that the filter asks for. In JSON and logfmt, the key 'log' is read as 'message'.\r\n");

        // Every entry has a file and a line of its own, in JSON input an ID too, and they hide keys of these names.
        const std::string keys = R"({"timestamp":"2026-01-01 10:00:00","time":"5","level":"INFO","severity":"low","msg":"x","pid":7,"source":"s","file":"a.go"})" "\n"
                                 R"({"timestamp":"2026-01-01 10:00:01","level":"INFO","msg":"x","pid":7,"Filename":"b.go","file":"b.go"})" "\n";
        const std::string pairs = "2026-01-01 10:00:00 INFO: x file=a.go line=12\n";
        const auto hides = [](const std::string& field, const std::string& key, bool isJson) {
            return "Warning: The filter asks for the standard field '" + field + "', not for the key " + key + " of the input. " +
                   (isJson ? "A key NAME that fills no standard field is" : "A pair NAME=VALUE in a message is") + " custom.NAME in --expression.\r\n";
        };
        const std::vector<std::string> readJson{"--input-format", "json", "--expression", "pid = 7 and file = a.go"};
        EXPECT_EQ(messages(readJson, keys), hides("id", "'pid'", true) + hides("source_file", "'Filename' or 'file' or 'source'", true));
        EXPECT_EQ(messages(readJson, keys, false), "");
        EXPECT_EQ(messages(readJson, R"({"timestamp":"2026-01-01 10:00:00","level":"INFO","msg":"pid=7 file=a.go"})" "\n"), "");
        EXPECT_EQ(messages({"--expression", "file = a.go"}, pairs), hides("source_file", "'file'", false));
        EXPECT_EQ(messages({"--expression", "line = 12"}, pairs), hides("line_number", "'line'", false));
        EXPECT_EQ(messages({"--expression", "line = 1"}, pairs), "");
        EXPECT_EQ(messages({"--expression", "msg = 'slow query' or message = x"}, "2026-01-01 10:00:00 INFO: msg=\"slow query\" text=x\n"),
                  hides("message", "'msg' or 'text'", false));
        const std::string logfmtMessageAndKey = "ts=1 level=INFO message=\"msg=down\" text=up\n";
        for (const char* expr : {"msg contains fail or msg = down", "msg = down or msg contains fail"}) {
            EXPECT_EQ(messages({"--count", "--expression", expr}, logfmtMessageAndKey),
                      hides("message", "'msg' or 'text'", true)) << expr;
        }
        EXPECT_EQ(messages({"--count", "--expression", R"(msg regex "^offline$")"},
                           R"({"time":1,"level":"INFO","message":"","msg":"offline"})" "\n"),
                  hides("message", "'msg'", true));
        // The search has seen the pairs of a text message too.
        for (const std::string op : {"contains", "contains_i", "regex"}) {
            const std::vector<std::string> search{"--expression", "msg " + op + " timeout"};
            EXPECT_EQ(messages(search, "2026-01-01 10:00:00 INFO: msg=slow\n"), "") << op;
            EXPECT_EQ(messages({"--input-format", "json", search[0], search[1]},
                               R"({"timestamp":"2026-01-01 10:00:00","level":"INFO","message":"x","text":"timeout"})" "\n"),
                      hides("message", "'text'", true)) << op;
        }
        EXPECT_EQ(messages({"--expression", "msg starts_with slow"}, "2026-01-01 10:00:00 INFO: msg=slow\n"), hides("message", "'msg'", false));
        EXPECT_EQ(messages({"--expression", "file contains a.go"}, pairs), hides("source_file", "'file'", false));
        std::string late;
        for (int i = 1; i < 1000; ++i) late += "2026-01-01 10:00:00 INFO: x\n";
        EXPECT_EQ(messages({"--expression", "file = a.go"}, late + pairs), hides("source_file", "'file'", false));
        EXPECT_EQ(messages({"--count", "--expression", "file = a.go"}, late + pairs + pairs), hides("source_file", "'file'", false));
        EXPECT_EQ(messages({"--count", "--expression", "file = a.go"}, late + infoTimeout + pairs), "");
        EXPECT_EQ(messages({"--input-format", "json", "--expression", "level = ERROR", "--start", "2027-01-01"}, keys), "");

        // The rest was not read.
        std::vector<std::string> stopped{"-", "--on-parse-error", "fail", "--expression", "statsu >= 500"};
        if (stream) stopped.push_back("--stream");
        const auto result = runProgram(stopped, {.input = lines + "broken\n" + lines, .terminalErrors = true});
        EXPECT_EQ(result.exitCode, 1);
        EXPECT_TRUE(result.err.starts_with("Error: ") && !result.err.contains("statsu")) << result.err;
    }
}

TEST(CliFilterOptionsTest, SavedRuleAndCustomFieldWithTheSameNameGetSeparateHints) {
    TempDir dir;
    const auto config = dir.write("host.json", R"({
        "filterRules":[{"field":"host","op":"EQUALS","value":"a"}],
        "rootFilterExpression":{"condition":{"field":"CUSTOM","customField":"host","op":"EQUALS","value":"b"}}
    })");
    const std::string custom = "Warning: No entry has the field 'custom.host' that the filter asks for.\r\n";
    for (bool stream : {false, true}) {
        std::vector<std::string> args{"-", "--config", config};
        if (stream) args.emplace_back("--stream");
        for (bool count : {false, true}) {
            if (count) args.emplace_back("--count");
            const auto hint = [&](const std::string& input) {
                const auto result = runProgram(args, {.input = input, .env = {"HOME=" + dir.path().string()}, .terminalErrors = true});
                EXPECT_EQ(result.exitCode, 0) << result.err;
                EXPECT_EQ(result.out, count ? "0\n" : "");
                return result.err;
            };
            EXPECT_EQ(hint(R"({"time":1,"level":"INFO","message":"ok","host":"a"})" "\n"), custom);
            const auto both = hint(infoTimeout);
            EXPECT_EQ(countLines(both), 2u) << both;
            EXPECT_TRUE(both.contains("field 'host'") && both.contains(custom)) << both;
        }
    }
}

TEST(CliFilterOptionsTest, WarnsOncePerDistinctRegexPattern) {
    const auto result = runProgram({"-", "--count", "--expression",
        R"(message regex "[^]]+" or source regex "[^]]+" or module regex "x[^]]")"}, {.input = infoTimeout});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(countLines(result.err), 2u) << result.err;
    EXPECT_TRUE(result.err.contains("pattern '[^]]+'") && result.err.contains("pattern 'x[^]]'")) << result.err;
}

TEST(CliFilterOptionsTest, PaddedNumericThresholdInQueryAndSettings) {
    TempDir dir;
    const ProgramOptions options{.input = "2026-01-01 10:00:00 INFO: ms=5\n"
                                         "2026-01-01 10:00:01 INFO: ms=50\n"
                                         "2026-01-01 10:00:02 INFO: ms=ok\n",
                                 .env = {"HOME=" + dir.path().string(), "TZ=UTC0"}};
    const auto config = dir.write("filter.json", R"({"rootFilterExpression":{"condition":{
        "field":"ms","op":"GREATER_THAN","value_type":"AUTO","value":" 10 "
    }}})");
    for (const auto& result : {
             runProgram({"-", "--expression", R"(ms > " 10 ")", "--text-format", "{custom.ms}"}, options),
             runProgram({"-", "--config", config, "--stream", "--text-format", "{custom.ms}"}, options)}) {
        EXPECT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "50\n");
        EXPECT_TRUE(result.err.empty()) << result.err;
}
}

TEST(CliFilterOptionsTest, LevelAndTimeHintsDoNotExtractMessagePairs) {
#ifdef __has_feature
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    GTEST_SKIP() << "Sanitizer shadow memory exceeds the data limit";
#endif
#endif
    std::string line = "2026-01-01 10:00:00 INFO: ";
    for (int i = 0; i < 250000; ++i) line += std::to_string(i) + "=x ";
    TempDir dir;
    const auto path = dir.write("wide.log", line + '\n');
    for (bool terminal : {false, true}) {
        const ProgramOptions input{.dataLimit = 20 * 1024 * 1024, .terminalErrors = terminal};
        const auto result = runProgram({path, "--stream", "--count", "--level", "ERROR", "--start", "2027-01-01"}, input);
        EXPECT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "0\n");
        EXPECT_EQ(result.err, "");
    }
}

TEST(CliFilterOptionsTest, OrderingAgainstANumberWithAUnitWarns) {
    const auto messages = [](const std::string& value, const std::string& option = "--expression") {
        const auto result = runProgram({"-", option, value}, {.input = "2026-01-01 10:00:00 INFO: took=950ms\n"});
        EXPECT_EQ(result.exitCode, 0) << result.err;
        return result.err;
    };
    for (const std::string value : {"500ms", "' 500ms'", "' 500ms '", "'\t500ms'", "1.5s", "-3C", "90%", "'10 MB'", "'500µs'", ".5s", "1h30m", "'1h 30m'", "10MB/s", "'20 °C'"}) {
        const auto text = value.starts_with('\'') ? value.substr(1, value.size() - 2) : value;
        for (const std::string op : {">", "<", ">=", "<="}) {
            EXPECT_EQ(messages("took " + op + ' ' + value),
                      "Warning: The filter compares '" + text + "' as text, letter by letter, not as a number.\n");
        }
        EXPECT_EQ(messages("took > " + value + " or wait > " + value), messages("took > " + value)); // Once for each value
        EXPECT_EQ(messages("took = " + value + " or took != " + value + " or took contains " + value), "");
    }
    for (const char* expression : {"took > 500", "took > ' 500'", "took > '   '", "took > 1e5", "took > 1.2.3", "took > v1.2.3", "took > ms", "took > 2026-12",
                                   "took > 10.0.0.1", "took > 20260103T100000Z", "took > ' 20260103T100000Z'", "timestamp > 2026-01-01", "level > INFO"}) {
        EXPECT_EQ(messages(expression), "") << expression;
    }
    TempDir tmp;
    EXPECT_EQ(messages(tmp.write("text.json", R"({"rootFilterExpression": {"condition":
        {"field":"custom","customField":"took","op":"GTE","value":"500ms","value_type":"STRING"}}})"), "--config"), ""); // Text is meant
}

TEST(CliFilterOptionsTest, OrWithoutMessageFiltersKeepsEligibleEntries) {
    TempDir dir;
    const auto contents = warningTimeout + errorRefused + infoTimeout + warningOther;
    const auto path = dir.write("access.log", contents);
    const auto all = runProgram({path, "--logic", "OR"});
    ASSERT_EQ(all.exitCode, 0) << all.err;
    EXPECT_EQ(all.out, contents);

    const auto warnings = runProgram({path, "--level", "WARNING", "--logic", "OR"});
    ASSERT_EQ(warnings.exitCode, 0) << warnings.err;
    EXPECT_EQ(warnings.out, warningTimeout + warningOther);
}

TEST(CliFilterOptionsTest, KeywordsAndRegexShareTheSelectedOperator) {
    TempDir dir;
    const std::string warningBoth = "2026-01-01 10:00:04 WARNING: timeout and retry 4\n";
    const std::string warningRegex = "2026-01-01 10:00:05 WARNING: retry 3\n";
    const auto path = dir.write("access.log", warningTimeout + errorRefused + infoTimeout + warningOther +
        warningBoth + warningRegex);
    const auto either = runProgram({path, "--level", "WARNING", "--keyword", "timeout",
        "--regex", R"(retry \d$)", "--logic", "OR"});
    ASSERT_EQ(either.exitCode, 0) << either.err;
    EXPECT_EQ(either.out, warningTimeout + warningBoth + warningRegex);

    const auto both = runProgram({path, "--level", "WARNING", "--keyword", "timeout",
        "--regex", R"(retry \d$)", "--logic", "AND"});
    ASSERT_EQ(both.exitCode, 0) << both.err;
    EXPECT_EQ(both.out, warningBoth);
}

TEST(CliFilterOptionsTest, DefaultLogicIsAndInBothModes) {
    TempDir dir;
    const std::string onlyAlpha = "2026-01-01 10:00:00 INFO: alpha\n";
    const std::string onlyBeta = "2026-01-01 10:00:01 INFO: beta\n";
    const std::string bothKeywords = "2026-01-01 10:00:02 INFO: alpha beta\n";
    const std::string onlyRegex = "2026-01-01 10:00:03 INFO: retry 3\n";
    const std::string keywordAndRegex = "2026-01-01 10:00:04 INFO: alpha retry 4\n";
    const auto path = dir.write("access.log", onlyAlpha + onlyBeta + bothKeywords + onlyRegex + keywordAndRegex);

    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> keywords{path, "--keyword", "alpha", "--keyword", "beta"};
        std::vector<std::string> mixed{path, "--keyword", "alpha", "--regex", R"(retry \d$)"};
        if (stream) {
            keywords.emplace_back("--stream");
            mixed.emplace_back("--stream");
        }
        const auto kwResult = runProgram(keywords);
        ASSERT_EQ(kwResult.exitCode, 0) << kwResult.err;
        EXPECT_TRUE(kwResult.err.empty()) << kwResult.err;
        EXPECT_EQ(kwResult.out, bothKeywords);

        const auto mixedResult = runProgram(mixed);
        ASSERT_EQ(mixedResult.exitCode, 0) << mixedResult.err;
        EXPECT_TRUE(mixedResult.err.empty()) << mixedResult.err;
        EXPECT_EQ(mixedResult.out, keywordAndRegex);
    }
}

TEST(CliFilterOptionsTest, BracketedPatternsAndKeywordsStayIntact) {
    const std::string digit = "2026-01-01 10:00:00 INFO: 7\n";
    const std::string tag = "2026-01-01 10:00:01 INFO: [a,b]\n";
    const std::string plain = "2026-01-01 10:00:02 INFO: a,b\n";
    const ProgramOptions input{.input = digit + tag + plain};

    for (const bool stream : {false, true}) {
        const auto check = [&](std::vector<std::string> args, const std::string& expected) {
            if (stream) args.emplace_back("--stream");
            SCOPED_TRACE(::testing::PrintToString(args));
            const auto result = runProgram(args, input);
            ASSERT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.out, expected);
        };
        check({"-", "--regex", "([0-9])"}, digit);
        check({"-", "--regex", "[0-9]"}, digit);
        check({"-", "--regex=[0-9]", "--count", "--exit-code"}, "1\n");
        check({"-", "--exclude-regex=[0-9]"}, tag + plain);
        check({"-", "--keyword=[a,b]"}, tag);
        check({"-", "--exclude-keyword", "[a,b]"}, digit + plain);
    }
}

TEST(CliFilterOptionsTest, CaseSensitiveAppliesToRegexAndKeywordOptions) {
    TempDir dir;
    const std::string uppercase = "2026-01-01 10:00:00 ERROR: Timeout retry\n";
    const std::string lowercase = "2026-01-01 10:00:01 ERROR: timeout retry\n";
    const std::string uppercaseExclusion = "2026-01-01 10:00:02 ERROR: timeout Ignore\n";
    const std::string lowercaseExclusion = "2026-01-01 10:00:03 ERROR: timeout ignore\n";
    const auto path = dir.write("access.log", uppercase + lowercase + uppercaseExclusion + lowercaseExclusion);
    for (std::vector<std::string> args : {std::vector<std::string>{path, "--regex", "^timeout", "--exclude-regex", "Ignore$"},
                                          {path, "--keyword", "timeout", "--exclude-keyword", "Ignore"}}) {
        SCOPED_TRACE(args[1]);
        const auto insensitive = runProgram(args);
        ASSERT_EQ(insensitive.exitCode, 0) << insensitive.err;
        EXPECT_EQ(insensitive.out, uppercase + lowercase);

        args.emplace_back("--case-sensitive");
        const auto sensitive = runProgram(args);
        ASSERT_EQ(sensitive.exitCode, 0) << sensitive.err;
        EXPECT_EQ(sensitive.out, lowercase + lowercaseExclusion);
    }
}

TEST(CliFilterOptionsTest, SinceAndDurationBoundTheMessageMatches) {
    using namespace std::chrono_literals;

    TempDir dir;
    const auto now = std::chrono::system_clock::now();
    const auto early = Utils::format_utc(now - 135min, "%Y-%m-%d %H:%M:%S") + " INFO: Early timeout\n";
    const auto within = Utils::format_utc(now - 105min, "%Y-%m-%d %H:%M:%S") + " INFO: Connection refused\n";
    const auto muted = Utils::format_utc(now - 100min, "%Y-%m-%d %H:%M:%S") + " INFO: Muted timeout\n";
    const auto late = Utils::format_utc(now - 75min, "%Y-%m-%d %H:%M:%S") + " INFO: Late timeout\n";
    const auto path = dir.write("access.log", early + within + muted + late);

    const auto result = runProgram({path, "--since", "2h", "--duration", "30m", "--logic", "OR",
        "--keyword", "timeout", "--keyword", "refused", "--exclude-keyword", "muted"});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, within);
}

TEST(CliFilterOptionsTest, EveryExclusionDropsLinesOnItsOwn) {
    const auto line = [](const std::string& message) { return "2026-01-01 00:00:00 INFO: " + message + "\n"; };
    const auto result = runProgram({"-", "--exclude-keyword", "cache", "--exclude-keyword", "ping", "--exclude-regex", "^GET /static"},
                                   {.input = line("cache hit") + line("login ok") + line("ping") + line("GET /static/a.css") + line("GET /cart")});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, line("login ok") + line("GET /cart"));
}

} // namespace
