// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "core/log/known_formats.h"
#include "config/common_types.h"
#include "core/log/parser_utils.h"
#include "utils/ip_address.h"
#include "utils/string.h"
#include "utils/time.h"
#include <algorithm>
#include <chrono>
#include <string_view>
#include <utility>

namespace KnownFormats {
namespace {

using std::string_view;
constexpr string_view blanks = " \t";

bool digit(char c) { return c >= '0' && c <= '9'; }

bool digits(string_view text) {
    return !text.empty() && std::ranges::all_of(text, digit);
}

bool take(string_view& text, char c) {
    if (!text.starts_with(c)) return false;
    text.remove_prefix(1);
    return true;
}

bool skipBlanks(string_view& text, bool* sawTab = nullptr) {
    const auto size = text.size();
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        if (sawTab && text.front() == '\t') *sawTab = true;
        text.remove_prefix(1);
    }
    return text.size() != size;
}

string_view trimBlanks(string_view text) {
    skipBlanks(text);
    return text.empty() ? text : text.substr(0, text.find_last_not_of(blanks) + 1);
}

string_view word(string_view& text) {
    size_t n = 0;
    while (n < text.size() && text[n] != ' ' && text[n] != '\t') ++n;
    const auto part = text.substr(0, n);
    text.remove_prefix(part.size());
    skipBlanks(text);
    return part;
}

std::optional<string_view> quoted(string_view& text, bool logfmt = false) {
    if (!take(text, '"')) return std::nullopt;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '"') {
            const auto value = text.substr(0, i);
            text.remove_prefix(i + 1);
            return value;
        }
        // Skipping a pair also handles an even run of backslashes before a closing quote.
        if (text[i] == '\\') {
            if (++i == text.size() || (logfmt && !string_view("\"\\ntru").contains(text[i]))) break;
        }
    }
    return std::nullopt;
}

bool keyStart(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '@';
}

bool capitals(string_view name) {
    bool upper = false;
    for (const char c : name) {
        if (c >= 'a' && c <= 'z') return false;
        if (c >= 'A' && c <= 'Z') upper = true;
    }
    return upper;
}

// Whether a text in double quotes starts here and goes on behind the end
bool openQuote(string_view text) {
    for (auto start = text.find('"'); start != string_view::npos; start = text.find('"')) {
        text.remove_prefix(start);
        if (!quoted(text)) return true;
    }
    return false;
}

// sshd[812]: or kernel:, but not the address 2001:db8::
bool endsTag(string_view text) { return text.size() > 1 && text.ends_with(':') && !text.ends_with("::"); }

bool isIpAddress(string_view s) {
    return s.size() < 46 && (s.contains('.') || s.contains(':')) && Utils::parseIpAddress(std::string(s));
}

int monthNumber(string_view name) { // Three letters
    const auto place = string_view("JanFebMarAprMayJunJulAugSepOctNovDec").find(name);
    return place == string_view::npos || place % 3 != 0 ? 0 : static_cast<int>(place / 3) + 1;
}

std::string isoTime(string_view year, int month, string_view day, string_view clock) {
    std::string iso(year);
    iso += '-';
    iso += static_cast<char>('0' + month / 10);
    iso += static_cast<char>('0' + month % 10);
    iso += '-';
    iso += day.front() == ' ' ? '0' : day.front();
    iso += day.back();
    iso += 'T';
    iso += clock;
    return iso;
}

} // namespace

bool startsJsonObject(std::string_view line) {
    skipBlanks(line);
    if (!take(line, '{')) return false;
    skipBlanks(line);
    return line.starts_with('"') || line.starts_with('}');
}

bool parseAccessLog(std::string_view line, LogEntry& entry, bool customFields) {
    return parseAccessLog(line, entry, customFields, {});
}

