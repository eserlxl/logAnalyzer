// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "core/log/parser_utils.h"
#include "utils/string.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <locale>
#include <string_view>

namespace Utils {

namespace {

bool isUtf8Continuation(unsigned char c) noexcept {
    return (c & 0xC0) == 0x80;
}

size_t utf8MultibyteLength(std::string_view text) noexcept {
    const auto lead = static_cast<unsigned char>(text.front());
    if (lead < 0xC2 || lead > 0xF4) return 0;
    if (text.size() < 2 || !isUtf8Continuation(text[1])) return 0;
    if (lead < 0xE0) return 2;
    if (text.size() < 3 || !isUtf8Continuation(text[2])) return 0;
    // Exclude overlong encodings, surrogates and values above U+10FFFF.
    const auto second = static_cast<unsigned char>(text[1]);
    if ((lead == 0xE0 && second < 0xA0) || (lead == 0xED && second >= 0xA0)) return 0;
    if (lead < 0xF0) return 3;
    if ((lead == 0xF0 && second < 0x90) || (lead == 0xF4 && second >= 0x90)) return 0;
    return text.size() >= 4 && isUtf8Continuation(text[3]) ? 4 : 0;
}

// Match UTF-8 directly so key boundaries do not depend on the process locale.
size_t unicodeSpaceLength(std::string_view text) noexcept {
    if (text.size() < 2) return 0;
    const auto* bytes = text.data();
    const auto lead = static_cast<unsigned char>(bytes[0]);
    const auto second = static_cast<unsigned char>(bytes[1]);
    if (lead == 0xC2) return second == 0x85 || second == 0xA0 ? 2 : 0;
    if (lead < 0xE1 || lead > 0xE3 || text.size() < 3) return 0;
    const auto last = static_cast<unsigned char>(bytes[2]);
    if (lead == 0xE1) return second == 0x9A && last == 0x80 ? 3 : 0;
    if (lead == 0xE3) return second == 0x80 && last == 0x80 ? 3 : 0;
    if (second == 0x80) {
        return (last >= 0x80 && last <= 0x8A) || last == 0xA8 || last == 0xA9 || last == 0xAF ? 3 : 0;
    }
    return second == 0x81 && last == 0x9F ? 3 : 0;
}

} // namespace

size_t keyCharLength(std::string_view text) noexcept {
    if (text.empty()) return 0;
    const auto c = static_cast<unsigned char>(text.front());
    if (c >= 0x80) [[unlikely]] {
        return unicodeSpaceLength(text) ? 0 : utf8MultibyteLength(text);
    }
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '_' || c == '.' || c == '-';
}

namespace {

bool isAsciiSpace(unsigned char c) noexcept {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

// A key, its equals sign and an unquoted value stand on one line.
bool isBlankInLine(unsigned char c) noexcept {
    return c == ' ' || c == '\t';
}

// Whether the text is an absolute folder, as in C:\Tmp\ or \\server\share\. Behind a separator the last backslash escapes
// a quote instead: C:\x.exe /k=\"/a b\". With a colon behind the one of C:\ or \\?\C:\ the text is a message:
// C:\x.py:9: split(\",\").
bool isWindowsFolder(std::string_view text) noexcept {
    const bool drive = text.size() > 2 && text.substr(1, 2) == ":\\";
    return (drive || text.starts_with("\\\\")) && !std::string_view(" =\\").contains(text[text.size() - 2]) &&
           text.find(':', drive ? 2 : 6) == std::string_view::npos;
}

// "status == 200" compares and "a => b" points somewhere. A mail header such as subject==?utf-8?Q?hi?= does assign.
bool isAssignment(std::string_view text, size_t equals) noexcept {
    const auto next = text.substr(equals + 1, 2);
    return next == "=?" || !(next.starts_with('=') || next.starts_with('>'));
}

// The place of the equals sign if the text begins with "key =", otherwise 0.
size_t pairAtStart(std::string_view text) noexcept {
    size_t pos = 0;
    while (const size_t length = keyCharLength(text.substr(pos))) {
        pos += length;
    }
    if (pos == 0) return 0;
    while (pos < text.size() && isBlankInLine(text[pos])) ++pos;
    return pos < text.size() && text[pos] == '=' ? pos : 0;
}

// 1 to 4 for a bracket that opens at this place, -1 to -4 for one that closes, otherwise 0. The signs < and > also compare
// and point somewhere, as in a < b, a>=b and p->f(). Outside of a value such as List<String> or <1@b.c>, so does n<m.
int bracketAt(std::string_view text, size_t pos, bool inValue) noexcept {
    const auto previous = [&]() -> unsigned char { return pos == 0 ? ' ' : text[pos - 1]; };
    const auto next = [&]() -> unsigned char { return pos + 1 == text.size() ? ' ' : text[pos + 1]; };
    switch (text[pos]) {
        case '(': return 1;
        case '[': return 2;
        case '{': return 3;
        case '<':
            if (inValue) return next() == '-' || next() == '=' ? 0 : 4;
            return std::isalpha(next()) && !std::isalnum(previous()) ? 4 : 0;
        case ')': return -1;
        case ']': return -2;
        case '}': return -3;
        case '>': return previous() == '-' || previous() == '=' || next() == '=' ? 0 : -4;
        default: return 0;
    }
}

// The brackets that a text opens and does not close, by kind, up to the place that a caller has asked for.
struct OpenBrackets {
    size_t pos;
    bool inValue;
    bool quoted = false; // As in {"a":"x}"}, while 15" is a length. Only in a value this hides the brackets.
    size_t outside = 0;  // The open < in front of the outermost (, [ or {. Inside of these, as in (n<5), the signs compare.
    std::array<size_t, 5> open{};

    size_t depth() const noexcept { return open[1] + open[2] + open[3]; }

    void readTo(size_t end, std::string_view text) noexcept {
        for (; pos < end; ++pos) {
            const unsigned char previous = pos == 0 ? ' ' : text[pos - 1];
            const auto behindWord = [&] { return std::isalnum(previous) != 0; };
            // In front of the value only a digit makes it a length, since f"{x}" is a text.
            if (text[pos] == '"' && (quoted || !(inValue ? behindWord() : std::isdigit(previous) != 0))) quoted = !quoted;
            const int bracket = quoted && inValue ? 0 : bracketAt(text, pos, inValue);
            if (bracket == 0) continue;
            const bool enclosed = depth() != 0;
            if (bracket > 0) {
                if (!enclosed) outside = open[4];
                ++open[bracket];
            } else if (open[-bracket] != 0) {
                --open[-bracket];
            } else if (inValue && (bracket == -1 || bracket == -2) && open[3 + bracket] != 0 && behindWord()) {
                --open[3 + bracket]; // [0;1), but not [^)]
            }
            if (enclosed && depth() == 0) open[4] = outside;
        }
    }
};

// Whether the semicolon at the end belongs to an entity such as &gt;, &#62; or &uuml;.
bool endsInEntity(std::string_view text) {
    static const std::regex entity = compileRegex("(#\\w{1,8}|amp|lt|gt|quot|apos|nbsp|copy|reg|euro|hellip|szlig|[lr][sd]quo|[mn]dash|"
                                                  "[A-Za-z](acute|grave|circ|uml|tilde|cedil|ring|slash));");
    const auto from = text.rfind('&');
    return from != std::string_view::npos && std::regex_match(text.begin() + from + 1, text.end(), entity);
}

} // namespace

bool isBlank(std::string_view text) {
    return std::ranges::all_of(text, [](unsigned char c) { return std::isspace(c) != 0; });
}

bool readLogLine(std::istream& input, std::string& line, bool firstLine) {
    // A stream with exceptions switched on throws after it has set its state, which decides here.
    try {
        std::getline(input, line);
    } catch (...) {
        if (input.good()) throw;
    }
    if (input.fail()) {
        // An unopened file buffer and a failed stdin read can both look like EOF.
        const auto* file = dynamic_cast<const std::filebuf*>(input.rdbuf());
        if (!input.eof() || (file && !file->is_open()) ||
            (&input == &std::cin && std::ferror(stdin) != 0)) {
            try {
                input.setstate(std::ios::badbit);
            } catch (const std::ios_base::failure&) {
            }
        }
        return false;
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    if (firstLine && line.size() >= 3 &&
        static_cast<unsigned char>(line[0]) == 0xEF &&
        static_cast<unsigned char>(line[1]) == 0xBB &&
        static_cast<unsigned char>(line[2]) == 0xBF) {
        line.erase(0, 3);
    }
    return true;
}

bool isValidUtf8(std::string_view text) {
    while (!text.empty()) {
        const size_t length = static_cast<unsigned char>(text.front()) < 0x80 ? 1 : utf8MultibyteLength(text);
        if (length == 0) return false;
        text.remove_prefix(length);
    }
    return true;
}

std::string_view truncateUtf8(std::string_view text, size_t maxBytes) {
    if (text.size() <= maxBytes) {
        return text;
    }
    size_t start = maxBytes;
    while (start > 0 && maxBytes - start < 3 && isUtf8Continuation(text[start])) {
        --start;
    }
    if (start < maxBytes && utf8MultibyteLength(text.substr(start)) > maxBytes - start) {
        return text.substr(0, start);
    }
    return text.substr(0, maxBytes);
}

std::string formatErrorPreview(std::string_view text, size_t maxBytes) {
    const bool truncated = text.size() > maxBytes;
    const std::string_view slice = truncateUtf8(text, maxBytes);
    std::string preview;
    preview.reserve(slice.size() + (truncated ? 3 : 0));
    if (text.starts_with("\x1f\x8b")) preview = "(gzip data, read it through gunzip -c) "; // logrotate packs old logs.
    constexpr std::string_view hex = "0123456789abcdef";
    for (unsigned char c : slice) {
        switch (c) {
            case '\n': preview += "\\n"; break;
            case '\r': preview += "\\r"; break;
            case '\t': preview += "\\t"; break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    preview += "\\x";
                    preview.push_back(hex[c >> 4]);
                    preview.push_back(hex[c & 0xf]);
                } else {
                    preview.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    if (truncated) {
        preview += "...";
    }
    return preview;
}

size_t extractErrorLineNumber(const ErrorCode::Error& err, size_t fallbackLineNumber) {
    if (!err.jsonPath.empty()) {
        size_t parsed = 0;
        const char* begin = err.jsonPath.data();
        const char* end = begin + err.jsonPath.size();
        const auto [ptr, ec] = std::from_chars(begin, end, parsed);
        if (ec == std::errc{} && ptr == end && parsed > 0) {
            return parsed;
        }
    }
    return fallbackLineNumber;
}

void readNumber(std::string_view captured, std::optional<size_t>& target, const char* name, std::vector<ErrorCode::Error>& errors) {
    const auto text = trim(std::string(captured));
    if (text.empty()) return;
    size_t number = 0;
    const char* end = text.data() + text.size();
    if (const auto [ptr, ec] = std::from_chars(text.data(), end, number); ec == std::errc{} && ptr == end) {
        target = number;
    } else {
        errors.emplace_back(Code::ConversionError,
            "Failed to convert " + std::string(name) + " to unsigned integer: '" + formatErrorPreview(text) + "'");
    }
}

std::regex compileRegex(const std::string& pattern, std::regex::flag_type flags) {
    std::regex regex;
    regex.imbue(std::locale::classic());
    regex.assign(pattern, flags);
    return regex;
}

bool parseStructuredData(const std::string& data, std::map<std::string, std::string>& targetMap, const std::regex& kvPattern) {
    bool extracted = false;
    for (std::sregex_iterator next(data.begin(), data.end(), kvPattern), end; next != end; ++next) {
        const std::smatch& match = *next;
        if (match.size() < 3 || !match[1].matched) continue;
        for (size_t i = 2; i < match.size(); ++i) {
            if (match[i].matched) {
                targetMap.insert_or_assign(match[1].str(), match[i].str());
                extracted = true;
                break;
            }
        }
    }
    return extracted;
}

void parseLegacyStructuredData(const std::string& message, std::map<std::string, std::string>& targetMap) {
    const std::string_view sv(message);
    const size_t n = sv.size();
    if (n < 2) return;
    size_t i = 0;
    OpenBrackets outer{0, false};

    for (size_t eq = sv.find('='); eq != std::string_view::npos; eq = sv.find('=', i)) {
        const char* data = sv.data();
        size_t keyEnd = eq;
        while (keyEnd > i && isBlankInLine(data[keyEnd - 1])) {
            --keyEnd;
        }
        size_t keyStart = keyEnd;
        while (keyStart > i) {
            size_t prev = keyStart - 1;
            while (prev > i && keyStart - prev < 4 && isUtf8Continuation(data[prev])) {
                --prev;
            }
            const std::string_view character(data + prev, keyStart - prev);
            if (keyCharLength(character) != character.size()) break;
            keyStart = prev;
        }

        if (keyStart == keyEnd || !isAssignment(sv, eq)) {
            i = eq + 1;
            continue;
        }

        const std::string_view key(data + keyStart, keyEnd - keyStart);

        size_t valStart = eq + 1;
        bool hadWhitespaceAfterEq = false;
        while (valStart < n && isBlankInLine(data[valStart])) {
            hadWhitespaceAfterEq = true;
            ++valStart;
        }

        if (valStart >= n || sv[valStart] == ',') {
            targetMap.insert_or_assign(std::string(key), std::string{});
            i = (valStart < n) ? (valStart + 1) : n;
            continue;
        }

        if (sv[valStart] == '"' || sv[valStart] == '\'') {
            const char quote = sv[valStart];
            const auto spaceAt = [&](size_t pos) { return isAsciiSpace(data[pos]) ? 1 : unicodeSpaceLength(sv.substr(pos)); };
            const auto endsValue = [&](size_t pos) {
                return pos == n || std::string_view(",;.:|)]}<>!?&/'\"").contains(sv[pos]) || spaceAt(pos) != 0;
            };
            size_t closeQuote = valStart + 1;
            size_t folderEnd = n; // A Windows folder can end in a backslash: path="C:\Tmp\" user="ann".
            while (closeQuote < n && sv[closeQuote] != quote) {
                if (sv[closeQuote] == '\\' && closeQuote + 1 < n) {
                    ++closeQuote;
                    if (sv[closeQuote] == quote && endsValue(closeQuote + 1)) folderEnd = closeQuote;
                }
                ++closeQuote;
            }
            if (folderEnd < n) {
                const auto opensNext = [&] {
                    if (closeQuote == n || !endsValue(closeQuote + 1)) return true;
                    if (closeQuote + 1 < n && sv[closeQuote + 1] == '/' && std::string_view("([{<").contains(sv[closeQuote - 1])) return true;
                    size_t prev = closeQuote - 1;
                    while (isAsciiSpace(data[prev])) --prev;
                    if (sv[prev] != '=') return false;
                    size_t next = sv.find(quote, closeQuote + 1);
                    while (next < n && sv[next - 1] == '\\' && !endsValue(next + 1)) next = sv.find(quote, next + 1);
                    return next < n && endsValue(next + 1) && sv[next - 1] != '=';
                };
                // The escaped quotes of a text such as open(\"/api\") come in pairs. The first one of a pair stands before a word
                // or behind an opening character. At the start of the value it can also be a whole folder: dir="\", user="ann".
                const auto behindOpening = [&](size_t pos) {
                    return std::string_view("\"' =([{<,|\t").contains(sv[pos - 2]) || (sv[pos - 2] == ':' && sv[pos - 3] == quote);
                };
                const auto opensText = [&](size_t pos) {
                    if (!endsValue(pos + 1)) return true;
                    return pos == valStart + 2 ? pos + 1 < n && std::string_view(".:<!?&/'\"").contains(sv[pos + 1]) : behindOpening(pos);
                };
                // Among several escaped quotes the first one ends a folder only in front of a pair: path="C:\Tmp\" cmd=\"x\" "y".
                const size_t first = sv.find(quote, valStart + 1);
                const auto pairFollows = [&] {
                    for (size_t next = first + 1; next < n;) {
                        const size_t space = spaceAt(next);
                        if (space == 0 && !std::string_view(",;:|)]}>").contains(sv[next])) return pairAtStart(sv.substr(next)) != 0;
                        next += space == 0 ? 1 : space;
                    }
                    return false;
                };
                if (!opensText(first) && (sv.find(quote, first + 1) >= closeQuote || pairFollows()) &&
                    isWindowsFolder(sv.substr(valStart + 1, first - valStart - 1))) {
                    closeQuote = first;
                } else if (opensNext()) {
                    // Any other value ends in a folder when the quote found opens what follows: path="Tmp\" user="ann".
                    // A quote between two words tells nothing: can\'t and 5\"x3 open no text, \"a\"=1 closes one, id\"a b\" opens one.
                    enum { Outside, Inside, Unknown } text = Outside;
                    for (size_t pos = valStart + 1; pos < closeQuote; ++pos) {
                        if (sv[pos] != '\\' || ++pos == closeQuote || sv[pos] != quote) continue;
                        if (text == Outside && !opensText(pos)) {
                            folderEnd = pos;
                            break;
                        }
                        if (!endsValue(pos + 1)) text = behindOpening(pos) ? Inside : Unknown;
                        else text = text != Inside && behindOpening(pos) ? Inside : Outside;
                    }
                    closeQuote = folderEnd;
                }
            }
            if (closeQuote < n) {
                targetMap.insert_or_assign(
                    std::string(key),
                    std::string(sv.substr(valStart + 1, closeQuote - valStart - 1)));
                outer.readTo(valStart, sv);
                i = outer.pos = closeQuote + 1; // Brackets in quotes are text.
                continue;
            }
            // No closing quote: read as an unquoted word keeping the opening quote.
        } else if (const size_t next = hadWhitespaceAfterEq ? pairAtStart(sv.substr(valStart)) : 0;
                   next != 0 && (isBlankInLine(sv[valStart + next - 1]) || isAssignment(sv, valStart + next))) {
            // Directly behind a word, == and => belong to the value: token = YQ== or rule = a=>b.
            targetMap.insert_or_assign(std::string(key), std::string{});
            i = valStart;
            continue;
        }

        OpenBrackets inner{valStart, true};
        size_t valEnd = valStart;
        while (valEnd < n) {
            const auto c = static_cast<unsigned char>(data[valEnd]);
            if (c == ',' || isAsciiSpace(c)) break;
            if (c >= 0xC2) {
                // Keep digit grouping spaces and other whitespace within a value.
                size_t next = valEnd;
                while (const size_t length = unicodeSpaceLength(sv.substr(next))) next += length;
                if (next != valEnd) {
                    if (pairAtStart(sv.substr(next)) != 0) break;
                    valEnd = next;
                    continue;
                }
            }
            // A bracket that was opened before the pair ends the value: 0 in (max=10, now=0). f(), [0;1), a>b and 1)b stay whole.
            if (c == ')' || c == ']' || c == '}' || c == '>') {
                const int kind = -bracketAt(sv, valEnd, true);
                inner.readTo(valEnd, sv);
                if (!inner.quoted && inner.open[kind] + inner.depth() == 0) {
                    outer.readTo(valStart, sv);
                    if (outer.open[kind] != 0) break;
                }
            }
            ++valEnd;
        }
        // A quote at the end without a partner in the value closes a text opened before the pair: {"msg":"failed code=503"}.
        // Two backslashes in front of it are one in a JSON text: {"msg":"saved dir=C:\\"}.
        const auto word = sv.substr(valStart, valEnd - valStart);
        if (const size_t quote = word.find('"'); quote != std::string_view::npos &&
            (quote - word.substr(0, quote).find_last_not_of('\\') - 1) % 2 == 0 &&
            word.find_first_not_of(";.:|)]}>!?", quote + 1) == std::string_view::npos) {
            outer.readTo(valStart, sv);
            if (outer.quoted) valEnd = valStart + quote;
        }
        if (inner.pos != valStart) { // Closing brackets in the value close only what it has opened.
            inner.readTo(valEnd, sv);
            outer.readTo(valStart, sv);
            for (size_t kind = 1; kind < inner.open.size(); ++kind) outer.open[kind] += inner.open[kind];
            outer.pos = valEnd;
        }
        auto value = sv.substr(valStart, valEnd - valStart);
        if (value.size() > 1 && value.ends_with(';') && !endsInEntity(value)) value.remove_suffix(1);
        targetMap.insert_or_assign(std::string(key), std::string(value));
        i = valEnd;
    }
}

} // namespace Utils
