// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "run_program.h"
#include "config/settings.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <sys/stat.h>

namespace {

const std::string access = R"(192.168.1.6 - - [29/Dec/2026:13:07:06 +0300] "GET /x?a=b HTTP/1.1" 500 12 "-" "curl/8.0")" "\n";
const std::string syslog = "Dec 29 13:07:05 host sshd[812]: error: kex failed port=22\n";
const std::string pacman = "[2026-12-29T13:07:05+0300] [ALPM] upgraded foo (1.0-1 -> 1.1-1)\n";
const std::string python = "2026-12-29 13:07:05,123 - app.db - ERROR - boom\n";
const std::string json = R"({"time":"2026-12-29T13:07:05Z","level":"error","msg":"boom","code":7})" "\n";
const std::string logfmt = R"(time=2026-12-29T13:07:05Z level=error msg="boom \"now\"" code=7)" "\n";
const std::string builtin = "2026-12-29 13:07:06 WARN: legacy\n";

TEST(CliKnownFormatsTest, DefaultTextKeepsHeadersInMixedFilesAndStreamingStdin) {
    TempDir dir;
    const auto input = pacman + access + json + logfmt + python + builtin;
    const auto output = pacman + access + "2026-12-29 13:07:05 ERROR: boom\n2026-12-29 13:07:05 ERROR: boom \"now\"\n" +
                        python + "2026-12-29 13:07:06 WARNING: legacy\n";
    const auto path = dir.write("mixed.log", input);
    const auto file = runProgram({path}, {.env = {"TZ=UTC"}});
    ASSERT_EQ(file.exitCode, 0) << file.err;
    EXPECT_EQ(file.err, "");
    EXPECT_EQ(file.out, output);
    const auto stream = runProgram({"-", "--stream", "--input-format=AUTO"}, {.input = syslog + input, .env = {"TZ=UTC"}});
    ASSERT_EQ(stream.exitCode, 0) << stream.err;
    EXPECT_EQ(stream.err, "");
    EXPECT_EQ(stream.out, syslog + output);
    const auto raw = runProgram({"-", "--stream", "--text-format", "{raw}"}, {.input = input});
    EXPECT_EQ(raw.exitCode, 0) << raw.err;
    EXPECT_EQ(raw.out, input);
    EXPECT_EQ(raw.err, "");
}

TEST(CliKnownFormatsTest, PaddedLevelsAndPhpKeepTheirOriginalLines) {
    const ProgramOptions input{.input = " INFO 2026-12-29 13:07:05,123 up\n WARN 2026-12-29 13:07:05,124 low\n"
                                        "PHP Fatal error:  Uncaught Error\nPHP Warning:  Missing key\n"};
    const auto raw = runProgram({"-", "--stream"}, input);
    ASSERT_EQ(raw.exitCode, 0) << raw.err;
    EXPECT_EQ(raw.err, "");
    EXPECT_EQ(raw.out, input.input);
    const auto mapped = runProgram({"-", "--level", "ERROR", "--map-level", "Warning=ERROR",
                                    "--text-format", "{module} {message}"}, input);
    ASSERT_EQ(mapped.exitCode, 0) << mapped.err;
    EXPECT_EQ(mapped.out, "PHP Missing key\n");
    const auto text = runProgram({"-", "--input-format", "text", "--on-parse-error", "skip", "--count"}, input);
    EXPECT_EQ(text.exitCode, 0) << text.err;
    EXPECT_EQ(text.out, "0\n");
}

TEST(CliKnownFormatsTest, ExplicitPatternsFieldMapsAndTextInputKeepOneLayout) {
    TempDir dir;
    const auto config = dir.write("custom.json", R"json({"lineParsePattern":"^own (.*)$","fieldMappings":[{"groupIndex":1,"field":"message"}]})json");
    const ProgramOptions input{.input = json + access + syslog + pacman + python + logfmt + "[WARN] disk full\nERROR:root:boom\n"};
    for (const auto& args : std::vector<std::vector<std::string>>{
            {"-", "--input-format", "text"}, {"-", "--pattern", std::string(DEFAULT_LOG_REGEX_PATTERN_INTERNAL)},
            {"-", "--field-map", "3=message"}, {"-", "--config", config, "--input-format", "auto"}}) {
        SCOPED_TRACE(args.back());
        const auto result = runProgram(args, input);
        ASSERT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(countLines(result.err), countLines(input.input));
        EXPECT_TRUE(result.err.contains("Line does not match log pattern:")) << result.err;
    }
}

