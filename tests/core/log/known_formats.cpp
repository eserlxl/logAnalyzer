// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "core/log/json_parser.h"
#include "core/log/known_formats.h"
#include "core/log/regex_parser_factory.h"
#include "utils/time.h"
#include <gtest/gtest.h>
#include <array>
#include <chrono>
#include <clocale>
#include <cstdlib>
#include <random>
#include <sstream>

namespace {

using namespace std::chrono;
using namespace std::string_view_literals;
using enum LogLevel;

constexpr auto base = sys_days{2026y/December/29} + 13h + 7min + 5s;
constexpr auto unknownLevel = "2026-12-29 13:07:05 FOO: boom"sv;
constexpr std::string_view unknown[]{
    "hello world", "Got ERROR from server", "    at com.foo.Bar(Foo.java:12)", "Traceback (most recent call last):",
    "2026-13-45 13:07:05 x", "Error opening file", "12:34:56 message", "{not json}", "foo=bar baz", "a=b msg=c", R"(""=1 level=info msg=ok)",
    "Note: read this", "[System] tray", "LOG: rotated", "[unknown] boom", "unknown: no file", "<error>text</error>", "(warn)ing: text", "warn:low",
    "fail: no route", "fail: Hosting[bad]", "dbug: [1]", "trce: Web[0", "DPANIC: text",
    "  ERROR: detail", "  WARN details", "  [WARN] detail", " WARN 2026-02-29 13:07:05,123 low", "  2026-12-29 13:07:05 INFO up",
    "PHP Request:  open", "PHP Warning about keys", "  PHP Fatal error:  indented",
    "2026-02-30 13:07:0529-Dec-2026 13:07:05 x", "web-1  | 10.0.0.1 - - [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 12",
    "h - - [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" ok 12",
    "13:07:05.123 [main] ERROR com.example.Proxy - failed: 192.0.2.8 - bob [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
    "ERRO[0042] upstream 192.0.2.8 - [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
    "192.0.2.1 nginx: 192.0.2.8 - - [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48"};

struct Example {
    std::string_view line;
    std::optional<system_clock::time_point> timestamp;
    LogLevel level;
    std::string_view message;
    std::string_view module = {}, host = {}, thread = {};
    std::map<std::string, std::string> fields = {};
    bool original = true;
};

std::vector<Example> examples() {
    // The year changes near New Year. Compare with the configured syslog format.
    const auto dec29 = Utils::parseTimeWithFormats("Dec 29 13:07:05", {"%b %d %H:%M:%S"}).value();
    const auto dec9 = Utils::parseTimeWithFormats("Dec  9 03:04:05", {"%b %d %H:%M:%S"}).value();
    return {
        {"Dec 29 13:07:05 2024 : ann : TTY=pts/0 ; USER=root", sys_days{2024y/12/29} + 13h + 7min + 5s, UNKNOWN, "ann : TTY=pts/0 ; USER=root", "", "", "",
         {{"TTY", "pts/0"}, {"USER", "root"}}},
        {"Dec 29 13:07:05 2024 app: x", dec29, UNKNOWN, "x", "app", "2024"},
        {"Dec 29 13:07:05 : ann : TTY=pts/0 ; USER=root", dec29, UNKNOWN, "ann : TTY=pts/0 ; USER=root", "", "", "", {{"TTY", "pts/0"}, {"USER", "root"}}},
        {"Dec 29 13:07:05: Starting backup", dec29, UNKNOWN, "Starting backup"},
        {"Dec 29 13:07:05 UTC Starting backup", Utils::parseTimeWithFormats("Dec 29 13:07:05 UTC", {"%b %d %H:%M:%S %Z"}).value(), UNKNOWN, "Starting backup"},
        {"Dec 29 13:07:05 --- last message repeated 2 times ---", dec29, UNKNOWN, "--- last message repeated 2 times ---"},
        {"Dec 29 13:07:05 -- MARK --", dec29, UNKNOWN, "-- MARK --"},
        {"Dec 29 13:07:05 host -- MARK --", dec29, UNKNOWN, "-- MARK --", "", "host"},
        {"Dec 29 13:07:05 fw1 : %ASA-6-302013: Built", dec29, UNKNOWN, ": %ASA-6-302013: Built", "", "fw1"},
        {"Dec 29 13:07:05: %SYS-5-CONFIG_I: Configured", dec29, UNKNOWN, "Configured", "%SYS-5-CONFIG_I"},
        {"Dec 29 13:07:05 - host app[7]: x", dec29, UNKNOWN, "x", "app", "host", "", {{"pid", "7"}}},
        {"Dec 29 13:07:05 host launchd[1] (mdworker[8]): Exited", dec29, UNKNOWN, "(mdworker[8]): Exited", "launchd", "host", "", {{"pid", "1"}}},
        {"Dec 29 13:07:05 host launchd[1] (mdworker) exited", dec29, UNKNOWN, "launchd[1] (mdworker) exited", "", "host"},
        {"Dec 29 13:07:05 host launchd[1] of (mdworker): x", dec29, UNKNOWN, "launchd[1] of (mdworker): x", "", "host"},
        {"Dec 29 13:07:05 host launchd[12 (mdworker): x", dec29, UNKNOWN, "launchd[12 (mdworker): x", "", "host"},
        {"Dec 29 13:07:05 2024 ::1 connected", dec29, UNKNOWN, "::1 connected", "", "2024"},
        {"{\"time\":\"2026-12-29T13:07:05Z\",\"level\":\"error\",\"msg\":\"boom\",\"code\":7}",
         base, ERROR, "boom", "", "", "", {{"code", "7"}}, false},
        {"192.168.1.6 - - [29/Dec/2026:13:07:06 +0300] \"GET /x?a=b HTTP/1.1\" 500 12 \"-\" \"curl/8.0\"",
         base - 3h + 1s, UNKNOWN, "GET /x?a=b HTTP/1.1", "", "192.168.1.6", "",
         {{"method", "GET"}, {"path", "/x?a=b"}, {"status", "500"}, {"bytes", "12"}, {"user_agent", "curl/8.0"}}},
        {"::1 - frank miller [10/Oct/2026:13:55:36 -0700] \"GET /a.gif HTTP/1.0\" 200 -",
         sys_days{2026y/October/10} + 20h + 55min + 36s, UNKNOWN, "GET /a.gif HTTP/1.0", "", "::1", "",
         {{"method", "GET"}, {"path", "/a.gif"}, {"status", "200"}, {"user", "frank miller"}}},
        // A visitor can choose any user name.
        {R"(192.0.2.8 - Ann [29/Dec/2026:13:07:04 +0000] \"GET / HTTP/1.1\" 200 1 [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24)",
         base, UNKNOWN, "GET /old", "", "192.0.2.8", "",
         {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"bytes", "24"}, {"user", R"(Ann [29/Dec/2026:13:07:04 +0000] \"GET / HTTP/1.1\" 200 1)"}}},
        {R"(192.0.2.8 - [29/Dec/2026:13:07:04 +0000] "a" 200 b [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24)",
         base, UNKNOWN, "GET /old", "", "192.0.2.8", "",
         {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"bytes", "24"}, {"user", R"([29/Dec/2026:13:07:04 +0000] "a" 200 b)"}}},
        {R"(192.0.2.8 - "neil [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24)",
         base, UNKNOWN, "GET /old", "", "192.0.2.8", "",
         {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"bytes", "24"}, {"user", R"("neil)"}}},
        // nginx writes "$host $http_x_forwarded_for - $remote_user", and most requests name no client.
        {R"(site.test - - - [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24)",
         base, UNKNOWN, "GET /old", "", "", "",
         {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"bytes", "24"}, {"vhost", "site.test"}}},
        {R"(2026-12-29T13:07:05Z app - failed 192.0.2.8 - - [29/Dec/2026:13:07:06 +0000] "GET / HTTP/1.1" 502 48)",
         base, UNKNOWN, R"(app - failed 192.0.2.8 - - [29/Dec/2026:13:07:06 +0000] "GET / HTTP/1.1" 502 48)"},
        // The clients that gunicorn and nginx write behind a Unix socket.
        {R"( - - [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24)", base, UNKNOWN, "GET /old", "", "", "",
         {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"bytes", "24"}}},
        {R"(2026-12-29T13:07:06.123456789Z  - bob [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24)", base, UNKNOWN, "GET /old", "", "", "",
         {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"bytes", "24"}, {"user", "bob"}}},
        {R"(2026-12-29T13:07:06.123456789Z unix: - info ops [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24)", base, UNKNOWN, "GET /old", "", "unix:", "",
         {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"bytes", "24"}, {"user", "info ops"}}},
        {R"(2026-12-29T13:07:06.123456789Z [2001:DB8::7]:4711 - info ops [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24)", base, UNKNOWN, "GET /old", "", "[2001:DB8::7]:4711", "",
         {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"bytes", "24"}, {"user", "info ops"}}},
        {R"(2026-12-29T13:07:05Z  - ERROR: upstream [29/Dec/2026:13:07:06 +0000] "GET /old" 503 24)", base, ERROR,
         R"(upstream [29/Dec/2026:13:07:06 +0000] "GET /old" 503 24)", "", "", "", {}},
        {R"(2026-12-29T13:07:05Z|INFO|app - request failed [29/Dec/2026:13:07:06 +0000] "GET /old" 503 24)", base, INFO,
         R"(app - request failed [29/Dec/2026:13:07:06 +0000] "GET /old" 503 24)", "", "", "", {}},
        {R"(2026-12-29T13:07:06.123456789Z site.test unix: - bob [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24)", base, UNKNOWN, "GET /old", "", "unix:", "",
         {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"bytes", "24"}, {"user", "bob"}, {"vhost", "site.test"}}},
        {R"(192.0.2.8 - Ann - Ops [29/Dec/2026:13:07:05 +0000] "GET /old" 503 24)",
         base, UNKNOWN, "GET /old", "", "192.0.2.8", "",
         {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"bytes", "24"}, {"user", "Ann - Ops"}}},
        {R"(192.0.2.8 - "" [29/Dec/2026:13:07:05 +0000] "GET / HTTP/1.1" 401 -)",
         base, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.8", "", {{"method", "GET"}, {"path", "/"}, {"status", "401"}, {"user", R"("")"}}},
        {R"(192.0.2.8 - a\" [b [29/Dec/2026:13:07:05 +0000] "GET / HTTP/1.1" 401 -)",
         base, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.8", "", {{"method", "GET"}, {"path", "/"}, {"status", "401"}, {"user", R"(a\" [b)"}}},
        {R"(site.test:443 192.0.2.8 ident Lee [Ops] [29/Dec/2026:13:07:05 +0000] "GET /old junk" 400 -)",
         base, UNKNOWN, "GET /old junk", "", "192.0.2.8", "",
         {{"vhost", "site.test:443"}, {"user", "Lee [Ops]"}, {"status", "400"}}},
        {R"(2001:db8::9 ident Ann Lee [29/Dec/2026:13:07:05 +0000] "SSH-2.0-Go probe" 400 -)",
         base, UNKNOWN, "SSH-2.0-Go probe", "", "2001:db8::9", "", {{"user", "Ann Lee"}, {"status", "400"}}},
        {R"([ERROR] web - - [29/Dec/2026:13:07:05 +0000] "GET / HTTP/1.1" 500 -)",
         std::nullopt, ERROR, R"(web - - [29/Dec/2026:13:07:05 +0000] "GET / HTTP/1.1" 500 -)"},
        {"www.example.org:443 10.0.0.1 - joe [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 7 \"-\" \"curl\"",
         base - 3h + 1s, UNKNOWN, "GET / HTTP/1.1", "", "10.0.0.1", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "200"}, {"bytes", "7"}, {"user", "joe"}, {"user_agent", "curl"}, {"vhost", "www.example.org:443"}}},
        {"10.0.0.1 joe - [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 7", base - 3h + 1s, UNKNOWN, "GET / HTTP/1.1", "", "10.0.0.1", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "200"}, {"bytes", "7"}}},
        {"info - - [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 7", base - 3h + 1s, UNKNOWN, "GET / HTTP/1.1", "", "info", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "200"}, {"bytes", "7"}}},
        {"info - Ana Lee [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 502 48", base - 3h + 1s, UNKNOWN, "GET / HTTP/1.1", "", "info", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "Ana Lee"}}},
        {"ERR:443 192.0.2.1 - jane [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 502 48", base - 3h + 1s, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.1", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "jane"}, {"vhost", "ERR:443"}}},
        {"error: - request of tom [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 502 48", std::nullopt, ERROR,
         "- request of tom [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 502 48"},
        {"ERROR - tom [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 502 48", base - 3h + 1s, UNKNOWN, "GET / HTTP/1.1", "", "ERROR", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "tom"}}},
        {"2026-12-29T13:07:06Z INFO - - [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "INFO", "", {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}}},
        {"203.0.113.3, 192.0.2.4, 10.0.0.7 - - [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 502 48",
         base - 3h + 1s, UNKNOWN, "GET / HTTP/1.1", "", "203.0.113.3, 192.0.2.4, 10.0.0.7", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}}},
        {"203.0.113.3, 192.0.2.4 - tom [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 502 48",
         base - 3h + 1s, UNKNOWN, "GET / HTTP/1.1", "", "203.0.113.3, 192.0.2.4", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "tom"}}},
        {"203.0.113.3,192.0.2.4, 10.0.0.7 - tom [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "203.0.113.3,192.0.2.4, 10.0.0.7", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "tom"}}},
        {"web:443 203.0.113.3, 192.0.2.4 remote tom [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "203.0.113.3, 192.0.2.4", "",
         {{"vhost", "web:443"}, {"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "tom"}}},
        {"2026-12-29T13:07:06.5Z 203.0.113.3,192.0.2.4,\t10.0.0.7 remote tom [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "203.0.113.3,192.0.2.4,\t10.0.0.7", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "tom"}}},
        {"203.0.113.3, - tom [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48", base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "203.0.113.3,", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "tom"}}},
        {"192.0.2.4, 203.0.113.3:4711, [2001:db8::7]:4711 - tom [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.4, 203.0.113.3:4711, [2001:db8::7]:4711", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "tom"}}},
        {"192.0.2.4, unknown, 192.0.2.5 - tom [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48", base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.4, unknown, 192.0.2.5", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "tom"}}},
        {"192.0.2.4, unknown - tom [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48", base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.4, unknown", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "tom"}}},
        {"2026-12-29 13:07:05 812 root: ERROR denied", base, ERROR, "denied", "root", "", "812"},
        {"2026-12-29T13:07:05Z \"agent 192.0.2.8 - bob [29/Dec/2026:13:00:00 +0000] \"GET / HTTP/1.1\" 503 12", base, UNKNOWN,
         "\"agent 192.0.2.8 - bob [29/Dec/2026:13:00:00 +0000] \"GET / HTTP/1.1\" 503 12"},
        {"192.0.2.1 id1\"nt bob [29/Dec/2026:13:07:05 +0000] \"GET / HTTP/1.1\" 503 12", base, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.1", "",
         {{"status", "503"}, {"bytes", "12"}, {"user", "bob"}, {"method", "GET"}, {"path", "/"}}},
        {"192.0.2.1 - o\"neil [29/Dec/2026:13:07:05 +0000] \"GET / HTTP/1.1\" 503 12", base, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.1", "",
         {{"status", "503"}, {"bytes", "12"}, {"user", "o\"neil"}, {"method", "GET"}, {"path", "/"}}},
        {"192.0.2.1 - \"jane doe\" [29/Dec/2026:13:07:05 +0000] \"GET / HTTP/1.1\" 503 12", base, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.1", "",
         {{"status", "503"}, {"bytes", "12"}, {"user", "\"jane doe\""}, {"method", "GET"}, {"path", "/"}}},
        {"2026-12-29 13:07:05 fail2ban.filterpyinotify[812]: NOTICE  [sshd] Ban", base, INFO, "[sshd] Ban", "fail2ban.filterpyinotify", "", "812"},
        {"2026-12-29 13:07:05 [main] worker[812]: ERROR denied", base, ERROR, "denied", "worker[812]", "", "main"},
        {"2026-12-29 13:07:05 | worker[0] | ERROR | denied", base, ERROR, "denied", "worker[0]"},
        {"2026-12-29 13:07:05 app.db[main]: ERROR denied", base, ERROR, "denied", "app.db[main]"},
        {"2026-12-29 13:07:05 unknown - ERROR - denied", base, ERROR, "denied", "unknown"},
        {"2026-12-29 13:07:05 [app] unknown: ERROR denied", base, ERROR, "denied", "unknown", "", "app"},
        {"2026-12-29 13:07:05.0 UNKNOWN error in driver", base, UNKNOWN, "UNKNOWN error in driver"},
        {"Dec 29 13:07:05 host mail[42]: <unknown> is gone", dec29, UNKNOWN, "<unknown> is gone", "mail", "host", "", {{"pid", "42"}}},
        {"2026-12-29 13:07:05 server reply: ERROR 1045 denied", base, UNKNOWN, "server reply: ERROR 1045 denied"},
        {"unknown, 192.0.2.4 - tom [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48", base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "unknown, 192.0.2.4", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "tom"}}},
        {"error - [Ops] Lee [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 200 7", base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "error", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "200"}, {"bytes", "7"}, {"user", "[Ops] Lee"}}},
        // morgan writes a dash as the status of a request that the client gave up.
        {"10.0.0.1 - - [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" - - \"-\" \"curl\"", base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "10.0.0.1", "",
         {{"method", "GET"}, {"path", "/"}, {"user_agent", "curl"}}},
        {"10.0.0.1 - -  [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 7", base - 3h + 1s, UNKNOWN, "GET / HTTP/1.1", "", "10.0.0.1", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "200"}, {"bytes", "7"}}},
        // docker logs -t
        {"2026-12-29T13:07:06.123456789Z web.example - - [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 200 7",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "web.example", "", {{"method", "GET"}, {"path", "/"}, {"status", "200"}, {"bytes", "7"}}},
        {"2026-12-29T13:07:06Z info - - [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "info", "", {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}}},
        {"2026-12-29T13:07:06Z info - Ana Lee [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "info", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "Ana Lee"}}},
        {"2026-12-29T13:07:06Z site.test:443 192.0.2.1 remote jane [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.1", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "jane"}, {"vhost", "site.test:443"}}},
        {"2026-12-29T13:07:06Z site.test:443 192.0.2.1 - jane [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.1", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "jane"}, {"vhost", "site.test:443"}}},
        {"2026-12-29T13:07:06Z site.test 192.0.2.1 - jane [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "192.0.2.1", "",
         {{"method", "GET"}, {"path", "/"}, {"status", "502"}, {"bytes", "48"}, {"user", "jane"}, {"vhost", "site.test"}}},
        {"2026-12-29T13:07:06Z web01 nginx: 192.0.2.1 - - [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48",
         base + 1s, UNKNOWN, "web01 nginx: 192.0.2.1 - - [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 502 48"},
        {"2026-12-29T13:07:06.123456789Z 10.0.0.1 - - [29/Dec/2026:13:07:06 +0000] \"GET / HTTP/1.1\" 200 7",
         base + 1s, UNKNOWN, "GET / HTTP/1.1", "", "10.0.0.1", "", {{"method", "GET"}, {"path", "/"}, {"status", "200"}, {"bytes", "7"}}},
        {R"(2026-12-29T13:07:06.123456789Z 10.0.0.1 remote Ann Lee [29/Dec/2026:13:07:05 +0000] "GET /old" 503 -)",
         base, UNKNOWN, "GET /old", "", "10.0.0.1", "", {{"method", "GET"}, {"path", "/old"}, {"status", "503"}, {"user", "Ann Lee"}}},
        {"10.0.0.1 - - [29/Dec/2026:13:07:06 +0300] \"SSH-2.0-Go x y\" 400 0", base - 3h + 1s, UNKNOWN, "SSH-2.0-Go x y", "", "10.0.0.1", "",
         {{"status", "400"}, {"bytes", "0"}}},
        {"time=2026-12-29T13:07:05Z level=error msg=\"boom \\\"now\\\"\" code=7",
         base, ERROR, "boom \"now\"", "", "", "", {{"code", "7"}}, false},
        {"Dec 29 13:07:05 host sshd[812]: error: kex failed port=22",
         dec29, ERROR, "kex failed port=22", "sshd", "host", "", {{"pid", "812"}, {"port", "22"}}},
        {"Dec  9 03:04:05 host kernel: [12.3] x", dec9, UNKNOWN, "[12.3] x", "kernel", "host"},
        {"Dec 9 03:04:05 host kernel: [12.3] x", dec9, UNKNOWN, "[12.3] x", "kernel", "host"},
        {"Dec 29 13:07:05 host kernel: [  12.3456] WARNING: CPU: 4", dec29, WARNING, "[  12.3456] CPU: 4", "kernel", "host"},
        {"Dec 29 13:07:05 host kernel: [  12.3456][   T42] WARNING: CPU: 4", dec29, WARNING, "[  12.3456][   T42] CPU: 4", "kernel", "host"},
        {"Dec 29 13:07:05 host kernel: [12.3][  C1] ERROR: retry", dec29, ERROR, "[12.3][  C1] retry", "kernel", "host"},
        {"Dec 29 13:07:05 host kernel: [12.3][TASK] WARNING: x", dec29, UNKNOWN, "[12.3][TASK] WARNING: x", "kernel", "host"},
        {"Dec 29 13:07:05 host kernel: - ERROR: lost", dec29, ERROR, "- ERROR: lost", "kernel", "host"},
        {"Dec 29 13:07:05 host kernel: [12.3] WARNING on disk", dec29, UNKNOWN, "[12.3] WARNING on disk", "kernel", "host"},
        {"Dec 29 13:07:05 host kernel: [UFW BLOCK] WARNING: x", dec29, UNKNOWN, "[UFW BLOCK] WARNING: x", "kernel", "host"},
        {"2026-12-29T13:07:05Z kernel[0]: [  73.128201][   T41] [drm] ERROR: link down",
         base, UNKNOWN, "[  73.128201][   T41] [drm] ERROR: link down", "kernel", "", "", {{"pid", "0"}}},
        {"Dec 29 13:07:05 host app: [12.3] WARNING: x", dec29, WARNING, "[12.3] WARNING: x", "app", "host"},
        {"Dec 29 13:07:05 host CRON[9]: (alert) CMD (notify)", dec29, UNKNOWN, "(alert) CMD (notify)", "CRON", "host", "", {{"pid", "9"}}},
        {"Dec 29 13:07:05 host CROND[9]: (alert) CMDEND (notify)", dec29, UNKNOWN, "(alert) CMDEND (notify)", "CROND", "host", "", {{"pid", "9"}}},
        {"Dec 29 13:07:05 host CROND: (alert) CMDOUT (ok)", dec29, UNKNOWN, "(alert) CMDOUT (ok)", "CROND", "host"},
        {"Dec 29 13:07:05 host CRON: (warn) RELOAD (crontabs/warn)", dec29, UNKNOWN, "(warn) RELOAD (crontabs/warn)", "CRON", "host"},
        {"Dec 29 13:07:05 host cron[17]: (alert) RELOAD (crontabs/alert)",
         dec29, UNKNOWN, "(alert) RELOAD (crontabs/alert)", "cron", "host", "", {{"pid", "17"}}},
        {"Dec 29 13:07:05 host CROND[31]: (alert) BAD FILE MODE (/var/spool/cron/alert)",
         dec29, UNKNOWN, "(alert) BAD FILE MODE (/var/spool/cron/alert)", "CROND", "host", "", {{"pid", "31"}}},
        {"Dec 29 13:07:05 host CRON[31]: (alert) END (check)", dec29, UNKNOWN, "(alert) END (check)", "CRON", "host", "", {{"pid", "31"}}},
        {"Dec 29 13:07:05 host CRON: (info) MAIL (sent)", dec29, UNKNOWN, "(info) MAIL (sent)", "CRON", "host"},
        {"Dec 29 13:07:05 host CROND: (warn) no spool", dec29, WARNING, "no spool", "CROND", "host"},
        {"Dec 29 13:07:05 host CRON[9]: (info) error (grandchild #7 failed)", dec29, UNKNOWN, "(info) error (grandchild #7 failed)", "CRON", "host", "", {{"pid", "9"}}},
        {"Dec 29 13:07:05 host /usr/sbin/cron[9]: (alert) CMD (notify)", dec29, UNKNOWN, "(alert) CMD (notify)", "/usr/sbin/cron", "host", "", {{"pid", "9"}}},
        {"Dec 29 13:07:05 host crond[9]: error: no crontab (yet)", dec29, ERROR, "no crontab (yet)", "crond", "host", "", {{"pid", "9"}}},
        {"Dec 29 13:07:05 host sudo:     info : TTY=pts/0 ; USER=root", dec29, UNKNOWN, "info : TTY=pts/0 ; USER=root", "sudo", "host", "", {{"TTY", "pts/0"}, {"USER", "root"}}},
        {"Dec 29 13:07:05 : info : PWD=/ ; USER=root", dec29, UNKNOWN, "info : PWD=/ ; USER=root", "", "", "", {{"PWD", "/"}, {"USER", "root"}}},
        {"Dec 29 13:07:05 host app: error: denied ; USER=ann", dec29, ERROR, "denied ; USER=ann", "app", "host", "", {{"USER", "ann"}}},
        {"Dec 29 13:07:05 host CROND: (warn) DISK FULL", dec29, WARNING, "DISK FULL", "CROND", "host"},
        {"Dec 29 13:07:05 host job: (alert) CMD (notify)", dec29, CRITICAL, "CMD (notify)", "job", "host"},
        {"Dec 29 13:07:05 web nginx: 10.0.0.1 - - [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 12",
         dec29, UNKNOWN, "10.0.0.1 - - [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 12", "nginx", "web"},
        {"Dec 29 13:07:05 web lighttpd: 10.0.0.1 example.org - [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 12",
         dec29, UNKNOWN, "10.0.0.1 example.org - [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 12", "lighttpd", "web"},
        {R"(Dec 29 13:07:05 web httpd[41]: client ident Ann [29/Dec/2026:13:07:06 +0300] "GET /old" 503 -)",
         dec29, UNKNOWN, R"(client ident Ann [29/Dec/2026:13:07:06 +0300] "GET /old" 503 -)", "httpd", "web", "", {{"pid", "41"}}},
        {R"(2026-12-29T13:07:05+00:00 web nginx: client ident Ann [29/Dec/2026:13:07:06 +0300] "GET /old" 503 -)",
         base, UNKNOWN, R"(client ident Ann [29/Dec/2026:13:07:06 +0300] "GET /old" 503 -)", "nginx", "web"},
        {"2026-12-29T13:07:05Z web nginx[8]: 10.0.0.1 - joe [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 12",
         base, UNKNOWN, "10.0.0.1 - joe [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 200 12", "nginx", "web", "", {{"pid", "8"}}},
        {"Dec 29 13:07:05 host nginx:1.27[1234]: up", dec29, UNKNOWN, "up", "nginx:1.27", "host", "", {{"pid", "1234"}}},
        {"Dec 29 13:07:05 host su[root]: up", dec29, UNKNOWN, "up", "su[root]", "host"},
        {"Dec 29 13:07:05 host [812]: up", dec29, UNKNOWN, "[812]: up", "", "host"},
        {"Dec 29 13:07:05 host : up", dec29, UNKNOWN, ": up", "", "host"},
        {"Dec 29 13:07:05 host 10.0.0.1:80 is up", dec29, UNKNOWN, "10.0.0.1:80 is up", "", "host"},
        {"Dec 29 13:07:05 - sshd[812]: hello", dec29, UNKNOWN, "hello", "sshd", "", "", {{"pid", "812"}}},
        {"Dec 29 13:07:05 [sshd]: Accepted key", dec29, UNKNOWN, "[sshd]: Accepted key"},
        {"Dec 29 13:07:05 sshd[82]:Accepted key", dec29, UNKNOWN, "Accepted key", "sshd", "", "", {{"pid", "82"}}},
        {"Dec 29 13:07:05 kernel:WARNING: retry", dec29, WARNING, "retry", "kernel"},
        {"Dec 29 13:07:05 host kernel:WARNING: retry", dec29, WARNING, "retry", "kernel", "host"},
        {"Dec 29 13:07:05 host app:ERROR on disk", dec29, UNKNOWN, "app:ERROR on disk", "", "host"},
        {"Dec 29 13:07:05 host app::ERROR: retry", dec29, UNKNOWN, "retry", "app::ERROR", "host"},
        {"Dec 29 13:07:05 2001:db8:: sshd[82]:error: failed", dec29, ERROR, "failed", "sshd", "2001:db8::", "", {{"pid", "82"}}},
        {"Dec 29 13:07:05 app ERROR: boom", dec29, ERROR, "boom", "", "app"},
        {"Dec 29 13:07:05 host sshd[812]:error: kex failed", dec29, ERROR, "kex failed", "sshd", "host", "", {{"pid", "812"}}},
        {"Dec 29 13:07:05 host http://[::1]:8080/x is up", dec29, UNKNOWN, "http://[::1]:8080/x is up", "", "host"},
        {"Dec 29 13:07:05 2001:db8:: sshd[812]: hello", dec29, UNKNOWN, "hello", "sshd", "2001:db8::", "", {{"pid", "812"}}},
        {"Dec 29 13:07:05 host app[812]: app.ERROR: boom", dec29, ERROR, "boom", "app", "host", "", {{"pid", "812"}}},
        {"2026-12-29T13:07:05+00:00 [main] ERROR: boom", base, ERROR, "boom", "", "", "main"},
        {"2026-12-29T13:07:05+00:00 [42]: ERROR: failed", base, ERROR, "failed", "", "", "42"},
        {"2026-12-29T13:07:05+00:00 sshd[82]: error: failed", base, ERROR, "failed", "sshd", "", "", {{"pid", "82"}}},
        {"Dec 29 13:07:05 sshd[82]: ERROR in the text", dec29, UNKNOWN, "ERROR in the text", "sshd", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05 worker[82]: INFO ready", base, INFO, "ready", "worker", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05+0000 worker[82]: [main] ERROR: offline", base, ERROR, "offline", "worker", "", "main", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z worker[82]: [pool-1] [WARN] late", base, WARNING, "late", "worker", "", "pool-1", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z worker[82]: [main] app.db ERROR lost", base, UNKNOWN, "[main] app.db ERROR lost", "worker", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z worker[82]: [main] [ERROR][shop.db] unavailable",
         base, ERROR, "[main] [ERROR][shop.db] unavailable", "worker", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z worker[82]: [core:error] offline", base, ERROR, "[core:error] offline", "worker", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05+00:00 web httpd[9]: - [core:error] offline",
         base, ERROR, "- [core:error] offline", "httpd", "web", "", {{"pid", "9"}}},
        {"Dec 29 13:07:05 host app[74]: | ERROR | lost", dec29, ERROR, "| ERROR | lost", "app", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host app[74]: [main] ERROR: x", dec29, ERROR, "[main] ERROR: x", "app", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host app[74]: db - ERROR - lost", dec29, ERROR, "db - ERROR - lost", "app", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host app[74]: 2026-12-29 13:07:04 [main] ERROR lost",
         dec29, ERROR, "2026-12-29 13:07:04 [main] ERROR lost", "app", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host app[74]: [main] app.db [ERROR] offline", dec29, ERROR, "[main] app.db [ERROR] offline", "app", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host dovecot: imap-login: Error: refused", dec29, ERROR, "imap-login: Error: refused", "dovecot", "host"},
        {"Dec 29 13:07:05 host cc[74]: main.c:12:5: warning: unused", dec29, WARNING, "main.c:12:5: warning: unused", "cc", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host dovecot: imap-login: Error rate", dec29, UNKNOWN, "imap-login: Error rate", "dovecot", "host"},
        {"Dec 29 13:07:05 host app[74]: <WARN>[app.db] lost", dec29, WARNING, "<WARN>[app.db] lost", "app", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host php-fpm: PHP Fatal error:  refused", dec29, FATAL, "PHP Fatal error:  refused", "php-fpm", "host"},
        {"Dec 29 13:07:05 host php-fpm: PHP Warning::make() failed", dec29, UNKNOWN, "PHP Warning::make() failed", "php-fpm", "host"},
        {"Dec 29 13:07:05 host kernel: [12.3][  C1] 2026-12-29 13:07:04 [ERROR] fault",
         dec29, ERROR, "[12.3][  C1] 2026-12-29 13:07:04 [ERROR] fault", "kernel", "host"},
        {"Dec 29 13:07:05 host php[74]: [29-Dec-2026 13:07:04 UTC] PHP Warning:  late",
         dec29, WARNING, "[29-Dec-2026 13:07:04 UTC] PHP Warning:  late", "php", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host postgres[74]: 2026-12-29 13:07:04 UTC:10.0.0.3(50332):alice@db:[7]:ERROR:  denied",
         dec29, ERROR, "2026-12-29 13:07:04 UTC:10.0.0.3(50332):alice@db:[7]:ERROR:  denied", "postgres", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host postgres[74]: [4-1] 2026-12-29 13:07:04.123 UTC [74] joe@shop ERROR:  denied",
         dec29, ERROR, "[4-1] 2026-12-29 13:07:04.123 UTC [74] joe@shop ERROR:  denied", "postgres", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host postgres[74]: [4] 2026-12-29 13:07:04.123 UTC [74] FATAL:  denied",
         dec29, FATAL, "[4] 2026-12-29 13:07:04.123 UTC [74] FATAL:  denied", "postgres", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host postgres[74]: [4-1] WARNING:  denied", dec29, WARNING, "[4-1] WARNING:  denied", "postgres", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host postgres[74]: [4-2] 2026-12-29 13:07:04 ERROR: archived line');",
         dec29, UNKNOWN, "[4-2] 2026-12-29 13:07:04 ERROR: archived line');", "postgres", "host", "", {{"pid", "74"}}},
        // An entry in JSON or logfmt gives its level too.
        {R"(Dec 29 13:07:05 host dockerd[74]: time="2026-12-29T13:07:04Z" level=error msg="no route")", dec29, ERROR,
         R"(time="2026-12-29T13:07:04Z" level=error msg="no route")", "dockerd", "host", "",
         {{"pid", "74"}, {"time", "2026-12-29T13:07:04Z"}, {"level", "error"}, {"msg", "no route"}}},
        {R"(Dec 29 13:07:05 host api: {"level":50,"msg":"lost"})", dec29, ERROR, R"({"level":50,"msg":"lost"})", "api", "host"},
        {R"(Dec 29 13:07:05 host tank: {"level":50,"unit":"%"})", dec29, UNKNOWN, R"({"level":50,"unit":"%"})", "tank", "host"},
        {R"(Dec 29 13:07:05 host api: {"level":"error","msg":)", dec29, UNKNOWN, R"({"level":"error","msg":)", "api", "host"},
        {"2026-12-29T13:07:05Z INFO level=error msg=lost", base, INFO, "level=error msg=lost", "", "", "", {{"level", "error"}, {"msg", "lost"}}},
        {R"(10.0.0.1 - - [29/Dec/2026:13:07:05 +0000] "level=error msg=x" 400 5)", base, UNKNOWN, "level=error msg=x", "", "10.0.0.1", "", {{"bytes", "5"}, {"status", "400"}}},
        // docker logs -t, kubectl logs --timestamps
        {"2026-12-29T13:07:05.000000000Z 2026-12-29 13:07:04,123 - app.db - ERROR - lost", base, ERROR, "2026-12-29 13:07:04,123 - app.db - ERROR - lost"},
        {"2026-12-29T13:07:05Z 2026/12/29 13:07:04 [error] 31#31: *1 refused", base, ERROR, "2026/12/29 13:07:04 [error] 31#31: *1 refused"},
        {"2026-12-29T13:07:05Z 2026-12-29 13:07:04 0 [Warning] slow", base, WARNING, "2026-12-29 13:07:04 0 [Warning] slow"},
        {"Dec 29 13:07:05 host relay[74]: 2026-12-29T13:07:04+00:00 812 app.db: ERROR offline", dec29, ERROR,
         "2026-12-29T13:07:04+00:00 812 app.db: ERROR offline", "relay", "host", "", {{"pid", "74"}}},
        {"2026-12-29T13:07:05Z Dec 29 13:07:04 mail postfix/smtpd[82]: warning: slow", base, WARNING, "Dec 29 13:07:04 mail postfix/smtpd[82]: warning: slow"},
        {"2026-12-29T13:07:05Z 2026-12-29 13:07:04 ready", base, UNKNOWN, "2026-12-29 13:07:04 ready"},
        {R"(2026-12-29T13:07:05Z {"severity":"WARNING","message":"slow"})", base, WARNING, R"({"severity":"WARNING","message":"slow"})"},
        // Go's slog writes an empty message if the caller gives none, and other programs log an object.
        {R"(2026-12-29T13:07:05Z {"level":"ERROR","msg":"","err":"EOF"})", base, ERROR, R"({"level":"ERROR","msg":"","err":"EOF"})"},
        {R"(2026-12-29T13:07:05Z level=ERROR msg="" err=EOF)", base, ERROR, R"(level=ERROR msg="" err=EOF)", "", "", "", {{"level", "ERROR"}, {"msg", ""}, {"err", "EOF"}}},
        {R"(2026-12-29T13:07:05Z {"level":"ERROR","msg":{"code":500}})", base, ERROR, R"({"level":"ERROR","msg":{"code":500}})"},
        {"2026-12-29T13:07:05Z level=error msg=lost", base, ERROR, "level=error msg=lost", "", "", "", {{"level", "error"}, {"msg", "lost"}}},
        // The text of an entry can hold a program or a level of its own.
        {R"(2026-12-29T13:07:05Z {"level":50,"msg":"nginx[29]: lost"})", base, ERROR, R"({"level":50,"msg":"nginx[29]: lost"})"},
        {R"(2026-12-29T13:07:05Z msg="retry ERROR: lost" level=info)", base, INFO, R"(msg="retry ERROR: lost" level=info)", "", "", "",
         {{"level", "info"}, {"msg", "retry ERROR: lost"}}},
        {R"(2026-12-29T13:07:05Z {"msg":"\"psql: ERROR: lost\"","level":"info"})", base, INFO, R"({"msg":"\"psql: ERROR: lost\"","level":"info"})"},
        {R"(2026-12-29T13:07:05Z {"level":30,"msg":"192.0.2.4(29):ann@db:[74]:ERROR: lost"})", base, INFO,
         R"({"level":30,"msg":"192.0.2.4(29):ann@db:[74]:ERROR: lost"})"},
        {R"(Dec 29 13:07:05 host app[74]: {"msg": "local.ERROR: lost", "level": "info"})", dec29, INFO, R"({"msg": "local.ERROR: lost", "level": "info"})", "app", "host",
         "", {{"pid", "74"}}},
        {"2026-12-29T13:07:05Z msg=nginx[29]: level=error", base, ERROR, "msg=nginx[29]: level=error", "", "", "", {{"level", "error"}, {"msg", "nginx[29]:"}}},
        {"2026-12-29T13:07:05Z host app=web[74]: lost", base, UNKNOWN, "lost", "app=web", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 app=web[74]: lost", dec29, UNKNOWN, "lost", "app=web", "", "", {{"pid", "74"}}},
        {R"(Dec 29 13:07:05 host app[74]: {"msg":"slow | WARN | lost","level":"error"})", dec29, ERROR,
         R"({"msg":"slow | WARN | lost","level":"error"})", "app", "host", "", {{"pid", "74"}}},
        {R"(Dec 29 13:07:05 host {"level": "error", "msg": "lost"})", dec29, ERROR, R"({"level": "error", "msg": "lost"})", "", "host"},
        {R"(Dec 29 13:07:05 {"level":50,"msg":"sent nginx[29]: lost"})", dec29, ERROR, R"({"level":50,"msg":"sent nginx[29]: lost"})"},
        {R"(Dec 29 13:07:05 { "level": 50, "msg": "lost" })", dec29, ERROR, R"({ "level": 50, "msg": "lost" })"},
        {"Dec 29 13:07:05 level=error msg=lost", dec29, ERROR, "level=error msg=lost", "", "", "", {{"level", "error"}, {"msg", "lost"}}},
        {R"(2026-12-29 13:07:05 "app" ERROR: lost)", base, ERROR, "lost", R"("app")"},
        {R"(Dec 29 13:07:05 host nginx[74]:"GET /" failed)", dec29, UNKNOWN, R"("GET /" failed)", "nginx", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host app[74]: [db] last error: none", dec29, UNKNOWN, "[db] last error: none", "app", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 host app[74]: [main] ERROR in the text", dec29, UNKNOWN, "[main] ERROR in the text", "app", "host", "", {{"pid", "74"}}},
        {"Dec 29 13:07:05 api[12]:[main] ERROR: unavailable", dec29, ERROR, "[main] ERROR: unavailable", "api", "", "", {{"pid", "12"}}},
        {"2026-12-29T13:07:05Z worker[82]: 0 ERROR entries, 7 WARN entries",
         base, UNKNOWN, "0 ERROR entries, 7 WARN entries", "worker", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z worker[82]: connection error: timeout", base, UNKNOWN, "connection error: timeout", "worker", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z worker[82]: [2026-12-29 13:07:04] [error] lost",
         base, ERROR, "[2026-12-29 13:07:04] [error] lost", "worker", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z worker[82]: [2026-12-29 13:07:04 checkout] ERROR timeout",
         base, ERROR, "[2026-12-29 13:07:04 checkout] ERROR timeout", "worker", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z gunicorn[39]: [2026-12-29 13:07:04 +0000] [39] [ERROR] Worker failed to boot.",
         base, ERROR, "[2026-12-29 13:07:04 +0000] [39] [ERROR] Worker failed to boot.", "gunicorn", "", "", {{"pid", "39"}}},
        {"Dec 29 13:07:05 host gunicorn[39]: [2026-12-29 13:07:04 +0000] [39] [ERROR] Worker failed to boot.",
         dec29, ERROR, "[2026-12-29 13:07:04 +0000] [39] [ERROR] Worker failed to boot.", "gunicorn", "host", "", {{"pid", "39"}}},
        {"2026-12-29T13:07:05Z nginx[81]: 2026/12/29 13:07:04 [error] 81#81: open failed",
         base, ERROR, "2026/12/29 13:07:04 [error] 81#81: open failed", "nginx", "", "", {{"pid", "81"}}},
        {"Dec 29 13:07:05 host app[74]: 2026-12-29 13:07:04 ERROR down",
         dec29, ERROR, "2026-12-29 13:07:04 ERROR down", "app", "host", "", {{"pid", "74"}}},
        {"2026-12-29T13:07:05Z worker[82]: |error|lost", base, ERROR, "lost", "worker", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z worker[82]: - ERROR - full", base, ERROR, "full", "worker", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z worker[82]: - item", base, UNKNOWN, "- item", "worker", "", "", {{"pid", "82"}}},
        {"Dec 29 13:07:05 host backup[9]:\terr lost", dec29, ERROR, "err lost", "backup", "host", "", {{"pid", "9"}}},
        {"Dec 29 13:07:05 host backup: ERROR in the text", dec29, UNKNOWN, "ERROR in the text", "backup", "host"},
        {"2026-12-29T13:07:05Z sshd[82]: Accepted key", base, UNKNOWN, "Accepted key", "sshd", "", "", {{"pid", "82"}}},
        {"2026-12-29T13:07:05Z nginx:1.27[9]:ready", base, UNKNOWN, "ready", "nginx:1.27", "", "", {{"pid", "9"}}},
        {"2026-12-29T13:07:05+00:00 host kernel:WARNING: retry", base, WARNING, "retry", "kernel", "host"},
        {"2026-12-29T13:07:05+00:00 [812] LOG:  ready", base, INFO, "ready", "", "", "812"},
        {"2026-12-29T13:07:05+00:00 [main] started: ok", base, UNKNOWN, "[main] started: ok"},
        {"2026-12-29T13:07:05+00:00 app.db ERROR: boom", base, ERROR, "boom", "app.db"},
        {"2026-12-29T13:07:05+00:00 note: value: x", base, UNKNOWN, "note: value: x"},
        {"2026-12-29T13:07:05+00:00 GET https://example.com/ 200", base, UNKNOWN, "GET https://example.com/ 200"},
        {"2026-12-29T13:07:05+0000 DDEBUG Command: dnf upgrade", base, DEBUG, "Command: dnf upgrade"},
        {"2026-12-29T13:07:06+0300 host systemd[1]: Started Foo.",
         base - 3h + 1s, UNKNOWN, "Started Foo.", "systemd", "host", "", {{"pid", "1"}}},
        {"2026-12-29T13:07:06.123456+03:00 Arch-1 sudo: pam_unix(sudo:session): session opened",
         base - 3h + 1s + 123456us, UNKNOWN, "pam_unix(sudo:session): session opened", "sudo", "Arch-1"},
        {"[2026-12-29T13:07:05+0300] [ALPM] upgraded foo (1.0-1 -> 1.1-1)",
         base - 3h, UNKNOWN, "upgraded foo (1.0-1 -> 1.1-1)", "ALPM"},
        {"[2026-12-29T13:07:06+0300] [ALPM] warning: /etc/foo.conf installed as /etc/foo.conf.pacnew",
         base - 3h + 1s, WARNING, "/etc/foo.conf installed as /etc/foo.conf.pacnew", "ALPM"},
        {"[2026-12-29T13:07:05+0300] [ALPM-SCRIPTLET] ==> WARNING: missing firmware",
         base - 3h, WARNING, "missing firmware", "ALPM-SCRIPTLET"},
        {"[2026-12-29T13:07:05+0300] [ALPM-SCRIPTLET] grub-probe: error: missing device",
         base - 3h, ERROR, "grub-probe: error: missing device", "ALPM-SCRIPTLET"},
        {"2026/12/29 13:07:05 [error] 1234#1234: *5 open() \"/srv/x\" failed (2: No such file or directory), client: 10.0.0.1",
         base, ERROR, "1234#1234: *5 open() \"/srv/x\" failed (2: No such file or directory), client: 10.0.0.1"},
        {"[Tue Dec 29 13:07:05.123456 2026] [core:error] [pid 123:tid 456] [client 10.0.0.1:5000] AH00128: File does not exist",
         base + 123456us, ERROR, "[pid 123:tid 456] [client 10.0.0.1:5000] AH00128: File does not exist", "core"},
        {"[Tue Dec 29 13:07:05 2026] [:error] [pid 123] boom", base, ERROR, "[pid 123] boom"},
        {"[Tue Dec 29 13:07:05 2026] [app] ERROR: boom", base, ERROR, "boom", "app"},
        {"[29-Dec-2026 13:07:05 UTC] [my-plugin] Saved", base, UNKNOWN, "Saved", "my-plugin"},
        {"[29-Dec-2026 13:07:05 UTC] [my-plugin] Warning: late", base, WARNING, "late", "my-plugin"},
        {"[Tue Dec 29 13:07:05 2026] [UFW BLOCK] dropped", base, UNKNOWN, "[UFW BLOCK] dropped"},
        {"[Tue Dec 29 13:07:05 2026] [Firmware Bug]: TSC disabled", base, UNKNOWN, "[Firmware Bug]: TSC disabled"},
        {"[2026-12-29 13:07:05] [a:b:warn] x", base, WARNING, "x", "a:b"},
        {"2026-12-29 13:07:05,123 - app.db - ERROR - boom", base + 123ms, ERROR, "boom", "app.db"},
        {"2026-12-29 13:07:05,123 app.db ERROR boom", base + 123ms, ERROR, "boom", "app.db"},
        {"2026-12-29 13:07:05 [main] [app.db] ERROR down", base, ERROR, "down", "app.db", "", "main"},
        {"[2026-12-29 13:07:05] [main] app.db ERROR down", base, ERROR, "down", "app.db", "", "main"},
        {"[2026-12-29 13:07:05] [first] [second] WARN low", base, WARNING, "low", "first", "", "second"},
        {"[2026-12-29 13:07:05] [first] second ERROR hello", base, ERROR, "hello", "second", "", "first"},
        {"[2026-12-29 13:07:05] [main] [app.db] WARN low", base, WARNING, "low", "app.db", "", "main"},
        {"[2026-12-29 13:07:05] [orders.api] [ForkJoinPool.commonPool-worker-1] ERROR declined",
         base, ERROR, "declined", "orders.api", "", "ForkJoinPool.commonPool-worker-1"},
        {"[2026-12-29 13:07:05] [app] [0x7f] [ERROR] offline", base, ERROR, "offline", "app", "", "0x7f"},
        {"2026-12-29 13:07:05 [ ] ERROR offline", base, ERROR, "offline"},
        {"2026-12-29 13:07:05 [ ] [main] ERROR offline", base, ERROR, "offline", "", "", "main"},
        {"2026-12-29 13:07:05 [api] [42] ERROR offline", base, ERROR, "offline", "api", "", "42"},
        {"[2026-12-29 13:07:05] [app.db] [ERROR][core.io] offline", base, ERROR, "offline", "core.io", "", "app.db"},
        {"2026-12-29 13:07:05 [main] [ ] ERROR offline", base, ERROR, "offline", "", "", "main"},
        {"2026-12-29 13:07:05 orders.api | 192.0.2.37 | ERROR | declined", base, ERROR, "declined", "orders.api", "", "192.0.2.37"},
        {"[2026-12-29 13:07:05] [orders.api] [#812] ERROR declined", base, ERROR, "declined", "orders.api", "", "#812"},
        {"2026-12-29 13:07:05 - orders.api - 123-任务 - ERROR - declined", base, ERROR, "declined", "orders.api", "", "123-任务"},
        {"[2026-12-29 13:07:05] [app] (worker) WARN low", base, WARNING, "low", "app", "", "(worker)"},
        {"[2026-12-29 13:07:05] [MainThread] [ERROR][billing.api] declined", base, ERROR, "declined", "billing.api", "", "MainThread"},
        {"[2026-12-29 13:07:05] [billing.api] [  613] ERROR refused", base, ERROR, "refused", "billing.api", "", "613"},
        {"[2026-12-29 13:07:05] [MainThread] [billing.api         ] ERROR refused", base, ERROR, "refused", "billing.api", "", "MainThread"},
        {"[2026-12-29 13:07:05] [MainThread] billing.api: ERROR refused", base, ERROR, "refused", "billing.api", "", "MainThread"},
        {"[2026-12-29 13:07:05] [app] db: error: refused", base, ERROR, "db: error: refused", "app"},
        {"[2026-12-29 13:07:05] [app] 服务: WARN low", base, WARNING, "服务: WARN low", "app"},
        {"2026-12-29 13:07:05 [812] [9] ERROR down", base, ERROR, "down", "", "", "812"},
        {"2026-12-29 13:07:05 | 417 | 692 | ERROR | full", base, ERROR, "full", "", "", "417"},
        {"2026-12-29 13:07:05 812 9 ERROR offline", base, UNKNOWN, "812 9 ERROR offline"},
        {"2026-12-29 13:07:05 [main] [app.db] offline", base, UNKNOWN, "[main] [app.db] offline"},
        {"2026-12-29 13:07:05 829 billing.pay ERROR down", base, ERROR, "down", "billing.pay", "", "829"},
        {"2026-12-29 13:07:05 billing.pay 829 ERROR down", base, ERROR, "down", "billing.pay", "", "829"},
        {"2026-12-29 13:07:05 613 billing.2026 ERROR refused", base, ERROR, "refused", "billing.2026", "", "613"},
        {"2026-12-29 13:07:05 billing.2026 613 ERROR refused", base, ERROR, "refused", "billing.2026", "", "613"},
        {"2026-12-29 13:07:05 613 billing.api:372 ERROR refused", base, ERROR, "refused", "billing.api:372", "", "613"},
        {"2026-12-29 13:07:05 - MainThread - billing.api:372 - ERROR - refused", base, ERROR, "refused", "billing.api:372", "", "MainThread"},
        {"2026-12-29 13:07:05 812 app.db@1 ERROR down", base, ERROR, "down", "app.db@1", "", "812"},
        {"2026-12-29 13:07:05 | shop.db | MainThread | ERROR | timeout", base, ERROR, "timeout", "shop.db", "", "MainThread"},
        {"2026-12-29 13:07:05 | shop | MainThread | ERROR | timeout", base, ERROR, "timeout", "shop", "", "MainThread"},
        {"2026-12-29 13:07:05 - [billing.api] - [MainThread] - ERROR - refused", base, ERROR, "refused", "billing.api", "", "MainThread"},
        {"2026-12-29 13:07:05 main | app.db | INFO ready", base, INFO, "ready", "app.db", "", "main"},
        {"2026-12-29 13:07:05 | main | app.db | INFO ready", base, INFO, "ready", "app.db", "", "main"},
        {"2026-12-29 13:07:05 main - app.db - INFO - ready", base, INFO, "ready", "app.db", "", "main"},
        {"2026-12-29 13:07:05 - main - app.db - INFO - ready", base, INFO, "ready", "app.db", "", "main"},
        {"2026-12-29 13:07:05 - app.db - main - INFO - ready", base, INFO, "ready", "app.db", "", "main"},
        {"2026-12-29 13:07:05 - app - main - INFO - ready", base, INFO, "ready", "app", "", "main"},
        {"2026-12-29 13:07:05 main\tapp.db\tinfo\tready", base, INFO, "ready", "app.db", "", "main"},
        {"2026-12-29 13:07:05 [billing.db] [826] ERROR down", base, ERROR, "down", "billing.db", "", "826"},
        {"2026-12-29 13:07:05 [billing.db] 826 ERROR down", base, ERROR, "down", "billing.db", "", "826"},
        {"2026-12-29 13:07:05 [826] [billing.db] ERROR down", base, ERROR, "down", "billing.db", "", "826"},
        {"[2026-12-29 13:07:05] billing.api [worker-1] ERROR down", base, ERROR, "down", "billing.api", "", "worker-1"},
        {"2026-12-29 13:07:05 812 com.example.Worker$Task ERROR down", base, ERROR, "down", "com.example.Worker$Task", "", "812"},
        // These are no names of loggers, so the number in front is no process.
        {"2026-12-29 13:07:05 812 3.5 ERROR down", base, UNKNOWN, "812 3.5 ERROR down"},
        {"2026-12-29 13:07:05 812 .db ERROR down", base, UNKNOWN, "812 .db ERROR down"},
        {"2026-12-29 13:07:05 812 app..db ERROR down", base, UNKNOWN, "812 app..db ERROR down"},
        {"2026-12-29 13:07:05 +0300 worker one: done", base - 3h, UNKNOWN, "worker one: done"},
        {"2026-12-29 13:07:05 org.foo.Retry$1 425 ERROR lost", base, ERROR, "lost", "org.foo.Retry$1", "", "425"},
        {"2026-12-29 13:07:05 24 支付.网关 ERROR down", base, ERROR, "down", "支付.网关", "", "24"},
        {"[2026-12-29 13:07:05] [main] 支付 ERROR down", base, ERROR, "down", "支付", "", "main"},
        {"[2026-12-29 13:07:05] [main] @npm/cli ERROR down", base, ERROR, "down", "@npm/cli", "", "main"},
        {"[2026-12-29 13:07:05] [main] $Proxy0 ERROR down", base, ERROR, "down", "$Proxy0", "", "main"},
        {"[2026-12-29 13:07:05] [app] 0x7f12 ERROR down", base, ERROR, "down", "app", "", "0x7f12"},
        {"[2026-12-29 13:07:05] [812] root: ERROR refused", base, ERROR, "refused", "root", "", "812"},
        {"2026-12-29 13:07:05 [main] root: ERROR refused", base, ERROR, "refused", "root", "", "main"},
        {"2026-12-29 13:07:05 [main] [] ERROR offline", base, ERROR, "offline", "", "", "main"},
        {"[2026-12-29 13:07:05] [] ready", base, UNKNOWN, "[] ready"},
        {"Dec 29 13:07:05 [main]|error|retry", dec29, ERROR, "retry", "", "", "main"},
        {"Dec 29 13:07:05 [web1] ftpd: ready", dec29, UNKNOWN, "ready", "ftpd", "[web1]"},
        {"[2026-12-29 13:07:05] [main] 支付.网关 ERROR down", base, ERROR, "down", "支付.网关", "", "main"},
        {"2026-12-29 13:07:05 829 | billing | ERROR down", base, ERROR, "down", "billing", "", "829"},
        {"2026-12-29 13:07:05 829 billing.pay down", base, UNKNOWN, "829 billing.pay down"},
        {"2026-12-29 13:07:05 2 more ERROR lines", base, UNKNOWN, "2 more ERROR lines"},
        {"2026-12-29 13:07:05 saw 1 ERROR today", base, UNKNOWN, "saw 1 ERROR today"},
        {"2026-12-29 13:07:05 main app.db ERROR down", base, UNKNOWN, "main app.db ERROR down"},
        {"2026-12-29 13:07:05,123 [main] INFO  com.foo.Bar - started",
         base + 123ms, INFO, "com.foo.Bar - started", "", "", "main"},
        {"2026-12-29T13:07:05.123Z INFO server started port=8080",
         base + 123ms, INFO, "server started port=8080", "", "", "", {{"port", "8080"}}},
        {"2026-12-29 13:07:05.123 +03:00 [INF] up", base - 3h + 123ms, INFO, "up"},
        {"[2026-12-29 13:07:05 +0300] [1234] [INFO] Booting worker with pid: 1234",
         base - 3h, INFO, "Booting worker with pid: 1234", "", "", "1234"},
        {"[2026-12-29T13:07:05.123456+03:00] app.ERROR: boom {\"a\":1} []",
         base - 3h + 123456us, ERROR, "boom {\"a\":1} []", "app"},
        {"2026-12-29 13:07:05.123 UTC [1234] ERROR:  relation \"x\" does not exist",
         base + 123ms, ERROR, "relation \"x\" does not exist", "", "", "1234"},
        {"2026-12-29 13:07:05 UTC:10.0.0.3(50332):alice@db:[101]:ERROR:  missing table",
         base, ERROR, "missing table", "alice@db", "10.0.0.3", "101", {{"port", "50332"}}},
        {"2026-12-29 13:07:05 UTC:db(x):alice@db:[101]:LOG:  ready", base, INFO, "ready", "alice@db", "db(x)", "101"},
        {"2026-12-29 13:07:05 UTC:2001:db8::9(50332):alice@db:[101]:LOG:  ready",
         base, INFO, "ready", "alice@db", "2001:db8::9", "101", {{"port", "50332"}}},
        {"2026-12-29 13:07:05 UTC:::1:alice@db:[7]:ERROR:  lost", base, ERROR, "lost", "alice@db", "::1", "7"},
        {"2026-12-29 13:07:05 UTC::@:[642]:LOG:  checkpoint starting: time", base, INFO, "checkpoint starting: time", "", "", "642"},
        {"2026-12-29 13:07:05 UTC:ip:@:[7]:LOG:  note", base, UNKNOWN, "ip:@:[7]:LOG:  note"},
        {"2026-12-29 13:07:05 UTC:ip:user@db:[1]:DETAIL:  note", base, UNKNOWN, "ip:user@db:[1]:DETAIL:  note"},
        {"2026-12-29 13:07:05 UTC:ip:user@db:[1]:STATEMENT:  select 1", base, UNKNOWN, "ip:user@db:[1]:STATEMENT:  select 1"},
        {"2026-12-29 13:07:05 UTC:ip:user@db:[x]:ERROR:  note", base, UNKNOWN, "ip:user@db:[x]:ERROR:  note"},
        {"2026-12-29 13:07:05 UTC:ip:user:[1]:ERROR:  note", base, UNKNOWN, "ip:user:[1]:ERROR:  note"},
        {"2026-12-29 13:07:05 UTC::user@db:[1]:ERROR:  note", base, UNKNOWN, ":user@db:[1]:ERROR:  note"},
        {"2026-12-29 13:07:05 UTC:ip:user@db:[1]:ERROR note", base, UNKNOWN, "ip:user@db:[1]:ERROR note"},
        {"2026-12-29 13:07:05 sent to ip:user@db:[1]:ERROR:  note", base, UNKNOWN, "sent to ip:user@db:[1]:ERROR:  note"},
        {"2026-12-29 13:07:05.123 CET [812] joe@shop ERROR:  no such table",
         base + 123ms, ERROR, "no such table", "joe@shop", "", "812"},
        {"2026-12-29 13:07:05 UTC:ip::[1]:ERROR:  note", base, UNKNOWN, "ip::[1]:ERROR:  note"},
        {"2026-12-29 13:07:05 UTC [812] @ LOG:  checkpoint", base, INFO, "checkpoint", "", "", "812"},
        {"2026-12-29 13:07:05 CET [812] @ LOG:  checkpoint", base, INFO, "checkpoint", "", "", "812"},
        {"2026-12-29 13:07:05.123 UTC [812] [unknown]@[unknown] FATAL:  no password",
         base + 123ms, FATAL, "no password", "[unknown]@[unknown]", "", "812"},
        {"2026-12-29 13:07:05 CET [812] STATEMENT:  SELECT 1", base, UNKNOWN, "CET [812] STATEMENT:  SELECT 1"},
        {"2026-12-29 13:07:05 CET [main] ERROR: boom", base, ERROR, "boom", "CET", "", "main"},
        {"2026-12-29 13:07:05 CET [812] WARNING boom", base, WARNING, "boom", "", "", "812"},
        {"2026-12-29 13:07:05 AUTH [812] ERROR: boom", base, ERROR, "boom", "AUTH", "", "812"},
        {"2026-12-29 13:07:05 INFO ::1 connected", base, INFO, "::1 connected"},
        {"2026-12-29 13:07:05 | INFO | :8080 listening", base, INFO, ":8080 listening"},
        {"2026-12-29 13:07:05 [app::info] ERROR: boom", base, ERROR, "boom", "", "", "app::info"},
        {"2026-12-29 13:07:05 [app::db:error] boom", base, ERROR, "boom", "app::db"},
        {"2026-12-29 13:07:05 <ERROR>[main] boom", base, ERROR, "boom", "main"},
        {"2026-12-29 13:07:05 LOG|boom", base, UNKNOWN, "LOG|boom"},
        {"TIMESTAMP=2026-12-29T13:07:05Z LEVEL=error MESSAGE=boom", base, ERROR, "boom", "", "", "", {}, false},
        {"2026-12-29 13:07:05 app [812] ERROR: boom", base, ERROR, "boom", "app", "", "812"},
        {"2026-12-29 13:07:05 ERROR [812] boom", base, ERROR, "[812] boom"},
        {"2026-12-29 13:07:05 [unknown] ERROR: boom", base, ERROR, "boom", "", "", "unknown"},
        {"2026-12-29 13:07:05 [812] 999 ERROR: boom", base, ERROR, "boom", "", "", "812"},
        {"2026/12/29 13:07:05 listening on :8080", base, UNKNOWN, "listening on :8080"},
        {"2026/12/29 13:07:05 :8080 listening", base, UNKNOWN, ":8080 listening"},
        {"2026/12/29 13:07:05 - rotate key", base, UNKNOWN, "- rotate key"},
        {"2026/12/29 13:07:05 |col|value|", base, UNKNOWN, "|col|value|"},
        {"ERROR 2026/12/29 13:07:05 - retry", base, ERROR, "- retry"},
        {"INFO [2026/12/29 13:07:05] |col|value|", base, INFO, "|col|value|"},
        {"[2026/12/29 13:07:05] - retry", base, UNKNOWN, "- retry"},
        {"[2026/12/29 13:07:05] |item|", base, UNKNOWN, "|item|"},
        {"[2026/12/29 13:07:05] - [item] retry", base, UNKNOWN, "- [item] retry"},
        {"[2026/12/29 13:07:05] - [WARN] retry", base, WARNING, "retry"},
        {"2026/12/29 13:07:05 - app.db - ERROR - lost", base, ERROR, "lost", "app.db"},
        {"2026-12-29 13:07:05.1 ERROR: - item", base + 100ms, ERROR, "- item"},
        {"2026/12/29 13:07:05 main.go:42: ERROR refused", base, ERROR, "refused", "main.go:42"},
        {"2026-12-29 13:07:05.123|INFO|App.Program|started", base + 123ms, INFO, "App.Program|started"},
        {"2026-12-29 13:07:05 | 1234 | app.db | error | lost", base, ERROR, "lost", "app.db", "", "1234"},
        {"2026-12-29T13:07:05Z\terror\tqueue.go:128\tdropped", base, ERROR, "queue.go:128\tdropped"},
        {"2026-12-29 13:07:05,123:ERROR:root:boom", base + 123ms, ERROR, "root:boom"},
        {"2026-12-29 13:07:05 upgrade info:amd64 7.1-3", base, UNKNOWN, "upgrade info:amd64 7.1-3"},
        {"2026-12-29 13:07:05|error lost", base, ERROR, "lost"},
        {"2026-12-29 13:07:05 \tinfo ready", base, INFO, "ready"},
        {"2026-12-29 13:07:05 - warn low", base, WARNING, "low"},
        {"2026-12-29 13:07:05 app.db  \tinfo open", base, INFO, "open", "app.db"},
        {"2026-12-29 13:07:05 warn  \tfull", base, WARNING, "full"},
        {"2026-12-29 13:07:05 warn : full", base, WARNING, "full"},
        {"2026-12-29 13:07:05 warn ::1", base, UNKNOWN, "warn ::1"},
        {"2026-12-29 13:07:05 warn :8080", base, UNKNOWN, "warn :8080"},
        {"2026-12-29 13:07:05 error rates fell", base, UNKNOWN, "error rates fell"},
        {"2026-12-29 13:07:05 - info:amd64 update", base, UNKNOWN, "info:amd64 update"},
        {"2026-12-29 13:07:05 Note: read this", base, UNKNOWN, "Note: read this"},
        {"2026-12-29 13:07:05.5 [LOG] read this", base + 500ms, UNKNOWN, "[LOG] read this"},
        {"[2026-12-29 13:07:05] [worker]: done", base, UNKNOWN, "done", "worker"},
        {"29-Dec-2026 13:07:05.123 queries: info: client 10.0.0.1#53", base + 123ms, INFO, "client 10.0.0.1#53", "queries"},
        {"29-Dec-2026 13:07:05 [main] INFO started", base, INFO, "started", "", "", "main"},
        {"2026-12-29 13:07:05.123 | INFO     | __main__:main:12 - hello",
         base + 123ms, INFO, "__main__:main:12 - hello"},
        {"2026-12-29 13:07:05.123 +03 [812] LOG:  database system is ready",
         base - 3h + 123ms, INFO, "database system is ready", "", "", "812"},
        {"2026-12-29T13:07:05.123456Z 0 [System] [MY-010116] [Server] mysqld starting as process 812",
         base + 123456us, INFO, "[MY-010116] [Server] mysqld starting as process 812", "", "", "0"},
        {"2026-12-29 13:07:05 0 [Note] InnoDB: Buffer pool(s) load completed",
         base, INFO, "InnoDB: Buffer pool(s) load completed", "", "", "0"},
        {"2026-12-29  3:07:05 0 [ERROR] InnoDB: boom", base - 10h, ERROR, "InnoDB: boom", "", "", "0"},
        {"[29-Dec-2026 13:07:05 UTC] PHP Warning:  Undefined variable $x in /srv/a.php on line 3",
         base, WARNING, "Undefined variable $x in /srv/a.php on line 3", "PHP"},
        {"[29-Dec-2026 13:07:05 Europe/Istanbul] PHP Fatal error:  Uncaught Error: boom in /srv/a.php:3",
         base, FATAL, "Uncaught Error: boom in /srv/a.php:3", "PHP"},
        {"[29-Dec-2026 13:07:05 +0300] PHP Notice:  x", base - 3h, INFO, "x", "PHP"},
        {"[29-Dec-2026 13:07:05 UTC] PHP 8.5.1 Development Server started", base, UNKNOWN, "PHP 8.5.1 Development Server started"},
        {"PHP Warning:  Missing key", std::nullopt, WARNING, "Missing key", "PHP"},
        {"PHP Fatal error:  Uncaught Error", std::nullopt, FATAL, "Uncaught Error", "PHP"},
        {"PHP Recoverable fatal error:  bad type", std::nullopt, ERROR, "bad type", "PHP"},
        {"PHP Parse error:  unexpected token", std::nullopt, ERROR, "unexpected token", "PHP"},
        {"PHP Notice:  missing", std::nullopt, INFO, "missing", "PHP"},
        {"PHP Deprecated:  old function", std::nullopt, INFO, "old function", "PHP"},
        {"2026-12-29 13:07:05 PHP ERROR x", base, ERROR, "x", "PHP"},
        {"[29-Dec-2026 13:07:05] NOTICE: fpm is running, pid 812", base, INFO, "fpm is running, pid 812"},
        {"29-Dec-2026 13:07:05.123 SEVERE [main] org.apache.catalina.core.StandardService Failed to start",
         base + 123ms, ERROR, "[main] org.apache.catalina.core.StandardService Failed to start"},
        {"29-Dec-2026 13:07:05 FINE [main] open", base, DEBUG, "[main] open"},
        {"29-Dec-2026 13:07:05 FINER [main] enter", base, DEBUG, "[main] enter"},
        {"29-Dec-2026 13:07:05 FINEST [main] read", base, TRACE, "[main] read"},
        {"29-Dec-2026 13:07:05 CONFIG [main] env", base, INFO, "[main] env"},
        {"29-Dec-2026 13:07:05 FINE weather", base, UNKNOWN, "FINE weather"},
        {"2026-12-29 13:07:05 CONFIG [profile] changed", base, UNKNOWN, "CONFIG [profile] changed"},
        {"2026-12-29T13:07:05Z\tDPANIC\tstore.go:42\tfault", base, CRITICAL, "store.go:42\tfault"},
        {"2026-12-29T13:07:05Z\tdpanic\tstore.go:42\tfault", base, CRITICAL, "store.go:42\tfault"},
        {"2026-12-29T13:07:05Z\tDPanic\tfault", base, CRITICAL, "fault"},
        {"2026-12-29T13:07:05Z\tdpanic problem", base, UNKNOWN, "dpanic problem"},
        {"2026-12-29 13:07:05 DPANIC problem", base, UNKNOWN, "DPANIC problem"},
        {"2026-12-29 13:07:05 PANIC\tproblem", base, FATAL, "problem"},
        {"2026-12-29 13:07:05 fail: Web.Server[13]", base, ERROR, "Web.Server[13]"},
        {"fail: Hosting[0]", std::nullopt, ERROR, "Hosting[0]"},
        {"dbug: Hosting[1]", std::nullopt, DEBUG, "Hosting[1]"},
        {"trce: Hosting[2]", std::nullopt, TRACE, "Hosting[2]"},
        {"2026-12-29 13:07:05,123 fail2ban.actions        [812]: NOTICE  [sshd] Ban 203.0.113.7",
         base + 123ms, INFO, "[sshd] Ban 203.0.113.7", "fail2ban.actions", "", "812"},
        {"[2026-12-29T13:07:05,123][WARN ][o.e.n.Node               ] [node-1] high disk watermark",
         base + 123ms, WARNING, "[node-1] high disk watermark", "o.e.n.Node"},
        {"2026-12-29 13:07:05 -12 degrees", base, UNKNOWN, "-12 degrees"},
        {"2026-12-29 13:07:05 -1234 files", base, UNKNOWN, "-1234 files"},
        {"2026-12-29 13:07:05 +1500 points", base, UNKNOWN, "+1500 points"},
        {"2026-12-29 13:07:05 +15 [812] points", base, UNKNOWN, "+15 [812] points"},
        {"2026-12-29 13:07:05 -05 [retry] failed", base, UNKNOWN, "-05 [retry] failed"},
        {"2026-12-29 13:07:05 Z axis moved", base, UNKNOWN, "Z axis moved"},
        {"2026-12-29 13:07:05 Error opening file", base, UNKNOWN, "Error opening file"},
        {"2026-12-29 13:07:05 LOG rotated", base, UNKNOWN, "LOG rotated"},
        {"Wed Dec  9 13:07:05 2026 started", base - days{20}, UNKNOWN, "started"},
        {"[INFO] 2026-12-29 13:07:05 started", base, INFO, "started"},
        {" INFO 2026-12-29 13:07:05,123 up", base + 123ms, INFO, "up"},
        {" WARN 2026-12-29 13:07:05,123 low", base + 123ms, WARNING, "low"},
        {"\tERROR: 2026-12-29 13:07:05 failed", base, ERROR, "failed"},
        {"INFO  [2026-12-29 13:07:05,123] org.eclipse.jetty: Started",
         base + 123ms, INFO, "org.eclipse.jetty: Started"},
        {"[WARN] low disk", std::nullopt, WARNING, "low disk"},
        {"ERROR: disk full", std::nullopt, ERROR, "disk full"},
        {"error: |user|action|", std::nullopt, ERROR, "|user|action|"},
        {"error: - item missing", std::nullopt, ERROR, "- item missing"},
        {"2026-12-29 13:07:05 - app.db - ERROR - - retry", base, ERROR, "- retry", "app.db"},
        {"WARN: - 2026-12-29 13:07:05 low", base, WARNING, "low"},
        {"2026-12-29 13:07:05: | warn | low", base, WARNING, "low"},
        {"ERROR:root:boom", std::nullopt, ERROR, "boom", "root"},
        {"INFO:https://example.com ok", std::nullopt, INFO, "https://example.com ok"},
        {"[INFO] ::1 connected", std::nullopt, INFO, "::1 connected"},
        {"[INFO]started", std::nullopt, INFO, "started"},
        {"[INFO]@deploy started", std::nullopt, INFO, "@deploy started"},
        {"warn|low disk", std::nullopt, WARNING, "low disk"},
        {"2026-12-29 13:07:05 ERROR: boom", base, ERROR, "boom", "", "", "", {}, false},
        {"2026-12-29 13:07:05 Got an ERROR from server", base, UNKNOWN, "Got an ERROR from server"},
    };
}

