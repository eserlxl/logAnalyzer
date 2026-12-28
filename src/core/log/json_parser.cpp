// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "core/log/json_parser.h"
#include "core/log/parser_utils.h"
#include "config/common_types.h"
#include "utils/time.h"
#include "utils/core.h" // For Utils::generateLogEntryId
#include "../../utils/log_json.h"
#include <charconv>
#include <chrono>
#include <iostream>
#include <initializer_list>
#include <nlohmann/json.hpp>

namespace {

std::string decimalText(const nlohmann::json& value) {
    if (value.is_number_integer()) return value.dump();

    // Fixed notation keeps the decimal fraction separate even for exponents and subnormal doubles.
    char buffer[512];
    const auto [end, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value.get<double>(), std::chars_format::fixed);
    if (ec != std::errc{}) return value.dump();
    return {buffer, end};
}

ErrorCode::Result<std::chrono::system_clock::time_point> parseJsonTime(const nlohmann::json& value) {
    using namespace std::chrono;
    if (value.is_string()) return Utils::parseTime(value.get_ref<const std::string&>());

    const auto text = decimalText(value);
    const auto point = text.find('.');
    // With a sign, eight digits are no date: a number counts seconds.
    if (point == std::string::npos) return Utils::parseTime(text.size() == 8 && text.front() != '-' ? '+' + text : text);

    // Subtracting whole seconds from a large double can shift a timestamp across a filter boundary.
    long long seconds = 0;
    double fraction = 0;
    const char* dot = text.data() + point;
    if (std::from_chars(text.data(), dot, seconds).ec != std::errc{} ||
        std::from_chars(dot, text.data() + text.size(), fraction).ec != std::errc{}) {
        return std::unexpected(ErrorCode::Error(Code::ConversionError, "Timestamp out of range: " + text));
    }
    const auto nanos = round<nanoseconds>(duration<double>(fraction));
    return Utils::detail::checkedEpochTime(seconds, text, text.front() == '-' ? -nanos : nanos);
}

} // namespace

JsonLogParser::JsonLogParser(const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess>& levelMappings,
                             ParserErrorAction errorAction,
                             std::optional<std::function<void(const std::string&)>> warningLogger,
                             bool retainRaw)
    : customLevelMappings_(levelMappings),
      parserErrorAction_(errorAction),
      warningLogger_(std::move(warningLogger)),
      retainRaw_(retainRaw) {
}