TEST(CliKnownFormatsTest, StreamNeedsNoNextLineOrEndOfInput) {
    const auto check = [&](const std::string& path, const std::string& input) {
        const auto result = runProgram({path, "--stream", "--limit", "1", "--text-format", "{module} {custom.pid}"},
                                       {.input = input, .keepStdinOpen = true});
        ASSERT_FALSE(result.timedOut);
        EXPECT_EQ(result.exitCode, 0) << result.err;
        EXPECT_EQ(result.out, "sshd 812\n");
    };
    check("-", syslog);
    TempDir dir;
    const auto path = (dir.path() / "live.fifo").string();
    ASSERT_EQ(::mkfifo(path.c_str(), 0600), 0);
    run_program_detail::ScopedFd fifo(::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC));
    ASSERT_TRUE(fifo.valid());
    ASSERT_EQ(::write(fifo.get(), syslog.data(), syslog.size()), static_cast<ssize_t>(syslog.size()));
    check(path, "");
}

TEST(CliKnownFormatsTest, FiltersAndExportsUseTheParsedFields) {
    for (const bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        const auto run = [&](std::vector<std::string> args, std::string input) {
            args.emplace_back("-");
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args, {.input = std::move(input)});
            EXPECT_EQ(result.exitCode, 0) << result.err;
            EXPECT_EQ(result.err, "");
            return result.out;
        };
        EXPECT_EQ(run({"--level", "ERROR"}, pacman + syslog + access), syslog);
        EXPECT_EQ(run({"--expression", "status >= 500"}, access + syslog + pacman), access);
        EXPECT_EQ(run({"--map-level", "=INFO", "--level", "INFO", "--count"}, access + syslog + pacman), "2\n");
        EXPECT_EQ(run({"--text-format", "{lineNumber}|{host}|{module}|{custom.pid}|{level}|{message}|{custom.port}"}, syslog),
                  "1|host|sshd|812|ERROR|kex failed port=22|22\n");
        EXPECT_EQ(run({"--format", "csv", "--csv-fields", "timestamp,host,method,path,status,bytes,user_agent"}, access),
                  "TIMESTAMP,HOST,method,path,status,bytes,user_agent\n2026-12-29 10:07:06,192.168.1.6,GET,/x?a=b,500,12,curl/8.0\n");
        const auto data = nlohmann::json::parse(run({"--format", "json"}, access));
        ASSERT_EQ(data.at("entries").size(), 1u);
        const auto& entry = data.at("entries").at(0);
        EXPECT_EQ(entry.at("status"), "500");
        EXPECT_EQ(entry.at("MESSAGE"), "GET /x?a=b HTTP/1.1");
        EXPECT_FALSE(entry.contains("RAW"));
        EXPECT_FALSE(entry.contains("raw"));
        EXPECT_FALSE(entry.contains("a"));
    }
}

TEST(CliKnownFormatsTest, LevelFiltersUseTheDiagnosticInMixedLayouts) {
    const ProgramOptions input{.input = R"({"ts":1,"level":7,"msg":"sample"})" "\n"
        "2026-12-29 13:07:05.1 UTC [7] user@db ERROR:  denied\n"
        "[29-Dec-2026 13:07:05 UTC] PHP Warning:  no key\n"
        "2026-12-29T13:07:05Z 8 [Warning] slow\n"
        "2026-12-29 13:07:05\terror lost\n"
        "fail: Web.Server[13]\n"
        "Dec 29 13:07:05 host kernel: [12.345] WARNING: CPU: 4\n"
        "Dec 29 13:07:05 host CRON[48]: (alert) CMD (notify)\n", .env = {"TZ=UTC"}};
    const auto result = runProgram({"-", "--stream", "--map-level", "7=DEBUG", "--map-level", "Warning=ERROR",
                                    "--level", "ERROR", "--text-format", "{lineNumber} {message}"}, input);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, "2 denied\n3 no key\n4 slow\n5 lost\n6 Web.Server[13]\n7 [12.345] CPU: 4\n");
    const auto count = runProgram({"-", "--map-level", "7=DEBUG", "--min-level", "WARNING", "--count"}, input);
    EXPECT_EQ(count.exitCode, 0) << count.err;
    EXPECT_EQ(count.err, "");
    EXPECT_EQ(count.out, "6\n");
}

