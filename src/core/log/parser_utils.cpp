// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "core/log/parser_utils.h"
#include <string_view>

namespace Utils {

namespace {

bool isKeyChar(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '_' || c == '.' || c == '-';
}

bool isWhitespace(unsigned char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

} // namespace

void parseStructuredData(const std::string& data, std::map<std::string, std::string>& targetMap, const std::regex& kvPattern) {
    std::sregex_iterator next(data.begin(), data.end(), kvPattern);
    std::sregex_iterator end;
    while (next != end) {
        const std::smatch& match = *next;
        // Ensure there's at least a capture group for the key (group 1)
        if (match.size() < 2) {
            ++next;
            continue;
        }
        std::string key = match[1].str();
        std::string value;
        bool value_matched = false;
        // Iterate through all capture groups starting from index 2 to find the value
        // Selects the first non-empty capturing group after the key's capturing group
        for (size_t i = 2; i < match.size(); ++i) {
            if (match[i].matched) {
                value = match[i].str();
                value_matched = true;
                break;
            }
        }
        if (value_matched) { // Only add if a value capturing group was successfully matched
            targetMap[key] = value;
        }
        ++next;
    }
}

void parseLegacyStructuredData(const std::string& message, std::map<std::string, std::string>& targetMap) {
    const std::string_view sv(message);
    const size_t n = sv.size();
    size_t i = 0;

    while (i < n) {
        const size_t eq = sv.find('=', i);
        if (eq == std::string_view::npos) {
            break;
        }

        size_t keyEnd = eq;
        while (keyEnd > i && isWhitespace(static_cast<unsigned char>(sv[keyEnd - 1]))) {
            --keyEnd;
        }
        size_t keyStart = keyEnd;
        while (keyStart > i && isKeyChar(static_cast<unsigned char>(sv[keyStart - 1]))) {
            --keyStart;
        }

        if (keyStart == keyEnd) {
            i = eq + 1;
            continue;
        }

        const std::string_view key = sv.substr(keyStart, keyEnd - keyStart);

        size_t valStart = eq + 1;
        bool hadWhitespaceAfterEq = false;
        while (valStart < n && isWhitespace(static_cast<unsigned char>(sv[valStart]))) {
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
            const size_t closeQuote = sv.find(quote, valStart + 1);
            if (closeQuote != std::string_view::npos) {
                targetMap.insert_or_assign(
                    std::string(key),
                    std::string(sv.substr(valStart + 1, closeQuote - valStart - 1)));
                i = closeQuote + 1;
                continue;
            }
            // No closing quote: read as an unquoted word keeping the opening quote.
        } else if (hadWhitespaceAfterEq) {
            size_t probe = valStart;
            while (probe < n && isKeyChar(static_cast<unsigned char>(sv[probe]))) {
                ++probe;
            }
            if (probe > valStart) {
                size_t afterWord = probe;
                while (afterWord < n && isWhitespace(static_cast<unsigned char>(sv[afterWord]))) {
                    ++afterWord;
                }
                if (afterWord < n && sv[afterWord] == '=') {
                    targetMap.insert_or_assign(std::string(key), std::string{});
                    i = valStart;
                    continue;
                }
            }
        }

        size_t valEnd = valStart;
        while (valEnd < n && !isWhitespace(static_cast<unsigned char>(sv[valEnd])) && sv[valEnd] != ',') {
            ++valEnd;
        }
        targetMap.insert_or_assign(std::string(key), std::string(sv.substr(valStart, valEnd - valStart)));
        i = valEnd;
    }
}

} // namespace Utils