bool parseAccessLog(std::string_view line, LogEntry& entry, bool customFields, const LevelMappings& levels) {
    const auto original = line;
    string_view names, date, request, status, bytes;
    for (auto pos = line.find('['); pos != string_view::npos; pos = line.find('[', pos + 1)) {
        date = line.substr(pos + 1);
        if (pos == 0 || !blanks.contains(line[pos - 1]) || date.size() < 27 || date[2] != '/' || date[6] != '/' ||
            date[11] != ':' || date[17] != ':' || date[20] != ' ' || (date[21] != '+' && date[21] != '-') || date[26] != ']') continue;
        // The visitor chooses the user name, which can hold a date too. The request, its status and its size follow the real one.
        auto rest = date.substr(27);
        const auto text = skipBlanks(rest) ? quoted(rest) : std::nullopt;
        if (!text || !skipBlanks(rest)) continue;
        request = *text;
        status = word(rest);
        bytes = word(rest);
        if ((status != "-" && (status.size() != 3 || !digits(status))) || (bytes != "-" && !digits(bytes))) continue;
        names = line.substr(0, line.find_last_not_of(blanks, pos - 1) + 1);
        line = rest;
        break;
    }
    // A quote within a word, as in the user o"neil, opens nothing.
    const char* open = nullptr;
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i] == '\\') ++i;
        else if (names[i] == '"' && (open || i == 0 || !(keyStart(names[i - 1]) || digit(names[i - 1])))) open = open ? nullptr : &names[i];
    }
    const auto address = [](string_view list) {
        if (list.ends_with(',')) list.remove_suffix(1);
        list.remove_prefix(list.find_last_of(", \t") + 1);
        // A load balancer can add the client's port: 192.0.2.4:4711 or [2001:db8::7]:4711
        if (const auto end = list.find("]:"); end != string_view::npos && list.starts_with('[') && list.find(':') < end &&
                                              digits(list.substr(end + 2))) list = list.substr(1, end - 1);
        else if (const auto colon = list.find(':'); colon != string_view::npos && digits(list.substr(colon + 1))) list = list.substr(0, colon);
        // Squid writes "unknown" for a hidden client, nginx "unix:" for one behind a Unix socket.
        return list == "unknown" || list == "unix:" || isIpAddress(list);
    };
    // nginx writes the addresses of $http_x_forwarded_for with commas: 203.0.113.3, 192.0.2.4
    const auto column = [&] {
        auto list = word(names);
        while (list.ends_with(',')) {
            auto rest = names;
            const auto next = word(rest);
            if (!address(next)) break;
            list = {list.data(), static_cast<size_t>(next.data() + next.size() - list.data())};
            names = rest;
        }
        return list;
    };
    auto host = column();
    // docker logs -t puts a timestamp in front.
    const bool docker = host.size() >= 19 && host[10] == 'T' && Utils::parseISO8601(std::string(host));
    // Gunicorn leaves out the client behind a Unix socket: " - - [...]"
    const bool socket = original.substr(docker ? host.size() + 1 : 0).starts_with(" - ");
    if (socket) host = "-";
    else if (docker) host = column();
    auto ident = column();
    const auto tag = [&](string_view name) { return endsTag(name) && !address(name); };
    if (docker && (tag(host) || tag(ident))) return false; // The line of a program, not of a container: nginx: 192.0.2.8 - -
    if (host.empty() || ident.empty() || ident == "|" || names.empty()) return false;
    // The user may contain " [" or " - ", and Apache writes "" for an empty one.
    auto user = names;
    const auto third = word(names);
    const auto colon = host.find(':');
    // An address after name:port is the client. In 192.0.2.7:4711 - jane doe the port is the client's.
    const bool vhostPort = !names.empty() && colon != string_view::npos && colon != 0 && digits(host.substr(colon + 1)) && address(ident);
    // A name, a dash and a user are an access line, but in "ERROR - request failed [" the first word is a level.
    const auto grouped = [](string_view text) { return string_view("[<(").contains(text.front()); };
    const bool label = (grouped(host) || endsTag(host)) && !address(host); // [main] or app:, but not [2001:db8::7]:4711 or unix:
    const bool plain = ident == "-" && !(docker && (label || grouped(user))) &&
                       (names.empty() || !(socket || label || user.contains(" - ") || host.contains('|') || (capitals(host) && !address(host))));
    if (!plain && !vhostPort && (docker || !address(host))) {
        LogEntry header;
        if (parseLevelAndTime(original, levels, header, false) &&
            (!docker || header.module || (!address(host) && header.level != LogLevel::UNKNOWN))) return false;
    }
    string_view vhost = "-";
    if (!names.empty() && (vhostPort || third == "-")) {
        vhost = std::exchange(host, std::exchange(ident, third));
        user = names;
    } else if (docker && ident != "-" && !address(host)) {
        return false;
    }
    // Only a user name behind "192.0.2.8 - " can hold another "-". A program quotes a request: ERRO[0042] upstream 192.0.2.8 - - [...]
    if ((user.contains(" - ") || user.ends_with(" -")) && (ident != "-" || !address(host))) return false;
    // A date after an open quote belongs to a request or an agent, unless the quote is in the user name.
    if (open && open < user.data()) return false;

    // 29/Dec/2026:13:07:06 +0300]
    const auto month = monthNumber(date.substr(3, 3));
    if (!month) return false;
    auto iso = isoTime(date.substr(7, 4), month, date.substr(0, 2), date.substr(12, 8));
    iso.append(date.substr(21, 5));
    const auto timestamp = Utils::parseISO8601(iso);
    if (!timestamp) return false;
    std::optional<string_view> referer, agent;
    if (line.starts_with('"')) {
        referer = quoted(line);
        if (!referer || !skipBlanks(line) || !(agent = quoted(line))) return false;
    }

    entry.timestamp = *timestamp;
    if (host != "-") entry.host = host;
    if (request != "-") entry.message = request;
    const auto field = [&](const char* key, string_view value) {
        if (customFields && value != "-") entry.customFields.emplace(key, value);
    };
    field("vhost", vhost);
    field("status", status);
    field("bytes", bytes);
    field("user", user);
    if (referer) field("referer", *referer);
    if (agent) field("user_agent", *agent);

    auto parts = request;
    const auto method = word(parts);
    const auto path = word(parts);
    const bool simple = method == "GET" && path.starts_with('/') && parts.empty();
    if (simple || (!method.empty() && parts.starts_with("HTTP/") && parts.size() > 5 &&
                   parts.find_first_of(blanks) == string_view::npos)) {
        field("method", method);
        field("path", path);
    }
    return true;
}

bool startsLogfmt(std::string_view line) {
    const auto equals = line.find('=');
    return equals != string_view::npos && (line.starts_with('"') || line.substr(0, equals).find_first_of(blanks) == string_view::npos);
}