TEST(CliKnownFormatsTest, DedupUsesTheLoggerAndSearchKeepsKernelTags) {
    const auto distinct = runProgram({"-", "--dedup-field", "module", "--text-format", "{threadId} {module} {message}"},
        {.input = "[2026-12-29 13:07:05] [main] app.db ERROR offline\n"
                  "[2026-12-29 13:07:06] [main] app.web ERROR refused\n"
                  "2026-12-29 13:07:07 812 app.db ERROR down\n"});
    ASSERT_EQ(distinct.exitCode, 0) << distinct.err;
    EXPECT_EQ(distinct.err, "");
    EXPECT_EQ(distinct.out, "main app.db offline\nmain app.web refused\n");
    const auto pipes = runProgram({"-", "--stream", "--dedup-field", "module", "--text-format", "{threadId} {module}"},
        {.input = "2026-12-29 13:07:05 main | app.db | INFO ready\n"
                  "2026-12-29 13:07:06 main | app.web | INFO listening\n"
                  "2026-12-29 13:07:07 | shop.db | MainThread | ERROR | timeout\n"
                  "2026-12-29 13:07:08 | shop.rpc | MainThread | ERROR | timeout\n", .env = {"TZ=UTC"}});
    ASSERT_EQ(pipes.exitCode, 0) << pipes.err;
    EXPECT_EQ(pipes.out, "main app.db\nmain app.web\nMainThread shop.db\nMainThread shop.rpc\n");
    const auto firewall = runProgram({"-", "--keyword", "UFW BLOCK", "--count"},
        {.input = "[Tue Dec 29 13:07:05 2026] [UFW BLOCK] IN=eth0\n"});
    ASSERT_EQ(firewall.exitCode, 0) << firewall.err;
    EXPECT_EQ(firewall.out, "1\n");
}

TEST(CliKnownFormatsTest, AccessStatusFilterKeepsTheClientAndUser) {
    const std::string request = R"( [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24 "-" "curl")" "\n";
    const auto result = runProgram({"-", "--stream", "--expression", "status >= 500", "--format", "csv",
                                     "--csv-fields", "host,vhost,user,method,path"},
        {.input = "site.test 192.0.2.9 - Ann - Ops" + request + "site.test:443 192.0.2.8 ident Lee [Ops]" + request +
                  "site.test:443 192.0.2.8 ident -" + request + "192.0.2.8:4711 - Ann Lee" + request +
                  "2026-12-29T13:07:06.123456789Z 192.0.2.8 remote bob" + request +
                  "info - Ana Lee" + request + "2026-12-29T13:07:06Z info - -" + request +
                  "ERR:443 192.0.2.1 - jane" + request +
                  "2026-12-29T13:07:06Z site.test:443 192.0.2.1 remote jane" + request +
                  "203.0.113.3, 192.0.2.4, 10.0.0.7 - -" + request +
                  "Dec 29 13:07:05 host httpd[41]: web ident Ann" + request + "[ERROR] - 192.0.2.8 - bob" + request});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, "HOST,vhost,user,method,path\n192.0.2.9,site.test,Ann - Ops,GET,/old\n"
                          "192.0.2.8,site.test:443,Lee [Ops],GET,/old\n192.0.2.8,site.test:443,\"\",GET,/old\n"
                          "192.0.2.8:4711,\"\",Ann Lee,GET,/old\n192.0.2.8,\"\",bob,GET,/old\n"
                          "info,\"\",Ana Lee,GET,/old\ninfo,\"\",\"\",GET,/old\n"
                          "192.0.2.1,ERR:443,jane,GET,/old\n192.0.2.1,site.test:443,jane,GET,/old\n"
                          "\"203.0.113.3, 192.0.2.4, 10.0.0.7\",\"\",\"\",GET,/old\n");
}