class KnownFormatsTest : public testing::Test {
protected:
    LogAnalyzerSettings settings;

    void SetUp() override {
        ::setenv("TZ", "UTC", 1);
        ::tzset();
        settings.recognizeFormats = true;
        settings.exportSettings.keepRecognizedText = true;
        settings.parserErrorAction = ParserErrorAction::Throw;
    }
};

TEST_F(KnownFormatsTest, ReadsEachLayoutIndependently) {
    auto parser = RegexLogParserFactory{}.createParser(settings);
    ASSERT_TRUE(parser);
    for (const auto& example : examples()) {
        SCOPED_TRACE(example.line);
        const auto entry = parser->parseLine(example.line, 42, "mixed.log");
        ASSERT_TRUE(entry) << entry.error().message;
        EXPECT_TRUE(entry->parsingErrors.empty());
        EXPECT_EQ(entry->sourceFile, "mixed.log");
        EXPECT_EQ(entry->sourceLineNumber, 42u);
        EXPECT_EQ(entry->timestamp, example.timestamp);
        EXPECT_EQ(entry->level, example.level);
        EXPECT_EQ(entry->message, example.message);
        EXPECT_EQ(entry->module.value_or(""), example.module);
        EXPECT_EQ(entry->host.value_or(""), example.host);
        EXPECT_EQ(entry->threadId.value_or(""), example.thread);
        EXPECT_EQ(entry->customFields, example.fields);
        if (example.original) EXPECT_EQ(entry->raw, example.line);
        else EXPECT_FALSE(entry->raw);
    }

    const auto bad = parser->parseLine(unknownLevel, 6, "mixed.log");
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().message, "Unknown log level: FOO (Line: 6)");
    for (const auto line : unknown) {
        SCOPED_TRACE(line);
        const auto rejected = parser->parseLine(line, 7, "mixed.log");
        ASSERT_FALSE(rejected);
        EXPECT_EQ(rejected.error().message, "Line does not match log pattern: " + std::string(line));
    }
}

