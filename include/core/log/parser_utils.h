// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef LOG_ANALYZER_CORE_LOG_PARSER_UTILS_H
#define LOG_ANALYZER_CORE_LOG_PARSER_UTILS_H

#include "core/error.h"
#include <istream>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace Utils {
    bool isBlank(std::string_view text);

    // Read one log line, stripping a trailing '\r' and a leading UTF-8 BOM on the first line.
    bool readLogLine(std::istream& input, std::string& line, bool firstLine);

    // Truncate text to at most maxBytes without splitting a UTF-8 code point.
    std::string_view truncateUtf8(std::string_view text, size_t maxBytes);

    bool isValidUtf8(std::string_view text);
    size_t keyCharLength(std::string_view text) noexcept;

    // Format a single-line preview of at most maxBytes of text for parse error messages.
    std::string formatErrorPreview(std::string_view text, size_t maxBytes = 200);

    // Extract a positive line number stored in err.jsonPath, or fall back to fallbackLineNumber.
    size_t extractErrorLineNumber(const ErrorCode::Error& err, size_t fallbackLineNumber);

    // Read a whole number into target. A blank text leaves it as it is, and so does any other text, which is an error of the entry.
    void readNumber(std::string_view captured, std::optional<size_t>& target, const char* name, std::vector<ErrorCode::Error>& errors);

    // std::regex takes the global locale of the program, and a Turkish one does not pair the letters I and i.
    std::regex compileRegex(const std::string& pattern, std::regex::flag_type flags = std::regex::ECMAScript);

    // Replacing an existing key also counts as a successful extraction.
    bool parseStructuredData(const std::string& data, std::map<std::string, std::string>& targetMap, const std::regex& kvPattern);

    // Reads the key=value pairs of a message.
    void parseLegacyStructuredData(const std::string& message, std::map<std::string, std::string>& targetMap);
}

#endif // LOG_ANALYZER_CORE_LOG_PARSER_UTILS_H