TEST(CliKnownFormatsTest, LevelFilterKeepsErrorsContainingAccessLines) {
    const auto result = runProgram({"-", "--level", "ERROR", "--map-level", "AUDIT=ERROR", "--map-level", "BAD=ERROR",
                                    "--text-format", "{timestamp:%FT%TZ}|{threadId}|{host}|{custom.status}|{message}"},
        {.input = access + "[AUDIT] rejected " + access + "BAD: " + access +
                  "2026-12-29 13:07:05 [main] ERROR upstream said " + access +
                  "2026-12-29T13:07:05+00:00 192.0.2.20 proxy[47]: ERROR: rejected " + access +
                  "2026-12-29T13:07:05+00:00 billing.api - ERROR - " + access +
                  "2026-12-29T13:07:05Z [main] - ERROR - " + access,
         .env = {"TZ=UTC"}});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.err, "");
    const std::string time = "2026-12-29T13:07:05Z|"; // Not the time of the quoted line.
    EXPECT_EQ(result.out, "||||rejected " + access + "||||" + access + time + "main|||upstream said " + access +
                          time + "|192.0.2.20||rejected " + access + time + "|||" + access + time + "main|||" + access);

    const auto mappedIp = runProgram({"-", "--stream", "--map-level", "10.0.0.1=ERROR", "--map-level", "DEAD=ERROR",
                                      "--expression", "status = 500", "--text-format", "{level}|{host}"},
        {.input = R"(10.0.0.1 - - [29/Dec/2026:13:07:06 +0300] "GET / HTTP/1.1" 500 12)" "\n"
                  R"(DEAD:beef::1 joe tom [29/Dec/2026:13:07:06 +0300] "GET / HTTP/1.1" 500 12)" "\n",
         .env = {"TZ=UTC"}});
    ASSERT_EQ(mappedIp.exitCode, 0) << mappedIp.err;
    EXPECT_EQ(mappedIp.err, "");
    EXPECT_EQ(mappedIp.out, "UNKNOWN|10.0.0.1\nUNKNOWN|DEAD:beef::1\n");
}

TEST(CliKnownFormatsTest, SyslogSearchIncludesAttachedMessagesWithAndWithoutAHost) {
    const auto result = runProgram({"-", "--stream", "--keyword", "Failed", "--text-format", "{host}|{module}|{custom.pid}|{message}"},
        {.input = "Dec 29 13:07:05 sshd[81]: Failed password\n"
                  "Dec 29 13:07:05 sshd[82]:Failed password\n"
                  "Dec 29 13:07:05 web sshd[83]:Failed password\n"
                  "2026-12-29T13:07:05+0000 sshd[84]:Failed password\n"});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, "|sshd|81|Failed password\n|sshd|82|Failed password\n"
                          "web|sshd|83|Failed password\n|sshd|84|Failed password\n");
}

TEST(CliKnownFormatsTest, LevelFilterReadsHeadersAfterSyslogTags) {
    const auto result = runProgram({"-", "--stream", "--level", "ERROR", "--text-format", "{module}|{custom.pid}|{threadId}|{message}"},
        {.input = "2026-12-29T13:07:05+0000 billing[321]: [main] ERROR io.acme.Cache - offline\n"
                  "2026-12-29T13:07:06Z worker[82]: | ERROR | timeout\n"
                  "Dec 29 13:07:07 node backup[9]:\terr lost\n"
                  "Dec 29 13:07:08 node backup[9]: ERROR in the text\n"
                  "2026-12-29T13:07:09Z worker[82]: 0 ERROR entries, 7 WARN entries\n"
                  "2026-12-29T13:07:10+00:00 web httpd[9]: - [core:error] offline\n"
                  "2026-12-29T13:07:11Z worker[82]: [main] [ERROR][shop.db] unavailable\n"
                  "2026-12-29T13:07:12Z gunicorn[39]: [2026-12-29 13:07:11 +0000] [39] [ERROR] boot failed\n"
                  "Dec 29 13:07:13 api[12]:[main] ERROR: unavailable\n"
                  "2026-12-29T13:07:14Z kernel[0]: [  73.128201][   T41] [drm] ERROR: link down\n"
                  "Dec 29 13:07:15 mail dovecot[8]: imap-login: Error: handshake failed\n", .env = {"TZ=UTC"}});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, "billing|321|main|io.acme.Cache - offline\n"
                          "worker|82||timeout\n"
                          "backup|9||err lost\n"
                          "httpd|9||- [core:error] offline\n"
                          "worker|82||[main] [ERROR][shop.db] unavailable\n"
                          "gunicorn|39||[2026-12-29 13:07:11 +0000] [39] [ERROR] boot failed\n"
                          "api|12||[main] ERROR: unavailable\n"
                          "dovecot|8||imap-login: Error: handshake failed\n");
}

