// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"
#include "analyzer/core.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <sstream>

namespace {

using json = nlohmann::json;

const std::string rawValue = "na\357ve";
const std::string rawMessage = "caf\351 user=" + rawValue;
const std::string logLine = "2026-01-01 10:00:00 INFO: " + rawMessage + '\n';
constexpr auto repairedMessage = "caf\uFFFD user=na\uFFFDve";
constexpr auto repairedValue = "na\uFFFDve";
const ProgramOptions utcOptions{.env = {"TZ=UTC0"}};

TEST(CliEncodingTest, BatchJsonAndXmlReplaceMalformedUtf8) {
    TempDir directory;
    const auto path = directory.write("mixed.log", logLine + "2026-01-01 10:00:01 INFO: next status=ok\n");

    const auto jsonResult = runProgram({path, "--format", "json"}, utcOptions);
    ASSERT_EQ(jsonResult.exitCode, 0) << jsonResult.err;
    const auto entries = json::parse(jsonResult.out).at("entries");
    ASSERT_EQ(entries.size(), 2);
    EXPECT_EQ(entries.at(0).at("MESSAGE"), repairedMessage);
    EXPECT_EQ(entries.at(0).at("user"), repairedValue);
    EXPECT_FALSE(entries.at(0).contains("status"));
    EXPECT_EQ(entries.at(1).at("status"), "ok");
    EXPECT_FALSE(entries.at(1).contains("user"));

    const auto xml = runProgram({path, "--format", "xml"}, utcOptions);
    ASSERT_EQ(xml.exitCode, 0) << xml.err;
    EXPECT_NO_THROW((void)json(xml.out).dump());
    EXPECT_NE(xml.out.find(std::string("<MESSAGE>") + repairedMessage + "</MESSAGE>"), std::string::npos);
    EXPECT_NE(xml.out.find(std::string("<user>") + repairedValue + "</user>"), std::string::npos);
    EXPECT_NE(xml.out.find("<status>ok</status>"), std::string::npos);
    EXPECT_EQ(xml.out.find("<status></status>"), std::string::npos);
    EXPECT_EQ(xml.out.find("<user></user>"), std::string::npos);
}

TEST(CliEncodingTest, NdjsonRepairsUtf8AndCsvAndTextPreserveBytesInBothModes) {
    TempDir directory;
    const auto path = directory.write("mixed.log", logLine);
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{path};
        if (stream) args.emplace_back("--stream");
        args.insert(args.end(), {"--format", "ndjson"});
        const auto ndjson = runProgram(args, utcOptions);
        ASSERT_EQ(ndjson.exitCode, 0) << ndjson.err;
        const auto entry = json::parse(ndjson.out);
        EXPECT_EQ(entry.at("MESSAGE"), repairedMessage);
        EXPECT_EQ(entry.at("user"), repairedValue);

        args.back() = "text";
        const auto text = runProgram(args, utcOptions);
        ASSERT_EQ(text.exitCode, 0) << text.err;
        EXPECT_EQ(text.out, logLine);

        args.back() = "csv";
        args.insert(args.end(), {"--csv-fields", "message,user"});
        const auto csv = runProgram(args, utcOptions);
        ASSERT_EQ(csv.exitCode, 0) << csv.err;
        EXPECT_EQ(csv.out, "MESSAGE,user\n" + rawMessage + ',' + rawValue + '\n');
    }
}

TEST(CliEncodingTest, Utf8KeysDoNotOverwriteAsciiSuffixesInEitherMode) {
    const std::string input = "id=1 用户id=2\nid=9 用户id=1\nid=1 用户id=3 用户id=4\n";
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{"-", "--pattern", "(.*)", "--field-map", "1=msg",
            "--expression", "custom.id = 1", "--format", "ndjson", "--json-fields", "custom.id,custom.用户id"};
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args, {.input = input});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, R"({"custom.id":"1","custom.用户id":"2"})" "\n"
                              R"({"custom.id":"1","custom.用户id":"4"})" "\n");
    }
}

TEST(CliEncodingTest, StructuredFieldsWithRawNulRoundTripInJsonAndNdjson) {
    const std::string number("0\0x", 3);
    const std::string object = std::string("{}") + '\0' + "suffix";
    const std::string input = number + '\n' + object + '\n' + R"({"n":"0\u0000x"})" + '\n';
    for (const auto& [format, stream] : {std::pair{"json", false}, {"ndjson", false}, {"ndjson", true}}) {
        SCOPED_TRACE(::testing::Message() << format << " stream=" << stream);
        std::vector<std::string> args{"-", "--pattern", "(.*)", "--field-map", "1=structured_field:(a)=(.)",
                                      "--format", format, "--json-fields", "structured_field"};
        if (stream) args.emplace_back("--stream");
        const auto result = runProgram(args, {.input = input});
        ASSERT_EQ(result.exitCode, 0) << result.err;
        auto rows = json::array();
        if (std::string_view(format) == "json") {
            rows = json::parse(result.out).at("entries");
        } else {
            std::istringstream output(result.out);
            for (std::string line; std::getline(output, line);) rows.push_back(json::parse(line));
        }
        ASSERT_EQ(rows.size(), 3u);
        EXPECT_EQ(rows.at(0).at("STRUCTURED_FIELD"), number);
        EXPECT_EQ(rows.at(1).at("STRUCTURED_FIELD"), object);
        EXPECT_EQ(rows.at(2).at("STRUCTURED_FIELD").at("n"), number);
    }
}

