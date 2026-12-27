// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "core/log/parser_utils.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iostream>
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
    return (drive && text.size() == 3) ||
           ((drive || text.starts_with("\\\\")) && !std::string_view(" =\\").contains(text[text.size() - 2]) &&
            text.find(':', drive ? 2 : 6) == std::string_view::npos);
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
            const auto endsValue = [&](size_t pos) {
                return pos == n || std::string_view(",;.:|)]}<>!?&/'\"").contains(sv[pos]) || isAsciiSpace(data[pos]) ||
                       unicodeSpaceLength(sv.substr(pos));
            };
            size_t closeQuote = valStart + 1;
            size_t folderEnd = n; // A Windows folder can end in a backslash: path="C:\Tmp\" user="ann".
            while (closeQuote < n && sv[closeQuote] != quote) {
                if (sv[closeQuote] == '\\' && closeQuote + 1 < n) {
                    ++closeQuote;
                    if (folderEnd == n && sv[closeQuote] == quote && endsValue(closeQuote + 1)) {
                        folderEnd = closeQuote;
                    }
                }
                ++closeQuote;
            }
            if (folderEnd < n) {
                const auto opensNext = [&] {
                    if (closeQuote == n || !endsValue(closeQuote + 1)) return true;
                    size_t prev = closeQuote - 1;
                    while (isAsciiSpace(data[prev])) --prev;
                    if (sv[prev] != '=') return false;
                    size_t next = sv.find(quote, closeQuote + 1);
                    while (next < n && sv[next - 1] == '\\' && !endsValue(next + 1)) next = sv.find(quote, next + 1);
                    return next < n && endsValue(next + 1) && sv[next - 1] != '=';
                };
                // The escaped quotes of a text such as open(\"/api\") come in pairs. This is the first one of a pair.
                const auto opensText = [&](size_t pos) {
                    const size_t next = pos + 1;
                    return std::string_view("\"' =([{<,|\t").contains(sv[pos - 2]) &&
                           (!endsValue(next) || (next < n && std::string_view(".:<!?&/'\"").contains(sv[next])));
                };
                if (sv.find(quote, valStart + 1) == folderEnd && !opensText(folderEnd) &&
                    isWindowsFolder(sv.substr(valStart + 1, folderEnd - valStart - 1))) {
                    closeQuote = folderEnd;
                } else if (opensNext()) {
                    // Any other value ends in a folder when the quote found opens what follows: path="Tmp\" user="ann".
                    bool quoted = false;
                    for (size_t pos = valStart + 1; pos < closeQuote; ++pos) {
                        if (sv[pos] != '\\' || ++pos == closeQuote || sv[pos] != quote) continue;
                        const bool opens = !quoted && opensText(pos);
                        if (!quoted && !opens && endsValue(pos + 1)) {
                            folderEnd = pos;
                            break;
                        }
                        quoted = opens;
                    }
                    closeQuote = folderEnd;
                }
            }
            if (closeQuote < n) {
                targetMap.insert_or_assign(
                    std::string(key),
                    std::string(sv.substr(valStart + 1, closeQuote - valStart - 1)));
                i = closeQuote + 1;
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
            ++valEnd;
        }
        targetMap.insert_or_assign(std::string(key), std::string(data + valStart, valEnd - valStart));
        i = valEnd;
    }
}

} // namespace Utils