TEST_F(KnownFormatsTest, LibraryRequiresOptInAndTheBuiltInPattern) {
    LogAnalyzerSettings strict;
    EXPECT_FALSE(strict.recognizeFormats);
    strict.parserErrorAction = ParserErrorAction::Throw;
    LogAnalyzer analyzer(strict);
    for (const auto& example : examples()) {
        SCOPED_TRACE(example.line);
        const auto result = analyzer.getCurrentParser()->parseLine(example.line, 1, "input");
        EXPECT_EQ(result.has_value(), example.line == "2026-12-29 13:07:05 ERROR: boom");
    }

    // An entry that keeps its line is written as it is only on request.
    const auto kept = LogAnalyzer(settings).getCurrentParser()->parseLine("[INFO] hello", 1, "input").value();
    ASSERT_TRUE(kept.raw);
    std::ostringstream library, program;
    Exporter{}.exportLogEntry(library, kept, {});
    EXPECT_EQ(library.str(), " [INFO] hello\n");
    Exporter{}.exportLogEntry(program, kept, settings.exportSettings);
    EXPECT_EQ(program.str(), "[INFO] hello\n");
    settings.exportSettings.keepRecognizedText = false;
    EXPECT_FALSE(LogAnalyzer(settings).getCurrentParser()->parseLine("[INFO] hello", 1, "input").value().raw);

    settings.lineParsePattern = "^only (.*)$";
    settings.clearFieldMappings().addFieldMapping(LogEntryField::MESSAGE, 1);
    auto parser = RegexLogParserFactory{}.createParser(settings);
    ASSERT_TRUE(parser);
    EXPECT_FALSE(parser->parseLine("[INFO] hello", 1, "input"));
    EXPECT_EQ(parser->parseLine("only hello", 1, "input").value().message, "hello");
}

