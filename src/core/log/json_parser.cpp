// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "core/log/json_parser.h"
#include "core/log/parser_utils.h"
#include "utils/time.h"
#include "utils/core.h" // For Utils::generateLogEntryId
#include "../../utils/log_json.h"
#include <iostream> // For std::cerr

// For nlohmann::json_object_t
#include <nlohmann/json.hpp>

JsonLogParser::JsonLogParser(const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess>& levelMappings,
                             ParserErrorAction errorAction,
                             std::optional<std::function<void(const std::string&)>> warningLogger)
    : customLevelMappings_(levelMappings),
      parserErrorAction_(errorAction),
      warningLogger_(std::move(warningLogger)) {
}

ErrorCode::Result<LogEntry> JsonLogParser::parseLineInternal(std::string_view line, size_t lineNumber, const std::string& sourceFile) const {
    nlohmann::json j;
    try {
        j = Utils::parseLogJson(line, true);
    } catch (const nlohmann::json::parse_error& e) {
        return std::unexpected(ErrorCode::Error(
            Code::JsonParseError,
            "JSON parse error at byte " + std::to_string(e.byte) + ": " + Utils::formatErrorPreview(line),
            std::to_string(lineNumber)));
    } catch (const nlohmann::json::exception& e) {
        return std::unexpected(ErrorCode::Error(
            Code::UnknownJsonError,
            "JSON error " + std::to_string(e.id) + ": " + Utils::formatErrorPreview(line),
            std::to_string(lineNumber)));
    }

    if (j.is_discarded()) {
        return std::unexpected(ErrorCode::Error(
            Code::JsonParseError,
            "JSON nesting exceeds the limit of " + std::to_string(Utils::maxLogJsonDepth) + " levels.",
            std::to_string(lineNumber)));
    }
    if (!j.is_object()) {
        return std::unexpected(ErrorCode::Error(
            Code::JsonTypeError,
            "Expected JSON object: " + Utils::formatErrorPreview(line),
            std::to_string(lineNumber)));
    }

    LogEntry entry;
    entry.sourceFile = sourceFile;
    entry.sourceLineNumber = lineNumber;
    entry.id = Utils::generateLogEntryId(sourceFile, lineNumber, line);

    // Timestamp
    if (const auto it = j.find("timestamp"); it != j.end()) {
        if (it->is_string()) {
            auto tsRes = Utils::parseTime(it->get_ref<const std::string&>());
            if (tsRes) {
                entry.timestamp = *tsRes;
            } else {
                entry.parsingErrors.push_back(tsRes.error());
            }
        } else {
            entry.parsingErrors.push_back({Code::JsonTypeError, "Invalid 'timestamp' field type"});
        }
    } else {
        entry.parsingErrors.push_back({Code::MissingField, "Missing 'timestamp' field"});
    }

    // Level
    if (const auto it = j.find("level"); it != j.end()) {
        if (it->is_string()) {
            entry.level = Utils::stringToLogLevel(it->get_ref<const std::string&>(), customLevelMappings_);
        } else {
            entry.level = LogLevel::UNKNOWN;
            entry.parsingErrors.push_back({Code::JsonTypeError, "Invalid 'level' field type"});
        }
    } else {
        entry.level = LogLevel::UNKNOWN;
        entry.parsingErrors.push_back({Code::MissingField, "Missing 'level' field"});
    }

    // Message
    if (const auto it = j.find("message"); it != j.end()) {
        if (it->is_string()) {
            entry.message = std::move(it->get_ref<std::string&>());
        } else {
            entry.message = "";
            entry.parsingErrors.push_back({Code::JsonTypeError, "Invalid 'message' field type"});
        }
    } else {
        entry.message = "";
        entry.parsingErrors.push_back({Code::MissingField, "Missing 'message' field"});
    }

    auto readOptionalString = [&](const char* name, std::optional<std::string>& field) {
        if (const auto it = j.find(name); it != j.end()) {
            if (it->is_string()) {
                field = std::move(it->get_ref<std::string&>());
            } else {
                entry.parsingErrors.emplace_back(Code::JsonTypeError, "Invalid '" + std::string(name) + "' field type");
            }
        }
    };
    readOptionalString("threadId", entry.threadId);
    readOptionalString("module", entry.module);
    readOptionalString("host", entry.host);
    readOptionalString("structuredData", entry.structuredData);

    // Collect custom fields and, when no explicit structuredData was given, build it in one pass.
    const bool collectStructuredData = !entry.structuredData.has_value();
    nlohmann::json::object_t otherFields;
    for (auto it = j.begin(); it != j.end(); ++it) {
        const auto& key = it.key();
        if (key == "timestamp" || key == "level" || key == "message" ||
            key == "threadId" || key == "module" || key == "host" ||
            key == "structuredData") {
            continue;
        }
        if (!it->is_null()) {
            entry.customFields[key] = it->is_string() ? it->get<std::string>() : it->dump();
        }
        if (collectStructuredData) {
            otherFields.emplace(key, std::move(it.value()));
        }
    }
    if (collectStructuredData && !otherFields.empty()) {
        entry.structuredData = nlohmann::json(std::move(otherFields)).dump();
    }

    return entry;
}