std::optional<nlohmann::json> parseLogfmt(std::string_view line) {
    auto rest = line;
    const auto decode = [&](bool key) -> nlohmann::json {
        const auto start = rest;
        const auto text = quoted(rest, true);
        if (!text || (key && (text->empty() || !rest.starts_with('=')))) return {};
        if (!text->contains('\\')) return *text;
        // The JSON decoder handles Unicode escapes, including surrogate pairs.
        return nlohmann::json::parse(start.substr(0, text->size() + 2), nullptr, false);
    };
    nlohmann::json pairs;
    while (!rest.empty()) {
        string_view key;
        nlohmann::json name;
        if (rest.starts_with('"')) {
            name = decode(true);
            if (!name.is_string()) return std::nullopt;
            key = name.get_ref<const std::string&>();
        } else {
            size_t n = 0;
            while (n < rest.size()) {
                const auto length = rest[n] == '@' || rest[n] == '/' ? 1 : Utils::keyCharLength(rest.substr(n));
                if (!length || (n == 0 && length == 1 && !keyStart(rest[n]))) break;
                n += length;
            }
            if (n == 0) return std::nullopt;
            key = rest.substr(0, n);
            rest.remove_prefix(n);
        }
        if (!take(rest, '=')) {
            if (pairs.empty()) return std::nullopt;
            pairs[key] = "true";
        } else if (rest.starts_with('"')) {
            auto value = decode(false);
            if (!value.is_string()) return std::nullopt;
            pairs[key] = std::move(value);
        } else {
            const auto value = rest.substr(0, rest.find_first_of(blanks));
            if (value.contains('"')) return std::nullopt;
            pairs[key] = value;
            rest.remove_prefix(value.size());
        }
        if (!rest.empty() && !skipBlanks(rest)) return std::nullopt;
    }
    if (pairs.empty() || !Utils::isValidUtf8(line)) return std::nullopt;
    return pairs;
}

