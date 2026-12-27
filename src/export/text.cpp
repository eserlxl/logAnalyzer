// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "export/core.h"
#include "analyzer/types.h"
#include <optional>
#include <string_view>

// Placeholder for text export (can be enhanced later)
void Exporter::exportAsText(
    std::ostream& os, 
    const std::vector<LogEntry>& entries, 
    const ExportSettings& settings) {
    
    for (const auto& entry : entries) {
        exportLogEntry(os, entry, settings);
    }
}

std::string Exporter::formatEntryForText(
    const LogEntry& entry,
    const std::string& formatString,
    bool useColors,
    const FormattingOptions* writer) {

    const auto formatLevel = [&]() {
        using namespace Utils::AnsiColor;
        const auto level = Utils::logLevelToString(entry.level);
        if (!useColors) return level;

        std::string_view color;
        switch (entry.level) {
            case LogLevel::FATAL:
            case LogLevel::CRITICAL:
            case LogLevel::ERROR:   color = RED; break;
            case LogLevel::WARNING: color = YELLOW; break;
            case LogLevel::INFO:    color = writer ? GREEN : CYAN; break;
            case LogLevel::DEBUG:   color = writer ? BLUE : GREEN; break;
            case LogLevel::TRACE:   color = writer ? CYAN : GREEN; break;
            default:
                if (!writer) return level;
                color = RESET;
        }
        return std::string(color) + level + std::string(RESET);
    };

    std::optional<std::string> customFieldsStr;
    const auto formatAllCustomFields = [&]() -> const std::string& {
        if (!customFieldsStr) {
            std::string built;
            bool first = true;
            for (const auto& [key, value] : entry.customFields) {
                if (!first) {
                    built += writer ? std::string_view(writer->structuredFieldDelimiter) : ";";
                }
                built += key;
                built += writer ? std::string_view(writer->structuredFieldKvDelimiter) : ":";
                built += value;
                first = false;
            }
            customFieldsStr = std::move(built);
        }
        return *customFieldsStr;
    };

    // Resolve a placeholder token (with braces) to its value, or std::nullopt when
    // the token is not a recognized placeholder so it is emitted verbatim.
    const auto resolve = [&](std::string_view token) -> std::optional<std::string> {
        if (token == PLACEHOLDER_LEVEL) return formatLevel();
        if (token == PLACEHOLDER_ID) return standardFieldValue(entry, LogEntryField::ID, std::nullopt);
        if (token == PLACEHOLDER_TIMESTAMP) {
            if (writer) return entry.timestamp ? Utils::formatTimestamp(*entry.timestamp, writer->dateTimeFormat) : "N/A";
            return standardFieldValue(entry, LogEntryField::TIMESTAMP, std::nullopt);
        }
        if (token == PLACEHOLDER_MESSAGE) return standardFieldValue(entry, LogEntryField::MESSAGE, std::nullopt);
        if (token == PLACEHOLDER_RAW) return entry.raw.value_or("");
        if (token == PLACEHOLDER_SOURCE_FILE) return standardFieldValue(entry, LogEntryField::SOURCE_FILE, std::nullopt);
        if (token == PLACEHOLDER_LINE_NUMBER) return standardFieldValue(entry, LogEntryField::LINE_NUMBER, std::nullopt);
        if (token == PLACEHOLDER_THREAD_ID) return standardFieldValue(entry, LogEntryField::THREAD_ID, std::nullopt);
        if (token == PLACEHOLDER_MODULE) return standardFieldValue(entry, LogEntryField::MODULE, std::nullopt);
        if (token == PLACEHOLDER_HOST) return standardFieldValue(entry, LogEntryField::HOST, std::nullopt);
        if (token == PLACEHOLDER_CUSTOM_FIELDS) {
            if (writer && !writer->includeStructuredFields) return std::string{};
            return formatAllCustomFields();
        }
        if (!writer && token.size() > PLACEHOLDER_CUSTOM_PREFIX.size() + 1 &&
            token.starts_with(PLACEHOLDER_CUSTOM_PREFIX)) {
            const std::string key(token.substr(PLACEHOLDER_CUSTOM_PREFIX.size(),
                                               token.size() - PLACEHOLDER_CUSTOM_PREFIX.size() - 1));
            if (auto it = entry.customFields.find(key); it != entry.customFields.end()) {
                return it->second;
            }
            return std::string{};
        }
        if (token.size() > PLACEHOLDER_TIMESTAMP_PREFIX.size() + 1 && token.starts_with(PLACEHOLDER_TIMESTAMP_PREFIX)) {
            if (!entry.timestamp) return writer ? "N/A" : "";
            token.remove_prefix(PLACEHOLDER_TIMESTAMP_PREFIX.size());
            token.remove_suffix(1);
            return Utils::formatTimestamp(*entry.timestamp, token);
        }
        return std::nullopt;
    };

    // Substitute in a single left-to-right pass. Only recognized placeholders are
    // consumed; substituted values are appended directly and never re-scanned, so
    // a field value that itself contains a placeholder token is emitted literally.
    std::string result;
    result.reserve(formatString.size());
    size_t i = 0;
    while (i < formatString.size()) {
        if (formatString[i] == '{') {
            // The outer brace of {timestamp: "{timestamp}"} is text, not a placeholder with a format.
            const size_t close = formatString.find_first_of("{}", i + 1);
            if (close != std::string::npos && formatString[close] == '}') {
                const std::string_view token(formatString.data() + i, close - i + 1);
                if (auto value = resolve(token)) {
                    result += *value;
                    i = close + 1;
                    continue;
                }
            }
        }
        result += formatString[i];
        ++i;
    }
    return result;
}