TEST(CliKnownFormatsTest, PostgresLogAndJoinedPrefixesSurviveFailMode) {
    const std::string whole = "2026-12-29 13:07:05 LOG:  ready\n";
    const auto result = runProgram({"-", "--stream", "--on-parse-error", "fail",
                                    "--text-format", "{threadId}|{module}|{level}|{message}"},
        {.input = whole + "2026-12-29 13:07:05 UTC LOG:  ready\n"
                          "2026-12-29 13:07:05 UTC:10.0.0.3(50332):alice@db:[101]:ERROR:  missing table\n"
                          "2026-12-29 13:07:05 UTC [101] alice@db ERROR:  missing table\n"});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, "||INFO| ready\n||INFO|ready\n101|alice@db|ERROR|missing table\n101|alice@db|ERROR|missing table\n");
    const auto automatic = runProgram({"-", "--count"}, {.input = whole});
    EXPECT_EQ(automatic.exitCode, 0) << automatic.err;
    EXPECT_EQ(automatic.out, "1\n");
    EXPECT_EQ(automatic.err, "");
    const auto text = runProgram({"-", "--input-format", "text", "--text-format", "{level}|{message}"}, {.input = whole});
    EXPECT_EQ(text.exitCode, 0) << text.err;
    EXPECT_EQ(text.out, "UNKNOWN| ready\n");
    EXPECT_TRUE(text.err.contains("Unknown log level: LOG"));
}

TEST(CliKnownFormatsTest, PostgresClientFiltersUseTheAddressAndPort) {
    const ProgramOptions input{.input = "2026-12-29 13:07:05 UTC:10.0.0.3(54321):joe@shop:[7]:ERROR:  port=1\n"
                                        "2026-12-29 13:07:05 UTC::@:[642]:LOG:  checkpoint starting: time\n",
                               .env = {"TZ=UTC"}};
    const auto client = runProgram({"-", "--expression", "host = '10.0.0.3' AND port = 54321",
                                    "--text-format", "{host}|{custom.port}|{threadId}|{module}|{message}"}, input);
    ASSERT_EQ(client.exitCode, 0) << client.err;
    EXPECT_EQ(client.err, "");
    EXPECT_EQ(client.out, "10.0.0.3|54321|7|joe@shop|port=1\n");
    const auto background = runProgram({"-", "--stream", "--level", "INFO",
                                        "--text-format", "{host}|{custom.port}|{threadId}|{module}|{message}"}, input);
    ASSERT_EQ(background.exitCode, 0) << background.err;
    EXPECT_EQ(background.out, "||642||checkpoint starting: time\n");
}