namespace {

enum class TimeKind { None, Plain, Bracketed, BracketedWeekday, DayFirst, Yearless, Iso, IsoWithOffset };

struct Time {
    std::chrono::system_clock::time_point value;
    TimeKind kind = TimeKind::Plain;
    bool marked = false;
    bool zoned = false; // Only set for a date without a year.
    string_view message;
};

bool takeFraction(string_view& text, string_view& fraction) {
    if (!text.starts_with('.') && !text.starts_with(',')) return true;
    size_t end = 1;
    while (end < text.size() && digit(text[end])) ++end;
    if (end == 1 || end > 10) return false;
    fraction = text.substr(0, end);
    text.remove_prefix(end);
    return true;
}

bool timeBoundary(string_view text) {
    return text.empty() || string_view(" \t:|]").contains(text.front());
}

bool takeUtc(string_view& text) {
    if (!(text.starts_with(" UTC") || text.starts_with(" GMT")) || !timeBoundary(text.substr(4))) return false;
    text.remove_prefix(4);
    return true;
}

// The length of +03, +0300 or +03:00
size_t offsetLength(string_view zone) {
    if (zone.size() < 3 || (zone[0] != '+' && zone[0] != '-') || !digits(zone.substr(1, 2))) return 0;
    if (zone.size() > 4 && digits(zone.substr(3, 2))) return 5;
    if (zone.size() > 5 && zone[3] == ':' && digits(zone.substr(4, 2))) return 6;
    return 3;
}

// PostgreSQL writes the process after the zone: +03 [812]
bool processFollows(string_view text) {
    if (!text.starts_with(" [")) return false;
    const auto end = text.find(']');
    return end != string_view::npos && digits(text.substr(2, end - 2));
}

// After a blank, a signed number can also start the message: "-12 degrees".
bool spacedOffset(string_view zone, size_t length) {
    if (zone.substr(1, 2) > "14") return false;
    if (length == 3) return processFollows(zone.substr(3));
    const auto minutes = zone.substr(length - 2, 2);
    return timeBoundary(zone.substr(length)) && (minutes == "00" || minutes == "15" || minutes == "30" || minutes == "45");
}

// Reads the zone behind a time with a year and converts both.
bool readZonedTime(string_view& text, std::string& iso, Time& time) {
    auto zone = text;
    const bool spaced = take(zone, ' ');
    if (takeUtc(text)) {
        iso += 'Z';
    } else if (!spaced && zone.starts_with('Z') && timeBoundary(zone.substr(1))) {
        iso += 'Z';
        text = zone.substr(1);
    } else if (const auto length = offsetLength(zone); length != 0 && (!spaced || spacedOffset(zone, length))) {
        iso += zone.substr(0, length);
        text = zone.substr(length);
        if (time.kind == TimeKind::Iso) time.kind = TimeKind::IsoWithOffset;
    }
    const auto parsed = Utils::parseISO8601(iso);
    if (!parsed) return false;
    time.value = *parsed;
    return true;
}

bool numericTime(string_view& text, Time& time) {
    if (text.size() < 19 || text[16] != ':' || text[4] != text[7] || (text[4] != '-' && text[4] != '/')) return false;
    if (text[10] == 'T' && text[4] == '-') time.kind = TimeKind::Iso;
    else if (text[10] != ' ') return false;
    std::string iso(text.substr(0, 19));
    iso[4] = iso[7] = '-';
    iso[10] = 'T';
    // MariaDB pads the hour with a blank.
    if (iso[11] == ' ') iso[11] = '0';
    text.remove_prefix(19);
    string_view fraction;
    if (!takeFraction(text, fraction)) return false;
    iso += fraction;
    return readZonedTime(text, iso, time);
}

// 29-Dec-2026 13:07:05, as Tomcat and PHP write it
bool dayFirstTime(string_view& text, Time& time, bool bracketed) {
    if (text.size() < 20 || text[2] != '-' || text[6] != '-' || text[11] != ' ' || !digit(text[0])) return false;
    const int month = monthNumber(text.substr(3, 3));
    if (!month) return false;
    auto iso = isoTime(text.substr(7, 4), month, text.substr(0, 2), text.substr(12, 8));
    text.remove_prefix(20);
    string_view fraction;
    if (!takeFraction(text, fraction)) return false;
    iso += fraction;
    if (!readZonedTime(text, iso, time)) return false;
    time.kind = TimeKind::DayFirst;
    // PHP names the zone inside the brackets. Without a table of zones the time counts as local.
    if (const auto end = text.find_first_of(" \t]", 1);
        bracketed && text.starts_with(' ') && end != string_view::npos && text[end] == ']') text.remove_prefix(end);
    return true;
}

bool namedTime(string_view& text, Time& time) {
    const auto fits = [&] { return text.size() >= 14 && text[3] == ' '; };
    if (!fits()) return false; // Most texts leave here.
    static constexpr string_view days[]{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    bool withYear = std::ranges::contains(days, text.substr(0, 3));
    if (withYear) text.remove_prefix(4);

    // Dec 29 13:07:05, Dec  9 13:07:05 or Dec 9 13:07:05
    if (!fits()) return false;
    const int month = monthNumber(text.substr(0, 3));
    text.remove_prefix(text[5] == ' ' ? 3 : 4);
    if (text.size() < 11 || text[2] != ' ' || text[5] != ':' || text[8] != ':') return false;
    const auto day = text.substr(0, 2);
    const auto clock = text.substr(3, 8);
    if (!month || !(digit(day[0]) || day[0] == ' ') || !digit(day[1])) return false;
    text.remove_prefix(11);
    string_view fraction;
    if (!takeFraction(text, fraction)) return false;
    // The log file of sudo can have the year: Dec 29 13:07:05 2026 : ann : TTY=pts/0
    if (text.size() > 7 && text.starts_with(" 20") && digits(text.substr(3, 2)) && text.substr(5, 3) == " : ") withYear = true;
    if (withYear) {
        if (!take(text, ' ') || text.size() < 4) return false;
        auto iso = isoTime(text.substr(0, 4), month, day, clock);
        iso += fraction;
        text.remove_prefix(4);
        return readZonedTime(text, iso, time);
    }

    if (!digits(clock.substr(0, 2)) || !digits(clock.substr(3, 2)) || !digits(clock.substr(6, 2))) return false;
    const auto number = [](string_view s) { return (s[0] == ' ' ? 0 : (s[0] - '0') * 10) + (s[1] - '0'); };
    std::tm tm{};
    tm.tm_mon = month - 1;
    tm.tm_mday = number(day);
    tm.tm_hour = number(clock);
    tm.tm_min = number(clock.substr(3));
    tm.tm_sec = number(clock.substr(6));
    // Cisco: Dec 29 13:07:05.123 UTC: %SYS-5-CONFIG_I: ...
    const auto offset = takeUtc(text) ? std::optional(std::chrono::minutes(0)) : std::nullopt;
    const auto whole = Utils::detail::resolveYearlessTime(tm, std::chrono::system_clock::now(), offset);
    if (!whole) return false;
    int nanos = 0;
    for (size_t i = 1; i <= 9; ++i) nanos = nanos * 10 + (i < fraction.size() ? fraction[i] - '0' : 0);
    time.kind = TimeKind::Yearless;
    time.zoned = offset.has_value();
    time.value = *whole + std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::nanoseconds(nanos));
    return true;
}

// A tab, a pipe or a spaced dash can introduce a level or follow a logger name. After a level, a second dash belongs to the message.
bool skipSeparators(string_view& text, bool afterLevel = false) {
    bool separated = false, taken = false;
    while (!text.empty()) {
        const bool spaced = skipBlanks(text, &separated);
        const bool dash = spaced && text.size() > 1 && text.front() == '-' && blanks.contains(text[1]);
        if ((!dash && !text.starts_with('|')) || (dash && afterLevel && taken)) break;
        text.remove_prefix(1);
        separated = taken = true;
    }
    return separated;
}

// After a blank, the colon of "::1" or ":8080" belongs to the message.
bool takeHeaderColon(string_view& text) {
    auto after = text;
    const bool spaced = skipBlanks(after);
    if (!take(after, ':') || (spaced && !after.empty() && !blanks.contains(after.front()))) return false;
    text = after;
    return true;
}

std::optional<Time> takeTime(string_view& line) {
    auto text = line;
    const bool bracketed = take(text, '[');
    Time time;
    if (text.size() < 3) return std::nullopt;
    const bool numeric = digit(text.front()) && text[2] != '-';
    if (!(numeric ? numericTime(text, time) : text[2] == '-' ? dayFirstTime(text, time, bracketed)
                                                            : namedTime(text, time))) return std::nullopt;
    if (bracketed) {
        if (!take(text, ']')) return std::nullopt;
        // Only a date with a weekday, such as the kernel's, has left the kind at its default.
        time.kind = !numeric && time.kind == TimeKind::Plain ? TimeKind::BracketedWeekday : TimeKind::Bracketed;
    }
    // Elasticsearch writes [time][level][module] without blanks.
    if (!(timeBoundary(text) || (bracketed && text.starts_with('['))) || text.starts_with(']')) return std::nullopt;
    const bool colon = takeHeaderColon(text);
    const auto message = text;
    time.marked = skipSeparators(text) || colon;
    if (numeric && line[bracketed ? 5 : 4] == '/') { // Go's standard logger puts the message directly after the clock.
        time.message = message;
        skipBlanks(time.message);
    } else time.message = text;
    line = text;
    return time;
}

struct Level {
    LogLevel value;
    string_view module;
    string_view message;
    bool explicitLevel; // Brackets or a separator also identify a level without a timestamp.
    bool adjacentColon;
    string_view number = {}; // Only a level mapping makes a number a level.
    string_view thread = {};
};

std::optional<Level> readLevel(string_view text, const LevelMappings& levels, TimeKind kind, bool marked = false) {
    if (text.empty()) return std::nullopt;
    const bool afterTime = kind != TimeKind::None;
    string_view name, module;
    bool explicitLevel = true;
    bool adjacentColon = false;
    const auto bracket = string_view("[<(").find(text.front());
    if (bracket != string_view::npos) {
        const auto end = text.find(string_view("]>)")[bracket]);
        if (end == string_view::npos) return std::nullopt;
        name = text.substr(1, end - 1);
        // Apache: [core:error], or [:error] without a module. The namespace [app::info] is no level.
        if (const auto colon = name.rfind(':');
            bracket == 0 && colon != string_view::npos && !name.substr(0, colon).ends_with(':')) {
            // The seconds of a second time are no mapped level: [2026-12-29 13:07:30] local.ERROR: refused
            if (auto inner = trimBlanks(name); afterTime && !levels.empty() && takeTime(inner) && inner.empty()) return std::nullopt;
            module = trimBlanks(name.substr(0, colon));
            name.remove_prefix(colon + 1);
        }
        text.remove_prefix(end + 1);
        // <error>text</error>, and PostgreSQL's [unknown]@[unknown] for missing names
        if (text.starts_with("@[") || (bracket != 0 && !timeBoundary(text) && !text.starts_with('['))) return std::nullopt;
        // Elasticsearch: [INFO ][o.e.n.Node    ] [node-1] started
        if (module.empty() && text.size() > 1 && text.front() == '[' && keyStart(text[1])) {
            const auto group = text.substr(1, text.find_first_of(" \t]") - 1);
            const auto close = text.find_first_not_of(blanks, group.size() + 1);
            if (close != string_view::npos && text[close] == ']') {
                module = group;
                text.remove_prefix(close + 1);
            }
        }
    } else {
        name = text.substr(0, text.find_first_of(" \t:"));
        name = name.substr(0, name.find('|'));
        text.remove_prefix(name.size());
        if (text.starts_with(':')) {
            if (const auto dot = name.rfind('.'); dot != string_view::npos && dot != 0 && capitals(name.substr(dot + 1))) {
                module = name.substr(0, dot);
                name.remove_prefix(dot + 1);
                explicitLevel = afterTime;
            } else {
                adjacentColon = text.size() > 1 && !blanks.contains(text[1]);
                if (adjacentColon && !capitals(name)) return std::nullopt; // The package info:amd64
            }
        } else {
            auto after = text;
            explicitLevel = marked || takeHeaderColon(after) || skipSeparators(after);
            if (!explicitLevel && !capitals(name)) return std::nullopt;
        }
    }
    const auto label = Utils::trim(std::string(name));
    if (label.empty() || openQuote(module)) return std::nullopt; // {"msg": "local.ERROR: closed", "level": "info"}
    auto value = Utils::findLogLevel(label, levels, Config::logLevelMap());
    // MySQL and PostgreSQL use these names for information. Elsewhere they are ordinary words.
    if (!value && afterTime && (bracket == 0 ? label == "Note" || label == "System" : label == "LOG" && text.starts_with(':'))) {
        value = LogLevel::INFO;
    }
    if (!value && bracket == string_view::npos) {
        auto rest = text;
        if (take(rest, ':') && skipBlanks(rest)) {
            const auto category = word(rest);
            const auto id = category.rfind('[');
            if (id != string_view::npos && id != 0 && category.ends_with(']') &&
                digits(category.substr(id + 1, category.size() - id - 2))) {
                if (label == "fail") value = LogLevel::ERROR;
                if (label == "dbug") value = LogLevel::DEBUG;
                if (label == "trce") value = LogLevel::TRACE;
            }
        } else if (text.starts_with('\t') && Utils::caseInsensitiveEquals(label, "DPANIC")) {
            value = LogLevel::CRITICAL;
        } else if (kind == TimeKind::DayFirst && skipBlanks(rest) && take(rest, '[') &&
                   !rest.starts_with(']') && rest.contains(']')) {
            if (label == "FINE" || label == "FINER") value = LogLevel::DEBUG;
            if (label == "FINEST") value = LogLevel::TRACE;
            if (label == "CONFIG") value = LogLevel::INFO;
        }
    }
    // PostgreSQL writes [unknown] for a missing name.
    if (!value || (value == LogLevel::UNKNOWN && !levels.contains(label))) return std::nullopt;
    // sudo names the account first, and it can be called info: info : TTY=pts/0 ; PWD=/ ; USER=root ; COMMAND=list
    if (text.starts_with(" : ") && text.contains(" ; USER=")) return std::nullopt;
    if (takeHeaderColon(text)) {
        if (afterTime) skipBlanks(text);
    } else skipSeparators(text, true);
    return Level{*value, module, text, explicitLevel, adjacentColon, digits(label) ? trimBlanks(name) : string_view{}};
}

void applyLevel(const Level& level, LogEntry& entry) {
    entry.level = level.value;
    if (!level.module.empty() && !entry.module) entry.module = level.module;
    if (!level.thread.empty()) entry.threadId = level.thread;
    entry.message = level.message;
}

bool qualifiedLogger(string_view name) {
    if (const auto colon = name.rfind(':'); colon != string_view::npos) {
        if (!digits(name.substr(colon + 1))) return false;
        name = name.substr(0, colon);
    }
    if (!name.contains('.') || digit(name.front())) return false;
    bool start = true;
    while (!name.empty()) {
        const char c = name.front();
        const auto length = c == '$' || c == '@' ? 1 : Utils::keyCharLength(name);
        if (!length || (start && (c == '.' || c == '-'))) return false;
        start = c == '.';
        name.remove_prefix(length);
    }
    return !start;
}

std::optional<Level> namedLevel(string_view text, TimeKind kind, const LevelMappings& levels);
std::optional<Level> phpLevel(string_view text, const LevelMappings& levels);
void timedHeader(string_view line, const Time& time, const LevelMappings& levels, LogEntry& entry, bool customFields, bool second = false);

// Behind a syslog tag or a docker logs -t time, a header with its own time gives the level only: the other fields belong to the first header.
bool takeSecondLevel(string_view text, const LevelMappings& levels, LogEntry& entry) {
    const auto time = takeTime(text);
    if (!time) return false;
    LogEntry nested;
    nested.level = entry.level; // stays if this header has no level either
    timedHeader(text, *time, levels, nested, false, true);
    entry.level = nested.level;
    return true;
}

bool syslogHeader(string_view text, const Time& time, const LevelMappings& levels, LogEntry& entry, bool customFields, bool second = false) {
    const auto kind = time.kind;
    const bool yearless = kind == TimeKind::Yearless;
    if (text.empty() || (!yearless && kind != TimeKind::Iso && kind != TimeKind::IsoWithOffset)) return false;
    const auto takeTag = [&](bool first) {
        auto tag = text.substr(0, text.find_first_of(blanks));
        // An entry in JSON or logfmt has no program: {"msg":"nginx[9]: ready"}, msg=worker[9]: level=info
        const auto name = tag.substr(0, tag.find(':'));
        if (tag.starts_with('[') || name.contains('"') || (first && !yearless && name.contains('='))) return false;
        // A PID ends the tag even in nginx:1.27[9]:ready.
        auto end = tag.find("]:");
        // macOS: com.apple.xpc.launchd[1] (com.apple.mdworker[812]): Service exited
        if (end == string_view::npos && tag.ends_with(']') && text.substr(tag.size()).starts_with(" (") && text.contains("): ")) end = tag.size() - 1;
        const auto open = tag.rfind('[', end);
        if (end != string_view::npos && open != string_view::npos && digits(tag.substr(open + 1, end - open - 1))) {
            entry.module = tag.substr(0, open);
            if (customFields) entry.customFields.emplace("pid", tag.substr(open + 1, end - open - 1));
            text.remove_prefix(end + 2);
        } else {
            const auto colon = tag.find(':');
            if (colon == string_view::npos || !colon || kind == TimeKind::Iso || (first && !yearless) ||
                readLevel(text, levels, kind)) return false;
            if (colon + 1 < tag.size()) {
                const auto level = readLevel(text.substr(colon + 1), levels, kind);
                if (level && level->explicitLevel) tag = tag.substr(0, colon + 1);
            }
            if (!endsTag(tag)) return false;
            entry.module = tag.substr(0, tag.size() - 1);
            text.remove_prefix(tag.size());
        }
        return true;
    };
    const bool alone = takeTag(true);
    if (!alone) {
        auto rest = text;
        const auto host = word(rest);
        const bool tag = endsTag(host); // [sshd]: is no host
        if ((!yearless && (tag || host.starts_with('['))) || host.contains('"')) return false;
        if (!tag) {
            text = rest;
            // Without a tag, a syslog line has only spaces between the time and the host. [main], --- and level=error are none.
            if (!takeTag(false) && (!yearless || time.marked || time.zoned || string_view("[-{").contains(host.front()) || host.contains('='))) return false;
            if (host != "-") entry.host = host;
        }
    }
    const bool kernel = entry.module == "kernel";
    auto body = text;
    const bool marked = skipSeparators(body);
    skipBlanks(text);
    string_view kernelPrefix;
    if (kernel) {
        // The uptime and the caller ID have no field, so they stay in the message.
        for (int part = 1; part <= 2 && body.starts_with('['); ++part) {
            const auto end = body.find(']');
            if (end == string_view::npos) break;
            auto group = body.substr(1, end - 1);
            skipBlanks(group);
            if (part == 1) {
                const auto dot = group.find('.');
                if (dot == string_view::npos || !digits(group.substr(0, dot)) || !digits(group.substr(dot + 1))) break;
            } else if (!(take(group, 'T') || take(group, 'C')) || !digits(group)) break;
            body.remove_prefix(end + 1);
            skipBlanks(body);
            kernelPrefix = text.substr(0, text.size() - body.size());
        }
    } else if (entry.module && text.starts_with('(') && text.find('(', 1) != string_view::npos) {
        // The first parentheses of a cron event hold the account: (root) BAD FILE MODE (/etc/crontab)
        const auto program = string_view(*entry.module).substr(entry.module->rfind('/') + 1);
        if (Utils::caseInsensitiveEquals(program, "cron") || Utils::caseInsensitiveEquals(program, "crond")) {
            entry.message = text;
            return true;
        }
    }
    entry.message = text;
    auto inner = body;
    // PostgreSQL numbers the lines that it sends to syslog: [4-1] 2026-12-29 13:07:04 UTC [82] ERROR:  denied
    if (const auto end = inner.starts_with('[') ? inner.find(']') : string_view::npos; end != string_view::npos) {
        auto number = inner.substr(1, end - 1);
        if (number.ends_with("-1")) number.remove_suffix(2); // The other parts of a long line have no header.
        if (digits(number)) {
            inner.remove_prefix(end + 1);
            skipBlanks(inner);
        }
    }
    if (!second && takeSecondLevel(inner, levels, entry)) return true;
    // Without a host, an application may have written the line: 2026-12-29T13:07:05 worker[82]: INFO ready
    const bool application = alone && !yearless;
    if (const auto level = readLevel(body, levels, kind, marked); level && (level->explicitLevel || application)) {
        // The tag is the module, so the logger of [core:error] has no field.
        const bool logger = entry.module && !level->module.empty() && (marked || string_view("[<(").contains(body.front()));
        if (logger || (marked && !application)) entry.level = level->value;
        else {
            applyLevel(*level, entry);
            entry.message.insert(0, kernelPrefix);
        }
    } else if (const auto php = phpLevel(body, levels)) {
        entry.level = php->value;
    } else if (const auto named = kernel ? std::nullopt : namedLevel(body, TimeKind::None, levels)) {
        auto group = body.substr(1);
        const bool timed = body.starts_with('[') && takeTime(group); // [2026-12-29 13:07:04 checkout]
        if (application && !timed && named->module.empty()) applyLevel(*named, entry);
        else if (timed || named->explicitLevel) entry.level = named->value;
    }
    return true;
}

// Amazon's PostgreSQL packs its header: 192.0.2.4(4711):user@database:[812]:ERROR:
bool postgresHeader(string_view line, const LevelMappings& levels, LogEntry& entry, bool customFields) {
    const auto first = line.substr(0, line.find_first_of(blanks));
    // From the right because the client can be IPv6
    const auto end = first.rfind("]:");
    const auto start = first.rfind(":[", end);
    const auto split = first.substr(0, start).rfind(':');
    if (end == string_view::npos || start == string_view::npos || split == string_view::npos || first.contains('"')) return false;
    auto client = first.substr(0, split), account = first.substr(split + 1, start - split - 1);
    const auto pid = first.substr(start + 2, end - start - 2);
    if (client.empty() && account == "@") account = {}; // A background process has no user and no database.
    else if (client.empty() || !account.contains('@') || account.starts_with('@') || account.ends_with('@')) return false;
    if (!digits(pid)) return false;
    const auto rest = line.substr(end + 2);
    const auto label = rest.substr(0, rest.find_first_of(blanks));
    if (!label.ends_with(':') || label.find(':') != label.size() - 1) return false;
    const auto level = readLevel(rest, levels, TimeKind::Plain);
    if (!level) return false;
    entry.threadId = pid;
    if (!account.empty()) entry.module = account;
    if (const auto open = client.rfind('('); open != string_view::npos && open != 0 && client.ends_with(')')) {
        const auto port = client.substr(open + 1, client.size() - open - 2);
        if (digits(port)) {
            if (customFields) entry.customFields.emplace("port", port);
            client = client.substr(0, open);
        }
    }
    if (!client.empty()) entry.host = client;
    applyLevel(*level, entry);
    return true;
}

// Up to two names in front of a level
std::optional<Level> namedLevel(string_view text, TimeKind kind, const LevelMappings& levels) {
    // PostgreSQL names the zone before the process: CET [812]. Some names have several offsets, so the time counts as local.
    static constexpr string_view zones[]{
        "ACDT", "ACST", "ADT", "AEDT", "AEST", "AKDT", "AKST", "AST", "AWST", "BST", "CAT", "CDT", "CEST",
        "CET", "CST", "ChST", "EAT", "EDT", "EEST", "EET", "EST", "HDT", "HKT", "HST", "IDT", "IST", "JST",
        "KST", "MDT", "MSK", "MST", "NDT", "NST", "NZDT", "NZST", "PDT", "PKT", "PST", "SAST", "SST", "WAT",
        "WEST", "WET", "WIB", "WIT", "WITA"};
    if (const auto zone = text.substr(0, text.find(' '));
        processFollows(text.substr(zone.size())) && std::ranges::contains(zones, zone)) word(text);
    const bool afterBracket = kind == TimeKind::Bracketed || kind == TimeKind::BracketedWeekday;
    string_view names[2], rest;
    int count = 0;
    bool firstGrouped = false, bare = false;
    for (int part = 1; part < 3 && !text.empty(); ++part) {
        const auto start = text;
        const auto end = text.front() == '[' ? text.find(']') : 0;
        if (end == string_view::npos) break;
        const bool grouped = end != 0 && !text.substr(end + 1).starts_with('@'); // PostgreSQL: [unknown]@[unknown]
        string_view name;
        bool tag = false;
        if (grouped) {
            name = trimBlanks(text.substr(1, end - 1));
            text.remove_prefix(end + 1);
            take(text, ':');
        } else {
            name = text.substr(0, text.find_first_of(blanks));
            name = name.substr(0, name.find('|'));
            if (name.empty() || name.size() == text.size()) break;
            text.remove_prefix(name.size());
            tag = name.size() > 1 && name.ends_with(':');
            if (tag) name.remove_suffix(1);
        }
        // In msg="retry ERROR: x" level=info the open quote starts a text, so its ERROR is not the level.
        if (openQuote(name)) break;
        // Two words without a separator are a header only if they are an ID and a dotted logger.
        if (!grouped && bare && !(digits(name) ? qualifiedLogger(names[0]) : digits(names[0]) && (tag || qualifiedLogger(name)))) break;
        const bool threadOnly = digits(names[0]) || (firstGrouped && !afterBracket);
        if (count == 1 && tag && !threadOnly && !qualifiedLogger(name)) {
            rest = start; // [app] db: error: refused
        } else if (!name.empty() && (count == 0 || grouped || std::ranges::any_of(name, [](unsigned char c) { return digit(c) || (keyStart(c) && c != '@') || c >= 0x80; }))) {
            // A mark such as ==> is no second name.
            if (count == 0) firstGrouped = grouped;
            names[count++] = name;
        }
        const bool marked = skipSeparators(text);
        bare = !grouped && !marked;
        if (bare && kind == TimeKind::None && !tag && !qualifiedLogger(name)) break; // Behind a tag: [db] last error: none
        if (auto level = readLevel(text, levels, TimeKind::Plain, marked)) {
            // app - 3 WARNING: refused: in front of a level, the dash alone does not make the process ID a mapped level.
            if (part == 1 && kind != TimeKind::None && !tag && !level->number.empty() && !readLevel(text, levels, TimeKind::Plain)) {
                if (const auto next = readLevel(level->message, levels, TimeKind::Plain);
                    next && next->number.empty() && (next->explicitLevel || !digits(name))) continue;
            }
            const bool dotted = qualifiedLogger(names[0]);
            // Log4j brackets only the thread: [2026-12-29 13:07:05] [main] app ERROR down
            bool threadFirst = firstGrouped && (!afterBracket || (count == 2 && !grouped &&
                                                               (keyStart(names[1].front()) || names[1].front() == '$' || Utils::keyCharLength(names[1]) > 1)));
            if (digits(names[0])) threadFirst = true;
            else if (digits(names[1])) threadFirst = false;
            else if (count == 2 && dotted != qualifiedLogger(names[1])) threadFirst = !dotted;
            else if (count == 1 && !level->module.empty()) threadFirst = true; // [main] [ERROR][app.db]
            auto thread = names[threadFirst ? 0 : 1], logger = names[threadFirst ? 1 : 0];
            // fail2ban pads its logger, so a long name touches the process: fail2ban.filterpyinotify[812]:
            if (const auto open = logger.rfind('['); tag && thread.empty() && open != string_view::npos && logger.ends_with(']') &&
                digits(logger.substr(open + 1, logger.size() - open - 2))) {
                thread = logger.substr(open + 1, logger.size() - open - 2);
                logger = logger.substr(0, open);
            }
            level->thread = thread;
            if (!logger.empty() && !digits(logger)) level->module = logger;
            if (!rest.empty()) level->message = rest;
            return level;
        }
    }
    return std::nullopt;
}

// PHP Fatal error:  Uncaught Error: boom
std::optional<Level> phpLevel(string_view text, const LevelMappings& levels) {
    constexpr std::pair<string_view, LogLevel> kinds[]{
        {"Fatal error", LogLevel::FATAL}, {"Recoverable fatal error", LogLevel::ERROR}, {"Parse error", LogLevel::ERROR},
        {"Warning", LogLevel::WARNING}, {"Notice", LogLevel::INFO}, {"Deprecated", LogLevel::INFO}};
    if (!text.starts_with("PHP ")) return std::nullopt;
    text.remove_prefix(4);
    const auto kind = std::ranges::find_if(kinds, [&](const auto& known) {
        return text.starts_with(known.first) && text.substr(known.first.size()).starts_with(": ");
    });
    if (kind == std::end(kinds)) return std::nullopt;
    text.remove_prefix(kind->first.size() + 1);
    skipBlanks(text);
    const auto mapped = levels.find(std::string(kind->first));
    return Level{mapped == levels.end() ? kind->second : mapped->second, "PHP", text, true, false};
}

void timedHeader(string_view line, const Time& time, const LevelMappings& levels, LogEntry& entry, bool customFields, bool second) {
    if (postgresHeader(line, levels, entry, customFields)) return;
    auto level = readLevel(line, levels, time.kind, time.marked);
    if (level && !level->number.empty()) { // [7] [ERROR] refused, - 7 ERROR refused: the number is a process.
        if (const auto named = namedLevel(line, time.kind, levels); named && named->thread.data() == level->number.data() &&
            (named->explicitLevel || !readLevel(line, levels, time.kind))) level = named;
    }
    if (!level) level = phpLevel(line, levels);
    if (!level && !second && syslogHeader(line, time, levels, entry, customFields)) return;
    if (!level) level = namedLevel(line, time.kind, levels);
    if (level) return applyLevel(*level, entry);
    if (second) {
        syslogHeader(line, time, levels, entry, customFields, true);
        return;
    }
    line = time.message;
    if (const auto end = line.find(']'); time.kind == TimeKind::Bracketed && line.starts_with('[') && end != string_view::npos) {
        if (const auto group = trimBlanks(line.substr(1, end - 1)); !group.empty()) {
            entry.module = group;
            line.remove_prefix(end + 1);
            take(line, ':');
            skipBlanks(line);
        }
    }
    entry.message = line;
    takeSecondLevel(line, levels, entry);
}

} // namespace