TEST_F(KnownFormatsTest, JsonAndLogfmtShareFieldMappingsAndFieldErrors) {
    settings.parserErrorAction = ParserErrorAction::Ignore;
    settings.customLogLevelMappings["notice"] = WARNING;
    for (auto& mapping : settings.fieldMappings) {
        mapping.key = std::array{"when", "priority", "body"}[*mapping.groupIndex - 1];
    }
    auto parser = RegexLogParserFactory{}.createParser(settings);
    JsonLogParser json(settings.customLogLevelMappings, ParserErrorAction::Ignore, {}, false, settings.fieldMappings);
    for (const auto line : {R"({"time":"2026-12-29T13:07:05Z","level":"error","msg":"boom","code":7})",
                            R"(  {  "when":1,"priority":"notice","body":"x=y","msg":"custom"})",
                            R"({"ts":0,"level":"bad","msg":"message"})", "{ }", R"({"bad":)", R"({"time":null})"}) {
        SCOPED_TRACE(line);
        EXPECT_EQ(parser->processLine(line, 17, "f"), json.processLine(line, 17, "f"));
    }
    const auto entry = parser->parseLine("when=1 priority=notice body=ok msg=custom", 1, "f");
    ASSERT_TRUE(entry);
    EXPECT_FALSE(entry->hasParsingErrors()) << entry->getParsingErrorsAsString();
    EXPECT_EQ(entry->timestamp, system_clock::time_point{1s});
    EXPECT_EQ(entry->level, WARNING);
    EXPECT_EQ(entry->message, "ok");
    EXPECT_EQ(entry->customFields.at("msg"), "custom");
    for (const auto line : {"Dec 29 13:07:05 host app[7]: priority=notice body=ok", R"(2026-12-29T13:07:05Z {"priority":"notice","body":"ok"})"}) {
        EXPECT_EQ(parser->parseLine(line, 1, "f").value().level, WARNING) << line;
    }
    const auto partial = parser->parseLine("level=error msg=failed", 2, "f");
    ASSERT_TRUE(partial);
    EXPECT_EQ(partial->getParsingErrorsAsString(), "Missing 'timestamp' field");
    EXPECT_EQ(parser->parseLine("when=1 body=ok", 3, "f").value().message, "ok");
    EXPECT_EQ(parser->parseLine("when=1 text=ok", 4, "f").value().getParsingErrorsAsString(), "Line does not match log pattern: when=1 text=ok");
}