TEST(CliKnownFormatsTest, TerminalHintsUseTheCustomKeysOfEachLayout) {
    const std::string body = R"({"time":1,"level":"INFO","msg":"file=a.go"})" "\n";
    const std::string request = R"(web - - [29/Dec/2026:13:07:06 +0300] "GET /?file=a.go HTTP/1.1" 500 12)" "\n";
    const std::string keys = R"({"time":1,"level":"INFO","msg":"ok","file":"a.go","text":"timeout"})" "\n";
    const std::string top = "ts=1 level=INFO msg=ok text=timeout\n";
    const std::string mixed = syslog + R"({"time":1,"level":"INFO","msg":"ok","ID":99})" "\n";
    for (bool stream : {false, true}) {
        SCOPED_TRACE(stream);
        const auto hint = [&](const std::string& input, const std::string& expression, bool terminal = true) {
            std::vector<std::string> args{"-", "--expression", expression, "--count"};
            if (stream) args.emplace_back("--stream");
            const auto result = runProgram(args, {.input = input, .terminalErrors = terminal});
            EXPECT_EQ(result.exitCode, 0) << result.err;
            return result.err;
        };
        EXPECT_EQ(hint(body + request, "file = a.go"), "");
        EXPECT_TRUE(hint(body + "ts=1 level=INFO msg=\"file=a.go\"\n", "file = a.go").contains("key 'file'"));
        const auto hidden = hint(keys, "file = a.go");
        EXPECT_TRUE(hidden.contains("key 'file'") && hidden.contains("A key NAME")) << hidden;
        for (const std::string op : {"contains", "contains_i", "regex"}) {
            const auto search = "text " + op + " timeout";
            EXPECT_TRUE(hint(keys, search).contains("key 'text'")) << op;
            EXPECT_TRUE(hint(top, search).contains("key 'text'")) << op;
            EXPECT_EQ(hint("ts=1 level=INFO msg=\"text=slow\"\n", search), "") << op;
            EXPECT_TRUE(hint("ts=1 level=INFO msg=\"text=slow\" text=timeout\n", search).contains("key 'text'")) << op;
        }
        EXPECT_TRUE(hint(mixed, "pid = 812").contains("standard field 'id', not for the key 'pid'"));
        EXPECT_EQ(hint(mixed, "pid = 812", false), "");
        EXPECT_EQ(hint(mixed, "pid = 99"), "");
        EXPECT_EQ(hint(mixed, "custom.pid = 812"), "");
    }
    const auto limited = runProgram({"-", "--stream", "--format", "ndjson", "--json-fields", "message",
                                     "--expression", "pid = 812"}, {.input = mixed, .terminalErrors = true});
    EXPECT_EQ(limited.exitCode, 0) << limited.err;
    EXPECT_EQ(limited.out, "");
    EXPECT_TRUE(limited.err.contains("key 'pid'")) << limited.err;
}

TEST(CliKnownFormatsTest, HiddenKeysRemainSeparateFromMessagePairs) {
    const std::string jsonLine = R"({"time":1,"level":"INFO","message":"msg: offline","msg":"offline"})" "\n";
    const std::string search = R"(msg regex "^offline$")";
    for (bool stream : {false, true}) {
        for (bool count : {false, true}) {
            const auto hint = [&](const std::string& input, const std::string& expression, bool explicitJson = false) {
                std::vector<std::string> args{"-", "--expression", expression};
                if (explicitJson) args.emplace_back("--input-format=json");
                if (stream) args.emplace_back("--stream");
                if (count) args.emplace_back("--count");
                const auto result = runProgram(args, {.input = input, .env = {"TZ=UTC0"}, .terminalErrors = true});
                EXPECT_EQ(result.exitCode, 0) << result.err;
                EXPECT_EQ(result.out, count ? "0\n" : "");
                return result.err;
            };
            for (const auto& warning : {hint(jsonLine, search), hint(jsonLine, search, true),
                     hint("ts=1 level=INFO message=\"msg=offline\" msg=offline\n", search)}) {
                EXPECT_EQ(countLines(warning), 1u) << warning;
                EXPECT_TRUE(warning.contains("standard field 'message', not for the key 'msg'")) << warning;
                EXPECT_TRUE(warning.contains("A key NAME")) << warning;
            }
            const auto pid = hint(syslog, "pid = 812");
            EXPECT_EQ(countLines(pid), 1u) << pid;
            EXPECT_TRUE(pid.contains("standard field 'id', not for the key 'pid'")) << pid;
            const std::string pair = "2026-01-01 10:00:00 INFO: msg=offline\n";
            EXPECT_EQ(hint(pair, search), "");
            EXPECT_EQ(hint(pair, search + " and custom.msg = offline"), "");
            EXPECT_EQ(hint(pair, "message not contains offline"), "");
            EXPECT_EQ(hint(pair, "msg not_contains_i OFFLINE"), "");
            EXPECT_EQ(hint("ts=1 level=INFO msg=\"msg=offline\" user=alex\n", search), "");
            EXPECT_TRUE(hint(jsonLine, "host = web").contains("A key NAME"));
        }
    }
}

