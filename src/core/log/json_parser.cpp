// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "core/log/json_parser.h"
#include "core/log/parser_utils.h"
#include "core/log/known_formats.h"
#include "config/common_types.h"
#include "utils/time.h"
#include "utils/core.h" // For Utils::generateLogEntryId
#include "../../utils/log_json.h"
#include <charconv>
#include <chrono>
#include <iostream>
#include <initializer_list>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <set>
#include <string_view>
#include <vector>

namespace {

using KeyNames = std::initializer_list<std::string_view>;
constexpr KeyNames timeKeys{"TIMESTAMP", "timestamp", "time", "ts", "@timestamp"};
constexpr KeyNames levelKeys{"LEVEL", "level", "log.level", "lvl", "severity"};

std::string decimalText(const nlohmann::json& value) {
    if (value.is_number_integer()) return value.dump();

    // Fixed notation keeps the decimal fraction separate even for exponents and subnormal doubles.
    char buffer[512];
    const auto [end, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value.get<double>(), std::chars_format::fixed);
    if (ec != std::errc{}) return value.dump();
    return {buffer, end};
}

ErrorCode::Result<std::chrono::system_clock::time_point> parseJsonTime(const nlohmann::json& value, const std::vector<std::string>& formats) {
    using namespace std::chrono;
    if (!formats.empty()) return Utils::parseMappedTime(value.is_string() ? value.get_ref<const std::string&>() : decimalText(value), formats);
    if (value.is_string()) return Utils::parseTime(value.get_ref<const std::string&>());

    const auto text = decimalText(value);
    const auto point = text.find('.');
    // With a sign, eight digits are no date: a number counts seconds. Thirteen digits before the point are milliseconds.
    if (point >= 13) return Utils::parseTime(text.size() == 8 && text.front() != '-' ? '+' + text : text);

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

// Finds a key as it is written or, for a.b, the key b in the object a. A null value counts as missing.
// Gives the object that holds the key and the place in it.
std::optional<std::pair<nlohmann::json*, nlohmann::json::iterator>> findKey(nlohmann::json& object, std::string_view key) {
    if (const auto it = object.find(key); it != object.end() && !it->is_null()) return std::pair{&object, it};
    for (auto dot = key.find('.'); dot != std::string_view::npos; dot = key.find('.', dot + 1)) {
        const auto outer = object.find(key.substr(0, dot));
        if (outer == object.end() || !outer->is_object()) continue;
        if (const auto found = findKey(*outer, key.substr(dot + 1))) return found;
    }
    return std::nullopt;
}

std::string textOf(nlohmann::json& value) {
    return value.is_string() ? std::move(value.get_ref<std::string&>()) : value.dump();
}

} // namespace

JsonLogParser::JsonLogParser(const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess>& levelMappings,
                             ParserErrorAction errorAction,
                             std::optional<std::function<void(const std::string&)>> warningLogger,
                             bool retainRaw,
                             std::vector<FieldMapping> fieldMappings)
    : customLevelMappings_(levelMappings),
      parserErrorAction_(errorAction),
      warningLogger_(std::move(warningLogger)),
      retainRaw_(retainRaw),
      fieldMappings_(std::move(fieldMappings)) {
    std::erase_if(fieldMappings_, [](const FieldMapping& mapping) { return !mapping.key; });
    for (auto& mapping : fieldMappings_) {
        if (auto pattern = mapping.compileKvPattern(&mapping.compiledKvPatterns)) {
            mapping.compiledKvPattern = std::move(*pattern);
        } else {
            mapping.compiledKvPattern.reset();
            const auto message = "Warning: " + pattern.error().message;
            if (warningLogger_) (*warningLogger_)(message);
            else std::cerr << message << '\n';
        }
    }
}

ErrorCode::Result<LogEntry> JsonLogParser::parseLineInternal(std::string_view line, size_t lineNumber, const std::string& sourceFile,
                                                            bool levelOnly) const {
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

    return parseObject(std::move(j), line, lineNumber, sourceFile, levelOnly);
}

bool JsonLogParser::mentionsLevel(std::string_view text) const {
    return !fieldMappings_.empty() || std::ranges::any_of(levelKeys, [&](std::string_view key) { return text.contains(key); });
}

bool JsonLogParser::holdsEntry(const nlohmann::json& object) const {
    const auto holds = [&](LogEntryField field, KeyNames names) {
        return std::ranges::any_of(names, [&](std::string_view name) { return object.contains(name); }) ||
               std::ranges::any_of(fieldMappings_, [&](const auto& mapping) {
                   const auto* standard = std::get_if<LogEntryField>(&mapping.field);
                   return standard && *standard == field && object.contains(*mapping.key);
               });
    };
    return holds(LogEntryField::MESSAGE, {"MESSAGE", "message", "msg"}) &&
           (holds(LogEntryField::TIMESTAMP, timeKeys) || holds(LogEntryField::LEVEL, levelKeys));
}

ErrorCode::Result<LogEntry> JsonLogParser::parseObject(nlohmann::json j, std::string_view line, size_t lineNumber,
                                                      const std::string& sourceFile, bool levelOnly) const {
    LogEntry entry;

    // A value, the key that held it and the mapping that asked for this key, if any.
    struct Found {
        std::string key;
        nlohmann::json value;
        const FieldMapping* mapping = nullptr;
    };
    // A nested entry supplies only its level. The export writes null for an entry without a time.
    const bool needsTime = !levelOnly && !(j.contains("TIMESTAMP") && j["TIMESTAMP"].is_null());

    // The mapping given last wins, as with the groups of a pattern. One key can fill several fields, so all are read first.
    std::vector<Found> mapped;
    std::set<std::string_view> used;
    for (const auto& mapping : fieldMappings_ | std::views::reverse) {
        if (std::ranges::contains(mapped, mapping.field, [](const Found& found) -> const auto& { return found.mapping->field; })) continue;
        const auto place = findKey(j, *mapping.key);
        if (!place) continue;
        auto& value = mapped.emplace_back(*mapping.key, *place->second, &mapping).value;
        used.insert(*mapping.key);
        // Docker keeps the end of the line.
        if (auto* text = value.get_ptr<std::string*>()) {
            if (text->ends_with('\n')) text->pop_back();
            if (text->ends_with('\r')) text->pop_back();
        }
    }
    for (const auto key : used | std::views::reverse) { // The key a.b before the object a that holds it
        if (const auto place = findKey(j, key)) place->first->erase(place->second);
    }

    auto& fields = j.get_ref<nlohmann::json::object_t&>();
    // Remove only the key we consume so any other aliases remain available to filters. A null value counts as a missing key.
    // The name in capitals is the one that --format ndjson writes, also for a missing value. Beside it, a key such as "level"
    // is a custom field, because the message held level=info.
    const auto takeField = [&](LogEntryField field, KeyNames names = {}, bool required = true) -> std::optional<Found> {
        const auto own = std::ranges::find_if(mapped, [&](const Found& found) {
            const auto* standard = std::get_if<LogEntryField>(&found.mapping->field);
            return standard && *standard == field;
        });
        if (own != mapped.end()) return std::move(*own);
        for (const auto name : names) {
            const auto it = fields.find(name);
            if (it == fields.end()) continue;
            if (it->second.is_null()) {
                fields.erase(it);
                if (name == *names.begin()) break;
                continue;
            }
            // Elastic's programs describe the host in an object. Such data of their own stays a custom field.
            if (!required && it->second.is_structured()) continue;
            Found found{it->first, std::move(it->second)};
            fields.erase(it);
            return found;
        }
        return std::nullopt;
    };
    const auto wrongType = [&](const std::string& key) {
        entry.parsingErrors.emplace_back(Code::JsonTypeError, "Invalid '" + key + "' field type");
    };

    if (auto time = levelOnly ? std::nullopt : takeField(LogEntryField::TIMESTAMP, timeKeys)) {
        if (time->value.is_string() || time->value.is_number()) {
            const auto result = parseJsonTime(time->value, time->mapping ? time->mapping->formats : std::vector<std::string>{});
            if (result) entry.timestamp = *result;
            else entry.parsingErrors.push_back(result.error());
        } else {
            wrongType(time->key);
        }
    } else if (needsTime) {
        entry.parsingErrors.emplace_back(Code::MissingField, "Missing 'timestamp' field");
    }

    if (auto found = takeField(LogEntryField::LEVEL, levelKeys)) {
        const bool numeric = found->value.is_number();
        if (numeric || found->value.is_string()) {
            static const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> pinoLevels{
                {"10", LogLevel::TRACE}, {"20", LogLevel::DEBUG}, {"30", LogLevel::INFO},
                {"40", LogLevel::WARNING}, {"50", LogLevel::ERROR}, {"60", LogLevel::FATAL}};
            const auto name = numeric ? decimalText(found->value) : textOf(found->value);
            if (const auto level = Utils::findLogLevel(name, customLevelMappings_, numeric ? pinoLevels : Config::logLevelMap())) {
                entry.level = *level;
            } else {
                entry.parsingErrors.emplace_back(Code::MalformedLogEntry,
                    "Unknown log level: " + Utils::formatErrorPreview(name) + " (Line: " + std::to_string(lineNumber) + ")");
            }
        } else {
            wrongType(found->key);
        }
    } else if (const auto level = customLevelMappings_.find(""); level != customLevelMappings_.end()) {
        entry.level = level->second;
    } else {
        entry.parsingErrors.emplace_back(Code::MissingField, "Missing 'level' field");
    }

    const auto readString = [&](LogEntryField type, KeyNames names, auto& field, bool required = false, bool number = false) {
        auto found = takeField(type, names, required);
        if (!found) return false;
        // Whoever maps a key wants its value, whatever type it has.
        if (found->mapping || found->value.is_string() || (number && found->value.is_number_integer())) {
            field = textOf(found->value);
        } else {
            wrongType(found->key);
        }
        return true;
    };
    // For unmapped logfmt, holdsEntry already found the message and every value is a string.
    if (levelOnly && fieldMappings_.empty() && !KnownFormats::startsJsonObject(line)) return entry;
    if (!readString(LogEntryField::MESSAGE, {"MESSAGE", "message", "msg"}, entry.message, true)) {
        entry.parsingErrors.emplace_back(Code::MissingField, "Missing 'message' field");
    }
    if (levelOnly) return entry;
    if (retainRaw_) entry.raw = line;
    entry.sourceFile = sourceFile;
    entry.sourceLineNumber = lineNumber;
    entry.id = Utils::generateLogEntryId(sourceFile, lineNumber, line);
    // Python's logging and Log4j write the thread as a number.
    readString(LogEntryField::THREAD_ID, {"THREAD_ID", "threadId", "thread", "thread_id"}, entry.threadId, false, true);
    readString(LogEntryField::MODULE, {"MODULE", "module"}, entry.module);
    readString(LogEntryField::HOST, {"HOST", "host", "hostname"}, entry.host);
    // Other programs use such names for data of their own, so these count only in the type that the export writes.
    if (const auto it = j.find("SOURCE_FILE"); !readString(LogEntryField::SOURCE_FILE, {}, entry.sourceFile) && it != j.end() && it->is_string()) {
        entry.sourceFile = textOf(*it);
        j.erase(it);
    }
    const auto readNumber = [&](LogEntryField type, const char* name, const char* description, auto& field) {
        if (auto own = takeField(type)) {
            Utils::readNumber(textOf(own->value), field, description, entry.parsingErrors);
        } else if (const auto it = j.find(name); it != j.end() && (it->is_null() || it->is_number_unsigned())) {
            if (it->is_null()) field = {};
            else field = it->get<size_t>();
            j.erase(it);
        }
    };
    readNumber(LogEntryField::LINE_NUMBER, "LINE_NUMBER", "line number", entry.sourceLineNumber);
    readNumber(LogEntryField::ID, "ID", "ID", entry.id);
    std::map<std::string, std::string> pairs;
    if (auto own = takeField(LogEntryField::STRUCTURED_FIELD)) {
        entry.structuredData = textOf(own->value);
        for (const auto& pattern : own->mapping->compiledKvPatterns) {
            if (Utils::parseStructuredData(*entry.structuredData, pairs, *pattern)) break;
        }
    } else if (const auto it = j.find("STRUCTURED_FIELD"); it != j.end()) {
        // The export expands a text that is JSON. The key stays a custom field, because the default output leaves structured data out.
        if (!it->is_null()) entry.structuredData = it->is_string() ? it->get<std::string>() : it->dump();
    // A value of the wrong type is an error, not a reason to describe the other keys here.
    } else if (!readString(LogEntryField::STRUCTURED_FIELD, {"structuredData"}, entry.structuredData) && !j.empty()) {
        entry.structuredData = j.dump();
    }

    for (auto& [key, value] : fields) {
        if (!value.is_null()) entry.customFields.emplace_hint(entry.customFields.end(), key, textOf(value));
    }
    // Mapped values win over keys of the same name.
    for (auto& [name, value] : pairs) entry.customFields.insert_or_assign(name, std::move(value));
    for (auto& own : mapped) {
        if (const auto* name = std::get_if<std::string>(&own.mapping->field)) entry.customFields.insert_or_assign(*name, textOf(own.value));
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
    return std::make_unique<JsonLogParser>(*this);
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