TEST_F(KnownFormatsTest, LogfmtReadsCompleteUtf8LinesAndDecodesQuotedValues) {
    auto parser = RegexLogParserFactory{}.createParser(settings);
    const auto entry = parser->parseLine(
        R"(ts=1 lvl=info host=web msg=unused msg="a\"b\\c\n\t\r\u03A9\uD83D\uDE80" _flag @a.b/c-d=д empty= y=yes y=no)", 1, "f");
    ASSERT_TRUE(entry) << entry.error().message;
    EXPECT_EQ(entry->timestamp, system_clock::time_point{1s});
    EXPECT_EQ(entry->level, INFO);
    EXPECT_EQ(entry->host, "web");
    EXPECT_EQ(entry->message, "a\"b\\c\n\t\rΩ🚀");
    EXPECT_EQ(entry->customFields, (std::map<std::string, std::string>{
        {"_flag", "true"}, {"@a.b/c-d", "д"}, {"empty", ""}, {"y", "no"}}));
    EXPECT_EQ(parser->parseLine("ts=0 lvl=info msg=\"a\tb\"", 1, "f").value().message, "a\tb");
    EXPECT_FALSE(KnownFormats::parseLogfmt(""));
    const auto nested = parser->parseLine(R"(time=1 level=info message="port=9 id=2" port=22)", 2, "f");
    ASSERT_TRUE(nested);
    EXPECT_EQ(nested->customFields.at("port"), "22");
    EXPECT_EQ(nested->customFields.at("id"), "2");
    const auto keys = parser->parseLine(
        R"("request id"="r 2" "ts"=1 lvl=warn msg=first "m\u0073g"=last 用户=小王 名.前缀/a-1=ok 完成 "a\"b"=c)", 3, "f");
    ASSERT_TRUE(keys) << keys.error().message;
    EXPECT_EQ(keys->level, WARNING);
    EXPECT_EQ(keys->message, "last");
    EXPECT_EQ(keys->customFields, (std::map<std::string, std::string>{
        {"用户", "小王"}, {"request id", "r 2"}, {"名.前缀/a-1", "ok"}, {"完成", "true"}, {"a\"b", "c"}}));
    EXPECT_EQ(parser->parseLine("[INFO][用户] ok", 4, "f").value().message, "[用户] ok");
    for (const auto line : {"first ts=0 lvl=info msg=a", "foo =a ts=0 lvl=info msg=a", "a=1 ts=0 lvl=info", "ts=0 lvl=info msg=\xff",
                            "ts=0 lvl=info msg=ok \xff=1", "ts=0 lvl=info msg=ok a\u00a0b=2", "用户 ts=0 lvl=info msg=a",
                            R"(ts=0 lvl=info msg=ok "no end=2)", R"(ts=0 lvl=info msg=ok "key")",
                            R"(ts=0 lvl=info msg=ok "bad\q"=1)", R"(ts=0 lvl=info msg=ok "\uD800"=2)",
                            "ts=0 lvl=info msg=ok 1key=no", R"(ts=0 lvl=info msg="oops)", R"(ts=0 lvl=info msg="ok"bad)",
                            R"(ts=0 lvl=info msg="bad\q")", R"(ts=0 lvl=info msg="bad\uDE80")"}) {
        SCOPED_TRACE(line);
        const auto rejected = parser->parseLine(line, 1, "f");
        ASSERT_FALSE(rejected);
        EXPECT_TRUE(rejected.error().message.starts_with("Line does not match log pattern:"));
    }
}