bool parseLevelAndTime(std::string_view line, const LevelMappings& levels, LogEntry& entry, bool customFields) {
    if (const auto time = takeTime(line)) {
        entry.timestamp = time->value;
        timedHeader(line, *time, levels, entry, customFields);
        return true;
    }

    if (const auto php = phpLevel(line, levels)) {
        applyLevel(*php, entry);
        return true;
    }
    const bool padded = skipBlanks(line);
    const auto level = readLevel(line, levels, TimeKind::None);
    if (!level) return false;
    auto message = level->message;
    auto after = message;
    skipSeparators(after);
    skipBlanks(message);
    if (const auto time = takeTime(after)) {
        entry.timestamp = time->value;
        message = time->message;
    } else if (padded || !level->explicitLevel) {
        return false;
    } else if (level->adjacentColon) {
        // Python logging writes LEVEL:logger:message without spaces.
        const auto end = message.find_first_of(" \t:");
        if (end != string_view::npos && end != 0 && message[end] == ':' && !message.substr(end).starts_with("://")) {
            entry.module = message.substr(0, end);
            message.remove_prefix(end + 1);
            skipBlanks(message);
        }
    }
    entry.level = level->value;
    if (!level->module.empty()) entry.module = level->module;
    entry.message = message;
    return true;
}

} // namespace KnownFormats