TEST(CliEncodingTest, StatisticsReplaceMalformedUtf8InBothModes) {
    TempDir directory;
    const auto path = directory.write("mixed.log", logLine);
    const auto statsPath = (directory.path() / "stats.json").string();
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{path, "--stats", "unique_messages"};
        if (stream) args.emplace_back("--stream");
        const auto standardError = runProgram(args, utcOptions);
        ASSERT_EQ(standardError.exitCode, 0) << standardError.err;
        const auto start = standardError.err.find('{');
        ASSERT_NE(start, std::string::npos);
        const auto report = json::parse(standardError.err.substr(start));
        EXPECT_EQ(report.at("counts"), (json{{repairedMessage, 1}}));

        args.insert(args.end(), {"--stats-output", statsPath});
        if (stream) args.insert(args.end(), {"--stats-interval", "1"});
        std::filesystem::remove(statsPath);
        const auto statsFile = runProgram(args, utcOptions);
        ASSERT_EQ(statsFile.exitCode, 0) << statsFile.err;
        std::ifstream file(statsPath);
        ASSERT_TRUE(file.is_open());
        EXPECT_EQ(json::parse(file), report);
        if (stream) EXPECT_EQ(json::parse(statsFile.err), report);
    }

    const auto threePath = directory.write("three.log", logLine + logLine + logLine);
    std::filesystem::remove(statsPath);
    const auto interval = runProgram(
        {threePath, "--stream", "--stats", "unique_messages",
         "--stats-output", statsPath, "--stats-interval", "2"},
        utcOptions);
    ASSERT_EQ(interval.exitCode, 0) << interval.err;
    std::vector<json> periodic;
    std::istringstream errStream(interval.err);
    for (std::string line; std::getline(errStream, line);) {
        if (!line.empty()) periodic.push_back(json::parse(line));
    }
    ASSERT_EQ(periodic.size(), 1u) << interval.err;
    EXPECT_EQ(periodic[0].at("counts"), (json{{repairedMessage, 2}}));
    std::ifstream finalFile(statsPath);
    ASSERT_TRUE(finalFile.is_open());
    EXPECT_EQ(json::parse(finalFile).at("counts"), (json{{repairedMessage, 3}}));
}

TEST(CliEncodingTest, StatisticsCombineMalformedMessagesWithoutChangingText) {
    TempDir directory;
    const std::string input = "2026-01-01 10:00:00 INFO: \xFF\n2026-01-01 10:00:01 INFO: \xFE\n";
    const auto path = directory.write("messages.log", input);
    const auto output = (directory.path() / "stats.json").string();
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{path, "--stats", "unique_messages", "--stats-output", output};
        if (stream) args.insert(args.end(), {"--stream", "--stats-interval", "2"});
        std::filesystem::remove(output);
        const auto result = runProgram(args, utcOptions);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, input);
        const auto report = json::parse(std::ifstream(output));
        EXPECT_EQ(report.at("total_unique_messages"), 1);
        EXPECT_EQ(report.at("counts"), (json{{"\uFFFD", 2}}));
        if (stream) EXPECT_EQ(json::parse(result.err), report);
    }
}

TEST(CliEncodingTest, TopReportsCombineRepairedLabelsWithoutChangingCsv) {
    TempDir directory;
    std::string input;
    std::string csv = "MESSAGE,user\n";
    for (const std::string value : {"\xFF", "\xFF", "\uFFFD", "\uFFFD", "\uFFFD", "a", "a", "a", "a", "\xFE"}) {
        input += "2026-01-01 10:00:00 INFO: user=" + value + '\n';
        csv += "user=" + value + ',' + value + '\n';
    }
    const auto path = directory.write("users.log", input);
    const auto output = (directory.path() / "stats.json").string();
    const auto checkReports = [](std::istream& reports, int count) {
        json messages, fields;
        reports >> messages >> fields;
        EXPECT_EQ(messages.at("messages"), (json{{{"message", "user=\uFFFD"}, {"count", count}}}));
        EXPECT_EQ(fields.at("values"), (json{{{"value", "\uFFFD"}, {"count", count}}}));
    };
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        std::vector<std::string> args{path, "--format", "csv", "--csv-fields", "message,user",
            "--stats", "top_messages:1", "--stats-output", output,
            "--stats", "type=top_n_field_values,target_field=custom,custom_field_key=user,top_n=1"};
        if (stream) args.insert(args.end(), {"--stream", "--stats-interval", "9"});
        std::filesystem::remove(output);
        const auto result = runProgram(args, utcOptions);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, csv);
        std::ifstream finalReports(output);
        checkReports(finalReports, 6);
        if (stream) {
            std::istringstream interval(result.err);
            checkReports(interval, 5);
        }
    }
}

TEST(AnalyzerEncodingTest, LibraryJsonExportReplacesMalformedUtf8) {
    TempDir directory;
    const auto path = directory.write("mixed.log", logLine);
    LogAnalyzer analyzer;
    ASSERT_TRUE(analyzer.loadAndReplace(path, ParserErrorAction::Throw));
    std::stringstream output;
    ASSERT_TRUE(analyzer.exportAsJson(output, filter::FilterExpression{}));
    const auto exported = json::parse(output.str()).at("entries").at(0);
    EXPECT_EQ(exported.at("message"), repairedMessage);
    EXPECT_EQ(exported.at("customFields").at("user"), repairedValue);
}

} // namespace