ErrorCode::Result<LogEntry> JsonLogParser::parseLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) const {
    auto res = parseLineInternal(line, lineNumber, sourceFile);
    if (!res.has_value()) {
        if (parserErrorAction_ == ParserErrorAction::Throw) {
            return std::unexpected(res.error());
        }
        return applyParserErrorAction(res, line, lineNumber, sourceFile);
    }

    if (res->hasParsingErrors()) {
        if (parserErrorAction_ == ParserErrorAction::Throw) {
            return std::unexpected(res->parsingErrors.front());
        }
        return applyParserErrorAction(std::unexpected(res->parsingErrors.front()), line, lineNumber, sourceFile);
    }

    return res;
}

std::unique_ptr<ILogParser> JsonLogParser::clone() const {
    return std::make_unique<JsonLogParser>(customLevelMappings_, parserErrorAction_, warningLogger_);
}

std::optional<ErrorCode::Result<LogEntry>> JsonLogParser::processLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) {
    if (Utils::isBlank(line)) {
        return std::nullopt;
    }
    return parseLineInternal(line, lineNumber, sourceFile);
}

std::vector<ErrorCode::Result<LogEntry>> JsonLogParser::flushRemaining() {
    // No buffered lines for JSON parser
    return {};
}

void JsonLogParser::processStream(std::istream& inputStream, 
                                  const std::function<void(ErrorCode::Result<LogEntry>)>& onEntry,
                                  const std::string& sourceFile) {
    std::string line;
    size_t lineNumber = 0;
    while (Utils::readLogLine(inputStream, line, lineNumber == 0)) {
        lineNumber++;
        auto result = processLine(line, lineNumber, sourceFile);
        if (result) {
            onEntry(*result);
        }
    }
}

LogEntry JsonLogParser::applyParserErrorAction(const ErrorCode::Result<LogEntry>& parseResult,
                                                std::string_view originalLine,
                                                size_t lineNumber,
                                                const std::string& sourceFile) const {
    if (parseResult.has_value()) {
        return parseResult.value();
    }

    const ErrorCode::Error& error = parseResult.error();
    std::string errorMessage = "Error parsing line " + std::to_string(lineNumber) + " in " + sourceFile + ": " + error.message;

    switch (parserErrorAction_) {
        case ParserErrorAction::Ignore: {
            LogEntry errorEntry;
            errorEntry.sourceFile = sourceFile;
            errorEntry.sourceLineNumber = lineNumber;
            errorEntry.message = "IGNORED LINE (parse error): " + std::string(originalLine);
            errorEntry.level = LogLevel::UNKNOWN;
            errorEntry.parsingErrors.push_back(error);
            return errorEntry;
        }
        case ParserErrorAction::Warn: {
            if (warningLogger_) {
                (*warningLogger_)(errorMessage + " Line content: " + Utils::formatErrorPreview(originalLine));
            } else {
                // Fallback warning to stderr if no logger provided
                std::cerr << "Warning: " << errorMessage << '\n';
            }
            LogEntry errorEntry; // Still return an entry, potentially with UNKNOWN level
            errorEntry.sourceFile = sourceFile;
            errorEntry.sourceLineNumber = lineNumber;
            errorEntry.message = "WARNING (parse error): " + std::string(originalLine);
            errorEntry.level = LogLevel::UNKNOWN;
            errorEntry.parsingErrors.push_back(error);
            return errorEntry;
        }
        case ParserErrorAction::Throw: {
            LogEntry errorEntry;
            errorEntry.sourceFile = sourceFile;
            errorEntry.sourceLineNumber = lineNumber;
            errorEntry.message = "THROW MODE parse error: " + std::string(originalLine);
            errorEntry.level = LogLevel::UNKNOWN;
            errorEntry.parsingErrors.push_back(error);
            return errorEntry;
        }
    }
    // Should not be reached
    LogEntry defaultErrorEntry;
    defaultErrorEntry.sourceFile = sourceFile;
    defaultErrorEntry.sourceLineNumber = lineNumber;
    defaultErrorEntry.message = "Unhandled parser error action for line: " + std::string(originalLine);
    defaultErrorEntry.level = LogLevel::UNKNOWN;
    defaultErrorEntry.parsingErrors.push_back(error);
    return defaultErrorEntry;
}