ErrorCode::Result<LogEntry> JsonLogParser::parseLineInternal(std::string_view line, size_t lineNumber, const std::string& sourceFile) const {
    const auto parseError = [&](size_t byte) {
        return std::unexpected(ErrorCode::Error(
            Code::JsonParseError,
            "JSON parse error at byte " + std::to_string(byte) + ": " + Utils::formatErrorPreview(line),
            std::to_string(lineNumber)));
    };
    // The JSON reader treats a literal NUL as end of input.
    if (const auto nul = line.find('\0'); nul != std::string_view::npos) return parseError(nul + 1);

    nlohmann::json j;
    try {
        j = Utils::parseLogJson(line, true);
    } catch (const nlohmann::json::parse_error& e) {
        return parseError(e.byte);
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
    if (retainRaw_) entry.raw = line;
    entry.sourceFile = sourceFile;
    entry.sourceLineNumber = lineNumber;
    entry.id = Utils::generateLogEntryId(sourceFile, lineNumber, line);

    // Remove only the key we consume so any other aliases remain available to filters. A null value counts as a missing key.
    // The name in capitals is the one that --format ndjson writes, also for a missing value. Beside it, a key such as "level"
    // is a custom field, because the message held level=info.
    auto findField = [&](std::initializer_list<const char*> names, bool required = true) {
        for (const auto* name : names) {
            const auto it = j.find(name);
            if (it == j.end()) continue;
            if (it->is_null()) {
                j.erase(it);
                if (name == *names.begin()) break;
                continue;
            }
            // Elastic's programs describe the host in an object. Such data of their own stays a custom field.
            if (required || !it->is_structured()) return it;
        }
        return j.end();
    };

    const bool exported = j.contains("TIMESTAMP"); // The export writes null for an entry without a time.
    if (const auto it = findField({"TIMESTAMP", "timestamp", "time", "ts", "@timestamp"}); it != j.end()) {
        if (it->is_string() || it->is_number()) {
            auto tsRes = parseJsonTime(*it);
            if (tsRes) {
                entry.timestamp = *tsRes;
            } else {
                entry.parsingErrors.push_back(tsRes.error());
            }
        } else {
            entry.parsingErrors.emplace_back(Code::JsonTypeError, "Invalid '" + it.key() + "' field type");
        }
        j.erase(it);
    } else if (!exported) {
        entry.parsingErrors.emplace_back(Code::MissingField, "Missing 'timestamp' field");
    }

    if (const auto it = findField({"LEVEL", "level", "log.level", "lvl", "severity"}); it != j.end()) {
        const bool numeric = it->is_number();
        if (numeric || it->is_string()) {
            static const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> pinoLevels{
                {"10", LogLevel::TRACE}, {"20", LogLevel::DEBUG}, {"30", LogLevel::INFO},
                {"40", LogLevel::WARNING}, {"50", LogLevel::ERROR}, {"60", LogLevel::FATAL}};
            const auto name = numeric ? decimalText(*it) : std::move(it->get_ref<std::string&>());
            if (const auto level = Utils::findLogLevel(name, customLevelMappings_, numeric ? pinoLevels : Config::LogLevelMap)) {
                entry.level = *level;
            } else {
                entry.parsingErrors.emplace_back(Code::MalformedLogEntry,
                    "Unknown log level: " + Utils::formatErrorPreview(name) + " (Line: " + std::to_string(lineNumber) + ")");
            }
        } else {
            entry.parsingErrors.emplace_back(Code::JsonTypeError, "Invalid '" + it.key() + "' field type");
        }
        j.erase(it);
    } else if (const auto mapped = customLevelMappings_.find(""); mapped != customLevelMappings_.end()) {
        entry.level = mapped->second;
    } else {
        entry.parsingErrors.emplace_back(Code::MissingField, "Missing 'level' field");
    }

    auto readString = [&](std::initializer_list<const char*> names, auto& field, bool required = false, bool number = false) {
        const auto it = findField(names, required);
        const bool found = it != j.end();
        if (found) {
            if (it->is_string()) {
                field = std::move(it->get_ref<std::string&>());
            } else if (number && it->is_number_integer()) {
                field = it->dump();
            } else {
                entry.parsingErrors.emplace_back(Code::JsonTypeError, "Invalid '" + it.key() + "' field type");
            }
            j.erase(it);
        } else if (required) {
            entry.parsingErrors.emplace_back(Code::MissingField, "Missing 'message' field");
        }
        return found;
    };
    readString({"MESSAGE", "message", "msg"}, entry.message, true);
    // Python's logging and Log4j write the thread as a number.
    readString({"THREAD_ID", "threadId", "thread", "thread_id"}, entry.threadId, false, true);
    readString({"MODULE", "module"}, entry.module);
    readString({"HOST", "host", "hostname"}, entry.host);
    // Other programs use such names for data of their own, so these count only in the type that the export writes.
    if (const auto it = j.find("SOURCE_FILE"); it != j.end() && it->is_string()) {
        entry.sourceFile = std::move(it->get_ref<std::string&>());
        j.erase(it);
    }
    const auto readNumber = [&](const char* name, auto& field) {
        if (const auto it = j.find(name); it != j.end() && (it->is_null() || it->is_number_unsigned())) {
            if (it->is_null()) field = {};
            else field = it->get<size_t>();
            j.erase(it);
        }
    };
    readNumber("LINE_NUMBER", entry.sourceLineNumber);
    readNumber("ID", entry.id);
    if (const auto it = j.find("STRUCTURED_FIELD"); it != j.end()) {
        // The export expands a text that is JSON. The key stays a custom field, because the default output leaves structured data out.
        if (!it->is_null()) entry.structuredData = it->is_string() ? it->get<std::string>() : it->dump();
    // A value of the wrong type is an error, not a reason to describe the other keys here.
    } else if (!readString({"structuredData"}, entry.structuredData) && !j.empty()) {
        entry.structuredData = j.dump();
    }

    for (const auto& [key, value] : j.items()) {
        if (!value.is_null()) {
            entry.customFields[key] = value.is_string() ? value.get<std::string>() : value.dump();
        }
    }

    if (entry.hasParsingErrors()) {
        const std::string physicalLine = std::to_string(lineNumber);
        for (auto& error : entry.parsingErrors) {
            error.jsonPath = physicalLine;
        }
        if (parserErrorAction_ == ParserErrorAction::Throw) {
            return std::unexpected(std::move(entry.parsingErrors.front()));
        }
        if (parserErrorAction_ == ParserErrorAction::Warn) {
            warnParseError(line, lineNumber, sourceFile, entry.getParsingErrorsAsString());
        }
    }
    return entry;
}

void JsonLogParser::warnParseError(std::string_view line, size_t lineNumber, const std::string& sourceFile,
                                   const std::string& message) const {
    const std::string errorMessage = "Error parsing line " + std::to_string(lineNumber) +
                                     " in " + sourceFile + ": " + message;
    if (warningLogger_) {
        (*warningLogger_)(errorMessage + " Line content: " + Utils::formatErrorPreview(line));
    } else {
        std::cerr << "Warning: " << errorMessage << '\n';
    }
}

ErrorCode::Result<LogEntry> JsonLogParser::parseLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) const {
    auto res = parseLineInternal(line, lineNumber, sourceFile);
    if (res || parserErrorAction_ == ParserErrorAction::Throw) {
        return res;
    }
    if (parserErrorAction_ == ParserErrorAction::Warn) {
        warnParseError(line, lineNumber, sourceFile, res.error().message);
    }

    const std::string_view prefix = parserErrorAction_ == ParserErrorAction::Ignore
        ? "IGNORED LINE (parse error): " : "WARNING (parse error): ";
    LogEntry entry;
    if (retainRaw_) entry.raw = line;
    entry.sourceFile = sourceFile;
    entry.sourceLineNumber = lineNumber;
    entry.message.reserve(prefix.size() + line.size());
    entry.message.append(prefix).append(line);
    entry.parsingErrors.push_back(std::move(res.error()));
    return entry;
}

std::unique_ptr<ILogParser> JsonLogParser::clone() const {
    return std::make_unique<JsonLogParser>(customLevelMappings_, parserErrorAction_, warningLogger_, retainRaw_);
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
            onEntry(std::move(*result));
        }
    }
    if (inputStream.bad()) onEntry(std::unexpected(ErrorCode::Error::fileNotReadable(sourceFile)));
}