TEST_F(KnownFormatsTest, WebQuotesStayLiteralAndMissingValuesStayAbsent) {
    settings.customLogLevelMappings[""] = INFO;
    auto parser = RegexLogParserFactory{}.createParser(settings);
    const auto entry = parser->parseLine(
        R"(host ident a b [29/Dec/2026:13:07:05 +0000] "GET /x?y=\"z\" HTTP/2" 304 - "a\\" "ua\"b" ignored)", 1, "f");
    ASSERT_TRUE(entry) << entry.error().message;
    EXPECT_EQ(entry->message, R"(GET /x?y=\"z\" HTTP/2)");
    EXPECT_EQ(entry->level, INFO);
    EXPECT_EQ(entry->customFields, (std::map<std::string, std::string>{
        {"user", "a b"}, {"status", "304"}, {"method", "GET"}, {"path", R"(/x?y=\"z\")"},
        {"referer", R"(a\\)"}, {"user_agent", R"(ua\"b)"}}));
    const auto missing = parser->parseLine(R"(- - - [29/Dec/2026:13:07:05 +0000] "-" 400 -)", 2, "f");
    ASSERT_TRUE(missing);
    EXPECT_FALSE(missing->host);
    EXPECT_TRUE(missing->message.empty());
    EXPECT_EQ(missing->customFields, (std::map<std::string, std::string>{{"status", "400"}}));
    const auto simple = parser->parseLine(R"(host - Lee [Ops] [29/Dec/2026:13:07:05 +0000] "GET /old?a=b" 200 1)", 3, "f");
    ASSERT_TRUE(simple);
    EXPECT_EQ(simple->customFields.at("user"), "Lee [Ops]");
    EXPECT_EQ(simple->customFields.at("method"), "GET");
    EXPECT_EQ(simple->customFields.at("path"), "/old?a=b");
    EXPECT_FALSE(parser->parseLine(R"(host - user [29/Dec/2026:13:07:05 +0000] "GET /" 4000 0)", 5, "f"));
}

TEST_F(KnownFormatsTest, EmbeddedAccessLinesKeepTheOuterHeader) {
    auto parser = RegexLogParserFactory{}.createParser(settings);
    const std::string request = R"(192.0.2.8 - bob [29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 503 12)";
    for (const std::string prefix : {"[ERROR] - ", "ERROR 2026-12-29 13:07:05 ", "2026-12-29T13:07:05Z ERROR - ",
                                     "2026-12-29T13:07:05Z - ERROR - ", "2026-12-29T13:07:05Z 192.0.2.7 - ERROR - ",
                                     "2026-12-29T13:07:05Z [192.0.2.7] - ERROR - "}) {
        SCOPED_TRACE(prefix);
        const auto entry = parser->parseLine(prefix + request, 1, "f");
        ASSERT_TRUE(entry) << entry.error().message;
        if (prefix.starts_with('[')) EXPECT_FALSE(entry->timestamp);
        else EXPECT_EQ(entry->timestamp, base);
        EXPECT_EQ(entry->level, ERROR);
        EXPECT_EQ(entry->message, request);
        EXPECT_FALSE(entry->host);
        EXPECT_TRUE(entry->customFields.empty());
    }
    for (const std::string text : {"nginx: " + request, "192.0.2.20 nginx: " + request, "192.0.2.20 nginx: rejected " + request.substr(12),
                                    "[2001:db8::7]: " + request, "2001:db8::7]:4711 - " + request, "[192.0.2.7]:4711 - " + request}) {
        const auto program = parser->parseLine("2026-12-29T13:07:05Z " + text, 1, "f");
        ASSERT_TRUE(program);
        EXPECT_EQ(program->timestamp, base);
        EXPECT_EQ(program->message, text);
    }
    const auto access = parser->parseLine("nginx: " + request, 1, "f");
    ASSERT_TRUE(access);
    EXPECT_EQ(access->host, "192.0.2.8");
    const auto outer = parser->parseLine(R"(2026-12-29T13:07:05Z [ERROR] - worker [29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" - -)", 1, "f");
    ASSERT_TRUE(outer);
    EXPECT_EQ(outer->timestamp, base);
    EXPECT_EQ(outer->level, ERROR);
    for (const std::string names : {"192.0.2.8 remote bob ", ""}) {
        const auto ident = parser->parseLine(
            "2026-12-29T13:07:05Z shop - [ERROR] " + names + R"([29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 503 12)", 1, "f");
        ASSERT_TRUE(ident);
        EXPECT_EQ(ident->timestamp, base);
        EXPECT_EQ(ident->level, ERROR);
        EXPECT_EQ(ident->module, "shop");
    }

    const auto php = parser->parseLine("PHP Warning:  rejected " + request + " in import.php on line 31", 1, "f");
    ASSERT_TRUE(php);
    EXPECT_EQ(php->level, WARNING);
    EXPECT_EQ(php->module, "PHP");
    EXPECT_EQ(php->message, "rejected " + request + " in import.php on line 31");

    const auto proxyErr = parser->parseLine("2026-12-29T13:07:05+00:00 192.0.2.20 proxy[47]: ERROR: rejected " + request, 1, "f");
    ASSERT_TRUE(proxyErr);
    EXPECT_EQ(proxyErr->timestamp, base);
    EXPECT_EQ(proxyErr->level, ERROR);
    EXPECT_EQ(proxyErr->host, "192.0.2.20");
    EXPECT_EQ(proxyErr->module, "proxy");
    EXPECT_EQ(proxyErr->customFields.at("pid"), "47");
    EXPECT_EQ(proxyErr->message, "rejected " + request);

    const auto proxyPlain = parser->parseLine("2026-12-29T13:07:05+00:00 192.0.2.20 proxy[47]: rejected " + request, 1, "f");
    ASSERT_TRUE(proxyPlain);
    EXPECT_EQ(proxyPlain->timestamp, base);
    EXPECT_EQ(proxyPlain->level, UNKNOWN);
    EXPECT_EQ(proxyPlain->host, "192.0.2.20");
    EXPECT_EQ(proxyPlain->module, "proxy");
    EXPECT_EQ(proxyPlain->customFields.at("pid"), "47");
    EXPECT_EQ(proxyPlain->message, "rejected " + request);

    const auto loggerErr = parser->parseLine("2026-12-29T13:07:05+00:00 billing.api - ERROR - " + request, 1, "f");
    ASSERT_TRUE(loggerErr);
    EXPECT_EQ(loggerErr->timestamp, base);
    EXPECT_EQ(loggerErr->level, ERROR);
    EXPECT_EQ(loggerErr->module, "billing.api");
    EXPECT_EQ(loggerErr->message, request);

    const auto threadErr = parser->parseLine("2026-12-29T13:07:05Z [main] - ERROR - " + request, 1, "f");
    ASSERT_TRUE(threadErr);
    EXPECT_EQ(threadErr->timestamp, base);
    EXPECT_EQ(threadErr->level, ERROR);
    EXPECT_EQ(threadErr->threadId, "main");
    EXPECT_EQ(threadErr->message, request);

    const std::string tail = R"([29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 503 12)";
    const auto upperLevel = parser->parseLine("ERROR - request failed " + tail, 1, "f");
    ASSERT_TRUE(upperLevel);
    EXPECT_EQ(upperLevel->level, ERROR);
    EXPECT_EQ(upperLevel->message, "request failed " + tail);
    const auto bracketLevel = parser->parseLine("[error] - request failed " + tail, 1, "f");
    ASSERT_TRUE(bracketLevel);
    EXPECT_EQ(bracketLevel->level, ERROR);
    EXPECT_EQ(bracketLevel->message, "request failed " + tail);
    const auto infoEmbedded = parser->parseLine("info - 192.0.2.1 - jane " + tail, 1, "f");
    ASSERT_TRUE(infoEmbedded);
    EXPECT_EQ(infoEmbedded->level, INFO);
    EXPECT_EQ(infoEmbedded->message, "192.0.2.1 - jane " + tail);

    // An address remains the client even when a custom level mapping names it.
    settings.customLogLevelMappings = {{"10.0.0.1", ERROR}, {"DEAD", ERROR}};
    auto mapped = RegexLogParserFactory{}.createParser(settings);
    for (const auto& [line, host] : std::vector<std::pair<std::string, std::string>>{
             {R"(10.0.0.1 - - [29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 503 12)", "10.0.0.1"},
             {R"(10.0.0.1 - Anna - Maria [29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 503 12)", "10.0.0.1"},
             {R"(2026-12-29T13:07:05Z 10.0.0.1 - Anna - Maria [29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 503 12)", "10.0.0.1"},
             {R"(DEAD:beef::1 - - [29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 503 12)", "DEAD:beef::1"},
             {R"(DEAD:beef::1 joe tom [29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 503 12)", "DEAD:beef::1"},
             {R"(2026-12-29T13:07:05Z DEAD:beef::1 joe tom [29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 503 12)", "DEAD:beef::1"}}) {
        SCOPED_TRACE(line);
        const auto entry = mapped->parseLine(line, 1, "f");
        ASSERT_TRUE(entry) << entry.error().message;
        EXPECT_EQ(entry->level, UNKNOWN);
        EXPECT_EQ(entry->host, host);
        EXPECT_EQ(entry->customFields.at("status"), "503");
    }

    // The 1.0.0 three-argument overload remains addressable as a typed function pointer.
    bool (*read)(std::string_view, LogEntry&, bool) = KnownFormats::parseAccessLog;
    LogEntry direct;
    ASSERT_TRUE(read(R"(web - jane [29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 200 4)", direct, true));
    EXPECT_EQ(direct.host, "web");
    EXPECT_EQ(direct.customFields.at("user"), "jane");
    EXPECT_EQ(direct.message, "GET / HTTP/1.1");
    LogEntry bare;
    ASSERT_TRUE(read(R"(web - jane [29/Dec/2026:13:00:00 +0000] "GET / HTTP/1.1" 200 4)", bare, false));
    EXPECT_TRUE(bare.customFields.empty());
}