TEST(CliKnownFormatsTest, ConfiguredTemplateAndKeysApplyWithTheBuiltInPattern) {
    TempDir dir;
    const auto config = dir.write("layout.json", R"({
        "fieldMappings":[{"groupIndex":1,"field":"timestamp","key":"when"},
                         {"groupIndex":2,"field":"level","key":"priority"},
                         {"groupIndex":3,"field":"message","key":"body"}],
        "exportSettings":{"textFormatString":"{level} {module} {message}"}
    })");
    const auto result = runProgram({"-", "--stream", "--config", config, "--map-level", "notice=DEBUG"},
        {.input = R"({"when":1,"priority":"notice","body":"mapped"})" "\n"
                  "when=1 priority=notice msg=test\n" + python + builtin});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, "DEBUG  mapped\nDEBUG  test\nERROR app.db boom\nWARNING  legacy\n");
}

TEST(CliKnownFormatsTest, LogfmtMapsUtf8AndQuotedKeysLikeJson) {
    TempDir dir;
    const auto config = dir.write("keys.json", R"({"fieldMappings":[{"groupIndex":3,"field":"message","key":"正文"}]})");
    const auto result = runProgram({"-", "--config", config, "--text-format", "{message}|{custom.用户}|{custom.request id}"},
        {.input = R"({"ts":1,"lvl":"info","正文":"one"})" "\n"
                  "ts=1 lvl=info 正文=two 用户=小王\n"
                  "ts=1 lvl=info msg=three \"request id\"=72\n"
                  "ts=1 lvl=info msg=old \"正文\"=four\n"});
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, "one||\ntwo|小王|\nthree||72\nfour||\n");
}

TEST(CliKnownFormatsTest, OnlyTheOuterParserReportsJsonErrors) {
    for (const auto line : {json, std::string(" { \"bad\":\n"), std::string("{}\n"),
                            std::string("{\"time\":1,\"level\":\"bogus\",\"msg\":\"x\"}\n")}) {
        SCOPED_TRACE(line);
        for (const std::string action : {"warn", "skip", "fail"}) {
            std::vector<std::string> args{"-", "--on-parse-error", action};
            const ProgramOptions input{.input = "\n" + line};
            const auto automatic = runProgram(args, input);
            args.insert(args.end(), {"--input-format", "json"});
            const auto explicitJson = runProgram(args, input);
            const int expected = action == "fail" && line != json ? 1 : 0;
            EXPECT_EQ(automatic.exitCode, expected);
            EXPECT_EQ(explicitJson.exitCode, expected);
            EXPECT_EQ(automatic.out, explicitJson.out);
            EXPECT_EQ(automatic.err, explicitJson.err);
        }
    }
}

TEST(CliKnownFormatsTest, ContinuationLinesBelongToTheFirstHeader) {
    const ProgramOptions input{.input = python + "  traceback\n    at file:3\n[WARN] retry\n  next=2\n"};
    const std::vector<std::string> start{"-", "--stream", "--multiline-start-pattern", R"(^(2026-|\[WARN\]))"};
    auto result = runProgram(start, input);
    ASSERT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, input.input);
    auto args = start;
    args.insert(args.end(), {"--text-format", "{lineNumber} {level} {message} ({custom.next})"});
    result = runProgram(args, input);
    EXPECT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, "1 ERROR boom\n  traceback\n    at file:3 ()\n4 WARNING retry\n  next=2 (2)\n");
    EXPECT_EQ(result.err, "");
}

TEST(CliKnownFormatsTest, OriginalTextHasTheUsualTerminalControlHandling) {
    const ProgramOptions input{.input = "[INFO] a\033[2Jb\n", .terminalOutput = true};
    const auto result = runProgram({"-", "--color", "never"}, input);
    EXPECT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.out, "[INFO] a^[[2Jb\r\n");
}

TEST(CliKnownFormatsTest, InputAliasesAreNotLevelOptions) {
    for (const auto option : {"--level", "--min-level"}) {
        const auto result = runProgram({"-", option, "NOTICE"}, {.input = "[NOTICE] hello\n"});
        EXPECT_EQ(result.exitCode, 1) << option;
    }
    const auto result = runProgram({"-", "--level", "INFO", "--text-format", "{message}", "--stream"},
        {.input = "2026-12-29 13:07:05 NOTICE: one\n"
                  "{\"time\":1,\"level\":\"information\",\"msg\":\"two\"}\n"
                  "ts=1 lvl=INF msg=three\n[info] four\n"});
    EXPECT_EQ(result.exitCode, 0) << result.err;
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, "one\ntwo\nthree\nfour\n");
}

} // namespace
