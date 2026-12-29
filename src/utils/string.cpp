// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/string.h"
#include "log_json.h"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <vector>

namespace Utils {

// Whether the whole number is an integer that fits neither int64_t nor uint64_t.
static bool exceeds64Bits(std::string_view number) {
    const auto* const last = number.data() + number.size();
    const auto exceeds = [&](auto value) {
        const auto [end, error] = std::from_chars(number.data(), last, value);
        return end == last && error == std::errc::result_out_of_range;
    };
    return number.starts_with('-') ? exceeds(std::int64_t{}) : exceeds(std::uint64_t{});
}

nlohmann::json parseLogJson(std::string_view text, bool allowExceptions) {
    // Copying and writing parsed JSON use stack space proportional to its depth.
    std::size_t depth = 0;
    bool inString = false;
    bool escaped = false;
    // The JSON reader rounds an integer beyond 64 bits. In quotes, the copy keeps its digits.
    std::string exact;
    std::size_t copied = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        // The JSON reader can accept a prefix ending at a literal NUL.
        if (!allowExceptions && c == '\0') {
            return nlohmann::json::value_t::discarded;
        }
        if (inString) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                inString = false;
            }
        } else if (c == '"') {
            inString = true;
        } else if (c == '[' || c == '{') {
            if (++depth > maxLogJsonDepth) {
                return nlohmann::json::value_t::discarded;
            }
        } else if ((c == ']' || c == '}') && depth != 0) {
            --depth;
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            const auto number = text.substr(i, text.find_first_not_of("0123456789+-.eE", i) - i);
            if (number.size() > 19 && exceeds64Bits(number)) {
                exact.append(text, copied, i - copied).append(1, '"').append(number).append(1, '"');
                copied = i + number.size();
            }
            i += number.size() - 1;
        }
    }
    auto json = nlohmann::json::parse(text, nullptr, allowExceptions);
    if (copied == 0 || json.is_discarded()) return json;
    return nlohmann::json::parse(exact.append(text, copied));
}

// Custom ASCII-only toLower to avoid locale issues with std::tolower.
// Only characters 'A' through 'Z' are converted. Others are returned as is.
char asciiToLower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c + ('a' - 'A'));
    }
    return c;
}

// Custom ASCII-only toUpper to avoid locale issues with std::toupper.
// Only characters 'a' through 'z' are converted. Others are returned as is.
char asciiToUpper(char c) {
    if (c >= 'a' && c <= 'z') {
        return static_cast<char>(c - ('a' - 'A'));
    }
    return c;
}

// Helper for case-insensitive character comparison (ASCII-only)
static auto caseInsensitiveCharCompare = [](char c1, char c2) {
    return asciiToLower(c1) == asciiToLower(c2);
};

std::string trim(const std::string& str, std::string_view whitespace) {
    const size_t strBegin = str.find_first_not_of(whitespace);
    if (strBegin == std::string::npos) return ""; // no content

    const size_t strEnd = str.find_last_not_of(whitespace);
    const size_t strRange = strEnd - strBegin + 1;

    return str.substr(strBegin, strRange);
}

std::vector<std::string> split(const std::string& str, char delimiter) {
    return split(str, delimiter, false); // Default to not skipping empty tokens
}

std::vector<std::string> split(const std::string& str, char delimiter, bool skipEmptyTokens) {
    std::vector<std::string> tokens;
    if (str.empty()) {
        return tokens;
    }

    size_t lastPos = 0;
    size_t findPos = str.find(delimiter, lastPos);

    while (findPos != std::string::npos) {
        std::string token = str.substr(lastPos, findPos - lastPos);
        if (!(skipEmptyTokens && token.empty())) {
            tokens.push_back(std::move(token));
        }
        lastPos = findPos + 1;
        findPos = str.find(delimiter, lastPos);
    }

    std::string lastToken = str.substr(lastPos);
    if (!(skipEmptyTokens && lastToken.empty())) {
        tokens.push_back(std::move(lastToken));
    }

    return tokens;
}

std::string toLower(const std::string& str) {
    std::string lowerStr = str;
    std::transform(lowerStr.begin(), lowerStr.end(), lowerStr.begin(),
                   [](char c){ return asciiToLower(c); }); // Use asciiToLower
    return lowerStr;
}

std::string toUpper(const std::string& str) {
    std::string upperStr = str;
    std::transform(upperStr.begin(), upperStr.end(), upperStr.begin(),
                   [](char c){ return asciiToUpper(c); }); // Use asciiToUpper
    return upperStr;
}

bool caseInsensitiveEquals(std::string_view s1, std::string_view s2) {
    if (s1.length() != s2.length()) {
        return false;
    }
    return std::equal(s1.begin(), s1.end(), s2.begin(), caseInsensitiveCharCompare);
}

bool caseInsensitiveSearch(std::string_view text, std::string_view pattern) {
    if (pattern.empty()) {
        return true; // Empty pattern is always "contained"
    }
    if (text.empty()) {
        return false; // Cannot find non-empty pattern in empty text
    }
    auto it = std::search(text.begin(), text.end(),
                          pattern.begin(), pattern.end(),
                          caseInsensitiveCharCompare);
    return it != text.end();
}

bool caseInsensitiveStarts(std::string_view text, std::string_view prefix) {
    if (prefix.length() > text.length()) {
        return false;
    }
    return std::equal(prefix.begin(), prefix.end(), text.begin(), caseInsensitiveCharCompare);
}

bool caseInsensitiveEnds(std::string_view text, std::string_view suffix) {
    if (suffix.length() > text.length()) {
        return false;
    }
    return std::equal(suffix.rbegin(), suffix.rend(), text.rbegin(), caseInsensitiveCharCompare);
}

} // namespace Utils