TEST_F(KnownFormatsTest, TimeAndHeaderBoundaries) {
    auto parser = RegexLogParserFactory{}.createParser(settings);
    for (const auto& [line, when] : std::vector<std::pair<std::string, system_clock::time_point>>{
        {"2026-12-29T13:07:05.123456789+03: INFO x", base - 3h + 123456789ns},
        {"2026/12/29 13:07:05,9 +03:00|info | x", base - 3h + 900ms},
        {"2026-12-29 13:07:05 GMT\t(info) x", base},
        {"2026-12-29 13:07:05Z < INFO > x", base},
        {"2026-12-29 13:07:05 [ info ] : x", base},
        {"Tue Dec 29 13:07:05 2026 [ info ] x", base},
        {"[Tue Dec 29 13:07:05,123456 2026]: info - x", base + 123456us},
        {"[2026-12-29T13:07:05-02:30] - INFO\tx", base + 150min}}) {
        SCOPED_TRACE(line);
        const auto entry = parser->parseLine(line, 1, "f");
        ASSERT_TRUE(entry) << entry.error().message;
        EXPECT_EQ(entry->timestamp, when);
        EXPECT_EQ(entry->level, INFO);
        EXPECT_EQ(entry->message, "x");
    }
    EXPECT_EQ(parser->parseLine("Dec 9 13:07:05", 1, "f").value().message, "");
    const auto packed = parser->parseLine("2026-12-29 13:07:05 app|ERROR|down", 1, "f").value();
    EXPECT_EQ(packed.module, "app");
    EXPECT_EQ(packed.level, ERROR);
    EXPECT_EQ(packed.message, "down");
    for (const std::string month : {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"}) {
        const auto entry = parser->parseLine("28-" + month + "-2026 13:07:05 INFO x", 1, "f");
        ASSERT_TRUE(entry) << month;
        EXPECT_EQ(Utils::formatTimestamp(entry->timestamp.value(), "%d-%b-%Y"), "28-" + month + "-2026");
    }
    for (const auto line : {"2026-02-29T13:07:05Z INFO x", "2026-12-29T13:07:60 x", "[2026-12-29T13:07:05Z INFO x",
                            "28-anF-2026 13:07:05 INFO x", "30-Feb-2026 13:07:05 INFO x", "anF 28 13:07:05 host app: x", "Tue DecX29 13:07:05 2026 x",
                            "2026-12-29 13:07:05. x", "2026-12-29 13:07:05.1234567890 x", "2026/12/29 13:07:05suffix",
                            "2026-12-29T13:07:05+03:60 x", "Dec 32 13:07:05 x", "Tue dec 29 13:07:05 2026 x",
                            "XYZ Dec 29 13:07:05 2026 x", "INFO plain text", "app.ERROR: boom", "[app::error] boom",
                            "Dec 29 13:07:05.1234567890 host app: x"}) {
        EXPECT_FALSE(parser->parseLine(line, 2, "f")) << line;
    }
}

TEST_F(KnownFormatsTest, AZoneInTheLineReplacesTheLocalZone) {
    ::setenv("TZ", "<+05>-5", 1);
    ::tzset();
    auto parser = RegexLogParserFactory{}.createParser(settings);
    for (const auto& [line, when] : std::vector<std::pair<std::string_view, system_clock::time_point>>{
        {"2026-12-29 13:07:05Z INFO x", base}, {"2026-12-29 13:07:05 UTC INFO x", base}, {"2026-12-29 13:07:05 GMT [1] INFO x", base},
        {"2026-12-29 13:07:05+03 INFO x", base - 3h}, {"2026-12-29 13:07:05 +03 [1] INFO x", base - 3h},
        {"2026-12-29 13:07:05 +0300 INFO x", base - 3h}, {"[29-Dec-2026 13:07:05 UTC] PHP Notice:  x", base},
        // Names of other zones are not converted.
        {"[29-Dec-2026 13:07:05 Europe/Istanbul] PHP Notice:  x", base - 5h},
        {"29-Dec-2026 13:07:05 INFO x", base - 5h}, {"Tue Dec 29 13:07:05 2026 INFO x", base - 5h}, {"2026/12/29 13:07:05 INFO x", base - 5h},
        {"Tue Dec 29 13:07:05 2026 UTC INFO x", base}, {"Tue Dec 29 13:07:05 2026 +0300 INFO x", base - 3h},
        {"Dec 29 13:07:05.5 UTC: INFO: x", Utils::parseTimeWithFormats("Dec 29 13:07:05 UTC", {"%b %d %H:%M:%S %Z"}).value() + 500ms},
        {"Dec 29 13:07:05.5: INFO: x", Utils::parseTimeWithFormats("Dec 29 13:07:05", {"%b %d %H:%M:%S"}).value() + 500ms}}) {
        SCOPED_TRACE(line);
        const auto entry = parser->parseLine(line, 1, "f");
        ASSERT_TRUE(entry) << entry.error().message;
        EXPECT_EQ(entry->timestamp, when);
        EXPECT_EQ(entry->level, INFO);
        EXPECT_EQ(entry->message, "x");
    }
}

TEST_F(KnownFormatsTest, HeaderFieldsAndLevelPrecedence) {
    settings.customLogLevelMappings = {{"", INFO}, {"err", DEBUG}, {"notice", UNKNOWN}, {"30", INFO}};
    auto parser = RegexLogParserFactory{}.createParser(settings);
    const auto log = [&](std::string_view line) { return parser->parseLine(line, 5, "f").value(); };
    const auto repeated = log("Dec 29 13:07:05 host last message repeated 2 times");
    EXPECT_EQ(repeated.host, "host");
    EXPECT_FALSE(repeated.module);
    EXPECT_EQ(repeated.message, "last message repeated 2 times");
    EXPECT_EQ(repeated.level, INFO);
    EXPECT_EQ(log("Dec 29 13:07:05 host [error] failed").level, ERROR);
    EXPECT_EQ(log("Dec 29 13:07:05 4711 : no year").timestamp, repeated.timestamp);
    EXPECT_EQ(log("Dec 29 13:07:05 host app[74]: 2026-12-29T13:07:04Z started").level, INFO);
    EXPECT_EQ(log(R"(Dec 29 13:07:05 host app[74]: {"level":"odd","msg":"x"})").level, INFO);
    EXPECT_EQ(log("2026-12-29T13:07:05Z INFO level=error msg=x").level, INFO);
    for (const auto line : {"2026-12-29T13:07:05.134567890Z [2026-12-29 13:07:30] local.ERROR: refused",
                            "2026-12-29T13:07:05.134567890Z [2026-12-29T13:07:05+05:30] local.ERROR: refused"}) {
        const auto docker = log(line);
        EXPECT_EQ(docker.timestamp, base + 134567890ns);
        EXPECT_EQ(docker.level, ERROR);
        EXPECT_EQ(docker.module, "local");
        EXPECT_EQ(docker.message, "refused");
    }
    EXPECT_EQ(log("2026-12-29T13:07:05Z [core:30] ready").module, "core");
    EXPECT_EQ(log("2026-12-29T13:07:05Z [29-Dec-2026 13:07:20 app:warn] slow").level, WARNING);
    EXPECT_EQ(log(R"(Dec 29 13:07:05 host app[74]: [notice] {"level":"error","msg":"x"})").level, UNKNOWN);
    EXPECT_EQ(log("Dec 29 13:07:05 host app[74]: level=err msg=x").level, DEBUG);
    const auto syslog = log("2026-12-29T13:07:05Z host db[5]: [ERR] pid=4 bytes=7");
    EXPECT_EQ(syslog.module, "db");
    EXPECT_EQ(syslog.customFields.at("pid"), "5");
    EXPECT_EQ(syslog.customFields.at("bytes"), "7");
    EXPECT_EQ(syslog.level, DEBUG);
    EXPECT_EQ(log("Dec 29 13:07:05 host db: ERROR on disk").message, "ERROR on disk");
    const auto cron = log("Dec 29 13:07:05 host CROND[7]: (alert) CMD (notify)");
    EXPECT_EQ(cron.message, "(alert) CMD (notify)");
    EXPECT_EQ(cron.level, INFO);
    EXPECT_EQ(log("2026-12-29 13:07:05 unknown host").level, INFO);
    EXPECT_EQ(log("2026-12-29 13:07:05 [unknown] ERROR: lost").threadId, "unknown");
    EXPECT_EQ(log("2026-12-29T13:07:05Z host db: hello").message, "host db: hello");
    EXPECT_EQ(log("[2026-12-29T13:07:05+03] host db[1]: hello").message, "host db[1]: hello");
    EXPECT_EQ(log("Dec 29 13:07:05 ERROR hello").message, "hello");
    EXPECT_EQ(log("[2026-12-29 13:07:05] [ core : error ] x").module, "core");
    EXPECT_EQ(log("[ERROR][2026-12-29T13:07:05] x").timestamp, base);
    EXPECT_EQ(log("[2026-12-29 13:07:05][ERROR][step four] x").message, "[step four] x");
    EXPECT_EQ(log("2026-12-29 13:07:05 [first] [second] ERROR hello").threadId, "first");
    EXPECT_EQ(log("[2026-12-29 13:07:05] [first] [second] ERROR hello").module, "first");
    EXPECT_EQ(log("2026-12-29 13:07:05 [a] [b] [c] ERROR hello").message, "[a] [b] [c] ERROR hello");
    const auto application = log("2026-12-29 13:07:05 [main] app.db [ERR] hello");
    EXPECT_EQ(application.threadId, "main");
    EXPECT_EQ(application.module, "app.db");
    EXPECT_EQ(application.level, DEBUG);
    EXPECT_EQ(application.message, "hello");
    const auto pipes = log("2026-12-29 13:07:05 | app.db | [main] | info | up");
    EXPECT_EQ(pipes.module, "app.db");
    EXPECT_EQ(pipes.threadId, "main");
    EXPECT_EQ(pipes.level, INFO);
    EXPECT_EQ(pipes.message, "up");
    EXPECT_FALSE(parser->parseLine("[\v] hello", 5, "f"));
    settings.customLogLevelMappings = {{"unknown", WARNING}, {"trivial", UNKNOWN}};
    parser = RegexLogParserFactory{}.createParser(settings);
    EXPECT_EQ(log("[unknown] hello").level, WARNING);
    EXPECT_EQ(log("[trivial] hello").message, "hello");
}

TEST_F(KnownFormatsTest, MappingsRespectDiagnosticNamesAndProcessIds) {
    settings.customLogLevelMappings = {{"7", DEBUG}, {"04", TRACE}, {"error", CRITICAL}, {"warning", ERROR}, {"FATAL ERROR", CRITICAL},
                                       {"fail", DEBUG}, {"DPANIC", ERROR}, {"fine", TRACE}, {"unknown", WARNING}};
    auto parser = RegexLogParserFactory{}.createParser(settings);
    const auto log = [&](std::string_view line) { return parser->parseLine(line, 1, "f").value(); };
    const auto pg = log("2026-12-29 13:07:05 UTC [7] joe@shop ERROR:  denied");
    EXPECT_EQ(pg.threadId, "7");
    EXPECT_EQ(pg.module, "joe@shop");
    EXPECT_EQ(pg.level, CRITICAL);
    EXPECT_EQ(pg.message, "denied");
    EXPECT_EQ(log("2026-12-29 13:07:05 UTC [7] @ FATAL:  bad").level, FATAL);
    const auto plain = log("2026-12-29 13:07:05 UTC [7] ERROR:  denied");
    EXPECT_EQ(plain.threadId, "7");
    EXPECT_FALSE(plain.module);
    EXPECT_EQ(plain.level, CRITICAL);
    EXPECT_EQ(plain.message, "denied");
    EXPECT_EQ(log("2026-12-29 13:07:05 UTC:::1:joe@shop:[7]:ERROR:  denied").level, CRITICAL);
    EXPECT_EQ(log("2026-12-29 13:07:05 [7] [unknown]@[unknown] FATAL:  bad").level, FATAL);
    const auto worker = log("[2026-12-29 13:07:05 +0000] [7] [ERROR] failed");
    EXPECT_EQ(worker.threadId, "7");
    EXPECT_EQ(worker.level, CRITICAL);
    EXPECT_EQ(worker.message, "failed");
    const auto columns = log("2026-12-29 13:07:05 | 7 | app.db | ERROR | down");
    EXPECT_EQ(columns.threadId, "7");
    EXPECT_EQ(columns.module, "app.db");
    EXPECT_EQ(columns.level, CRITICAL);
    for (const auto line : {"2026-12-31 23:04:37,699 - billing.api - 7 WARNING: retrying", "2026-12-31 23:04:37 - billing.api - 7 WARNING retrying"}) {
        const auto process = log(line);
        EXPECT_EQ(process.level, ERROR);
        EXPECT_EQ(process.module, "billing.api");
        EXPECT_EQ(process.threadId, "7");
        EXPECT_EQ(process.message, "retrying");
    }
    EXPECT_EQ(log("2026-12-31 23:04:37 - billing.api - 7 retrying").level, DEBUG);
    EXPECT_EQ(log("2026-12-31 23:04:37 - billing.api - 7 [04] retrying").level, DEBUG);
    EXPECT_EQ(log("2026-12-31 23:04:37 billing.api [7] WARNING rate rising").level, DEBUG);
    EXPECT_EQ(log("2026-12-31 23:04:37 - billing.api - info WARNING counter reset").level, INFO);
    EXPECT_EQ(log("2026-12-31 23:04:37 - 7 WARNING retrying").threadId, "7");
    EXPECT_EQ(log("2026-12-31 23:04:37 [812] - 7 WARNING: retrying").level, ERROR);
    EXPECT_EQ(log("2026-12-31 23:04:37 [7] - 04 TRACE rate rising").threadId, "7");
    EXPECT_EQ(log("2026-12-31 23:04:37 worker[812]: - 7 [WARNING] retrying").threadId, "812");
    // No later name takes the number here, so it stays the level.
    EXPECT_NE(log("2026-12-31 23:04:37 [main] billing.api - 7 ERROR: refused").level, UNKNOWN);
    EXPECT_NE(log("Dec 31 23:04:37 host app[812]: billing.api - 7 ERROR: refused").level, UNKNOWN);
    EXPECT_EQ(log("2026-12-29 13:07:05 <7> [ERROR] down").level, DEBUG);
    EXPECT_EQ(log("2026-12-29 13:07:05 <7> [812] ERROR: down").level, DEBUG);
    EXPECT_EQ(log("2026-12-29 13:07:05 [worker:7] [812] ERROR: down").module, "worker");
    EXPECT_EQ(log("2026-12-29 13:07:05 INFO [812] ERROR: down").level, INFO);
    EXPECT_EQ(log("2026-12-29 13:07:05 [INFO] [ERROR] down").level, INFO);
    EXPECT_EQ(log("2026-12-29 13:07:05 [ 7 ] [ERROR] down").threadId, "7");
    EXPECT_EQ(log("2026-12-29 13:07:05 [7] ERROR rate down").level, DEBUG);
    EXPECT_EQ(log("2026-12-29 13:07:05 [7] joe@shop ERROR rate down").level, DEBUG);
    EXPECT_EQ(log("2026-12-29 13:07:05 [7] joe@shop DETAIL:  note").level, DEBUG);
    EXPECT_EQ(log("[7] hello").level, DEBUG);
    EXPECT_EQ(log("Dec 29 13:07:05 host postgres[74]: 2026-12-29 13:07:04 UTC [7] joe@shop FATAL:  bad").level, FATAL);
    EXPECT_EQ(log("Dec 29 13:07:05 host app[74]: [2026-12-29 13:07:04] [ERROR] failed").level, CRITICAL);
    EXPECT_EQ(log("Dec 29 13:07:05 host php-fpm: PHP Fatal error:  failed").level, CRITICAL);
    EXPECT_EQ(log("[29-Dec-2026 13:07:05 UTC] PHP Warning:  missing").level, ERROR);
    EXPECT_EQ(log("[29-Dec-2026 13:07:05 UTC] PHP Fatal error:  missing").level, CRITICAL);
    EXPECT_EQ(log("[29-Dec-2026 13:07:05 UTC] PHP Notice:  missing").level, INFO);
    EXPECT_EQ(log("PHP Warning:  missing").level, ERROR);
    EXPECT_EQ(log("PHP Fatal error:  failed").level, CRITICAL);
    EXPECT_EQ(log("fail: Hosting[2]").level, DEBUG);
    EXPECT_EQ(log("2026-12-29 13:07:05\tDPANIC\tfault").level, ERROR);
    EXPECT_EQ(log("29-Dec-2026 13:07:05 FINE [main] open").level, TRACE);
    EXPECT_EQ(log("2026-12-29 13:07:05.1 UNKNOWN: link").level, WARNING);
}

TEST_F(KnownFormatsTest, InputNamesAreIndependentOfFilterNames) {
    auto parser = RegexLogParserFactory{}.createParser(settings);
    for (const auto& [name, level] : std::map<std::string, LogLevel>{
        {"EMERG", FATAL}, {"emergency", FATAL}, {"PANIC", FATAL}, {"FTL", FATAL}, {"alert", CRITICAL}, {"crit", CRITICAL},
        {"ERR", ERROR}, {"Severe", ERROR}, {"WRN", WARNING}, {"Notice", INFO}, {"INF", INFO}, {"information", INFO},
        {"DBG", DEBUG}, {"Verbose", DEBUG}, {"VRB", DEBUG}, {"DDEBUG", DEBUG}, {"SUBDEBUG", DEBUG},
        {"DEBUG1", DEBUG}, {"DEBUG2", DEBUG}, {"debug3", DEBUG}, {"DEBUG4", DEBUG}, {"DEBUG5", DEBUG},
        {"trc", TRACE}, {"TRACE1", TRACE}, {"trace2", TRACE},
        {"TRACE3", TRACE}, {"TRACE4", TRACE}, {"TRACE5", TRACE}, {"TRACE6", TRACE}, {"TRACE7", TRACE}, {"TRACE8", TRACE}}) {
        SCOPED_TRACE(name);
        const auto entry = parser->parseLine("[" + name + "] text", 1, "f");
        ASSERT_TRUE(entry);
        EXPECT_EQ(entry->level, level);
        EXPECT_EQ(Utils::stringToLogLevel(name), UNKNOWN);
    }
    EXPECT_FALSE(parser->parseLine("[TRACE9] text", 1, "f"));
    for (const auto* name : {"fail", "dbug", "trce", "DPANIC", "FINE", "FINER", "FINEST", "CONFIG"}) {
        EXPECT_EQ(Utils::stringToLogLevel(name), UNKNOWN);
        EXPECT_FALSE(parser->parseLine(std::string(R"({"ts":1,"level":")") + name + R"(","msg":"x"})", 1, "f"));
    }
    EXPECT_EQ(Utils::findLogLevel("INF", {}, {{"inf", ERROR}}), ERROR);
    EXPECT_EQ(Utils::findLogLevel("INF", {{"inf", DEBUG}}, {{"inf", ERROR}}), DEBUG);
}

TEST_F(KnownFormatsTest, ClonesKeepTheMessagePairSwitchAndOnlyRetainRequestedText) {
    settings.exportSettings.keepRecognizedText = false;
    for (const auto format : {ExportFormat::CSV, ExportFormat::NDJSON, ExportFormat::JSON, ExportFormat::XML, ExportFormat::PLAINTEXT}) {
        settings.exportSettings.format = format;
        settings.exportSettings.textFormatString = "{message}";
        auto parser = DefaultLogParser::create(settings).value();
        parser->setMessageKvParsing(false);
        auto clone = parser->clone();
        const auto entry = clone->parseLine("Dec 29 13:07:05 host ssh[7]: msg port=22", 4, "f");
        ASSERT_TRUE(entry);
        EXPECT_FALSE(entry->raw);
        EXPECT_EQ(entry->module, "ssh");
        EXPECT_TRUE(entry->customFields.empty());
        const auto web = clone->parseLine("h - - [29/Dec/2026:13:07:06 +0300] \"GET / HTTP/1.1\" 500 12", 5, "f");
        ASSERT_TRUE(web);
        EXPECT_EQ(web->message, "GET / HTTP/1.1");
        EXPECT_TRUE(web->customFields.empty());
        const auto pg = clone->parseLine("2026-12-29 13:07:05 UTC:db.test(50332):joe@db:[7]:LOG:  ready", 6, "f");
        ASSERT_TRUE(pg);
        EXPECT_EQ(pg->host, "db.test");
        EXPECT_TRUE(pg->customFields.empty());
    }
}

TEST_F(KnownFormatsTest, MultilineUsesTheFirstLineAndReportsTruncationOnce) {
    settings.logEntryStartPattern = R"(^(\[|\{|ts=))";
    settings.exportSettings.textFormatString = "{raw}";
    auto parser = RegexLogParserFactory{}.createParser(settings);
    std::istringstream input("\n[WARN] note=\"one\ntwo\"\n\n"
                             "{\"ts\":0,\"level\":\"INFO\",\"msg\":\"json\"}\nstack\n"
                             "ts=1 lvl=info msg=logfmt\nmore\n");
    std::vector<LogEntry> entries;
    parser->processStream(input, [&](auto result) {
        ASSERT_TRUE(result) << result.error().message;
        entries.push_back(std::move(*result));
    }, "f");
    ASSERT_EQ(entries.size(), 3u);
    EXPECT_EQ(entries[0].sourceLineNumber, 2u);
    EXPECT_EQ(entries[0].customFields.at("note"), "one\ntwo");
    EXPECT_EQ(entries[0].raw, "[WARN] note=\"one\ntwo\"\n");
    EXPECT_EQ(entries[1].message, "json\nstack");
    EXPECT_EQ(entries[2].message, "logfmt\nmore");

    settings.parserErrorAction = ParserErrorAction::Ignore;
    settings.maxMultilineBufferSize = 12;
    auto limited = RegexLogParserFactory{}.createParser(settings);
    EXPECT_FALSE(limited->processLine("[INFO] x", 1, "f"));
    EXPECT_FALSE(limited->processLine("12345", 2, "f"));
    auto flushed = limited->flushRemaining();
    ASSERT_EQ(flushed.size(), 1u);
    ASSERT_TRUE(flushed[0]);
    EXPECT_EQ(flushed[0]->message, "x\n123");
    EXPECT_EQ(flushed[0]->raw, "[INFO] x\n123");
    ASSERT_EQ(flushed[0]->parsingErrors.size(), 1u);
    EXPECT_EQ(flushed[0]->parsingErrors.front().code, Code::BufferLimitExceeded);
}

TEST_F(KnownFormatsTest, LocaleDoesNotChangeRecognition) {
    const std::string previous = std::setlocale(LC_ALL, nullptr);
    const auto read = [&] {
        auto parser = RegexLogParserFactory{}.createParser(settings);
        std::vector<LogEntry> result;
        for (const auto line : {"[INFO] x", "<info> x", "Dec 29 13:07:05 host app: info: x",
                                "[Tue Dec 29 13:07:05 2026] [info] x", "ts=0 lvl=INFO msg=x"}) {
            auto entry = parser->parseLine(line, 1, "f");
            EXPECT_TRUE(entry) << line;
            if (entry) {
                EXPECT_EQ(entry->level, INFO);
                result.push_back(std::move(*entry));
            }
        }
        return result;
    };
    std::setlocale(LC_ALL, "C");
    const auto classic = read();
    if (!std::setlocale(LC_ALL, "tr_TR.UTF-8")) {
        std::setlocale(LC_ALL, previous.c_str());
        GTEST_SKIP() << "tr_TR.UTF-8 is unavailable";
    }
    const auto turkish = read();
    std::setlocale(LC_ALL, previous.c_str());
    EXPECT_EQ(classic, turkish);
}

TEST_F(KnownFormatsTest, EveryPrefixAndRandomByteEdits) {
    auto parser = RegexLogParserFactory{}.createParser(settings);
    std::vector<std::string_view> lines{unknownLevel};
    for (const auto& example : examples()) lines.push_back(example.line);
    lines.insert(lines.end(), std::begin(unknown), std::end(unknown));
    const auto tryLine = [&](std::string_view line) {
        const auto result = parser->processLine(line, 42, "mixed");
        if (result && *result) EXPECT_FALSE((*result)->hasParsingErrors());
        EXPECT_EQ(parser->getCurrentBufferedLineCount(), 0u);
    };
    for (const auto line : lines) {
        for (size_t end = 0; end <= line.size(); ++end) tryLine(line.substr(0, end));
    }
    std::mt19937 random(419);
    for (int i = 0; i < 1000; ++i) {
        std::string line(lines[random() % lines.size()]);
        for (int change = 0; change < 3; ++change) {
            const auto pos = random() % (line.size() + 1);
            line.replace(pos, random() % 3, 1, static_cast<char>(random()));
        }
        tryLine(line);
    }
}

TEST_F(KnownFormatsTest, ManyTimesInOneLineDoNotNest) {
    const auto parser = RegexLogParserFactory{}.createParser(settings);
    for (const auto header : {"2026-12-29T13:07:05Z worker[82]: ", "2026-12-29 13:07:05 "}) {
        std::string message;
        for (int i = 0; i < 20'000; ++i) message += header;
        message += "[ERROR] offline";
        const auto entry = parser->parseLine("2026-12-29T13:07:05Z app[74]: " + message, 1, "f");
        ASSERT_TRUE(entry);
        EXPECT_EQ(entry->module, "app");
        EXPECT_EQ(entry->level, UNKNOWN);
        EXPECT_EQ(entry->message, message);
    }
}

TEST_F(KnownFormatsTest, FiveMiBMessages) {
    settings.exportSettings.keepRecognizedText = false;
    auto parser = RegexLogParserFactory{}.createParser(settings);
    const std::string message(5 * 1024 * 1024, 'x');
    const auto check = [&](const std::string& line) {
        const auto entry = parser->parseLine(line, 1, "f");
        ASSERT_TRUE(entry) << entry.error().message;
        EXPECT_EQ(entry->message, message);
        EXPECT_FALSE(entry->raw);
    };
    check("2026-12-29 13:07:05 ERROR: " + message);
    check(R"({"ts":0,"level":"info","msg":")" + message + R"("})");
    check(R"(web - - [29/Dec/2026:13:07:06 +0300] ")" + message + R"(" 500 12 "-" "curl")");
    check("ts=0 lvl=info msg=\"" + message + '"');
    check("Dec 29 13:07:05 host sshd[812]: " + message);
    check("2026/12/29 13:07:05 " + message);
    check("[INFO] " + message);
    EXPECT_FALSE(parser->parseLine(message, 1, "f"));
}

} // namespace
