// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

// Default implementation of ILogParser using regex
#include "config/common_types.h"
#include "core/log/parser.h"
#include "core/log/parser_utils.h"

#include "utils/time.h"
#include "utils/string.h"
#include <array>
#include <charconv>
#include <iostream>
#include <locale>
#include <utility>

namespace {

void warnParseError(const std::optional<std::function<void(const std::string&)>>& logger,
                    size_t lineNumber, const std::string& sourceFile, const std::string& message) {
    const std::string warning = "Warning: Failed to parse line " + std::to_string(lineNumber) +
                                " in " + sourceFile + ": " + message;
    if (logger) {
        (*logger)(warning);
    } else {
        std::cerr << warning << '\n';
    }
}

// A future change to the configured default must fall back to its own regex.
constexpr std::string_view defaultLayoutPattern = R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): (.*)$)";
using DefaultCaptures = std::array<std::string_view, 3>;

bool matchDefaultLayout(std::string_view line, bool caseSensitive, DefaultCaptures& captures) {
    constexpr std::string_view timestamp = "dddd-dd-dd dd:dd:dd";
    constexpr size_t levelStart = timestamp.size() + 1;
    if (line.size() < levelStart + 3 || line[timestamp.size()] != ' ') return false;
    for (size_t i = 0; i < timestamp.size(); ++i) {
        if (timestamp[i] == 'd') {
            if (line[i] < '0' || line[i] > '9') return false;
        } else if (line[i] != timestamp[i]) {
            return false;
        }
    }

    size_t end = levelStart;
    while (end < line.size()) {
        const char c = line[end];
        const bool upper = c >= 'A' && c <= 'Z';
        const bool lower = c >= 'a' && c <= 'z';
        if (!upper && (caseSensitive || !lower)) break;
        ++end;
    }
    if (end == levelStart || !line.substr(end).starts_with(": ")) return false;
    const auto message = line.substr(end + 2);
    if (message.contains('\r') || message.contains('\n')) return false;

    captures = {line.substr(0, timestamp.size()), line.substr(levelStart, end - levelStart), message};
    return true;
}

} // namespace

// Factory function to handle constructor errors
ErrorCode::Result<std::unique_ptr<DefaultLogParser>> DefaultLogParser::create(
    std::string pattern,
    std::vector<FieldMapping> fieldMappings,
    const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess>& levelMappings,
    std::optional<std::string> logEntryStartPattern,
    std::optional<bool> caseSensitive,
    ParserErrorAction errorAction,
    size_t maxMultiLineBufferSize,
    bool enableMessageKvParsing,
    std::optional<std::function<void(const std::string&)>> warningLogger,
    bool retainRaw) {

    std::regex compiledLogPattern;
    try {
        std::regex::flag_type flags = std::regex::optimize;
        if (caseSensitive.has_value() && !caseSensitive.value()) {
            flags |= std::regex::icase;
        }
        compiledLogPattern = std::regex(pattern, flags);
    } catch (const std::regex_error& e) {
        return std::unexpected(ErrorCode::Error(Code::InvalidRegex, "Invalid main regex pattern: " + std::string(e.what())));
    }

    std::optional<std::regex> compiledLogEntryStartRegex;
    // An empty pattern would match every line and hold each entry back until the next line.
    if (logEntryStartPattern == "") logEntryStartPattern.reset();
    if (logEntryStartPattern) {
        try {
            std::regex::flag_type startFlags = std::regex::optimize;
            if (caseSensitive.has_value() && !caseSensitive.value()) {
                startFlags |= std::regex::icase;
            }
            compiledLogEntryStartRegex = std::regex(*logEntryStartPattern, startFlags);
        } catch (const std::regex_error& e) {
            return std::unexpected(ErrorCode::Error(Code::InvalidRegex, "Invalid log entry start regex pattern: " + std::string(e.what())));
        }
    }

    for (const auto& mapping : fieldMappings) {
        // The constructor can only warn about a broken pattern, again for every clone.
        if (auto kvPattern = mapping.compileKvPattern(); !kvPattern) return std::unexpected(kvPattern.error());
    }

    auto parser = std::make_unique<DefaultLogParser>(
        std::move(pattern),
        std::move(compiledLogPattern),
        std::move(fieldMappings),
        levelMappings,
        std::move(compiledLogEntryStartRegex),
        std::move(logEntryStartPattern),
        caseSensitive,
        errorAction,
        maxMultiLineBufferSize,
        enableMessageKvParsing,
        std::move(warningLogger),
        retainRaw
    );
    // A caller of the public constructor can supply a different compiled regex.
    parser->useDefaultLayout = parser->patternString == defaultLayoutPattern &&
                               parser->logPattern.getloc() == std::locale::classic();
    return parser;
}

// Constructor implementation
DefaultLogParser::DefaultLogParser(
    std::string patternString,
    std::regex compiledLogPattern,
    std::vector<FieldMapping> fieldMappings,
    const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess>& levelMappings,
    std::optional<std::regex> compiledLogEntryStartRegex,
    std::optional<std::string> logEntryStartPatternString,
    std::optional<bool> caseSensitive,
    ParserErrorAction errorAction,
    size_t maxMultiLineBufferSize,
    bool enableMessageKvParsing,
    std::optional<std::function<void(const std::string&)>> warningLogger,
    bool retainRaw
) :
    logPattern(std::move(compiledLogPattern)),
    patternString(std::move(patternString)),
    fieldMappings(std::move(fieldMappings)),
    customLevelMappings(levelMappings), // Copy
    logEntryStartRegex(std::move(compiledLogEntryStartRegex)),
    logEntryStartPatternString(std::move(logEntryStartPatternString)),
    caseSensitive(caseSensitive),
    _maxMultiLineBufferSize(maxMultiLineBufferSize),
    _enableMessageKvParsing(enableMessageKvParsing),
    _warningLogger(std::move(warningLogger)),
    _retainRaw(retainRaw),
    _parserErrorAction(errorAction)
{
    for (auto& mapping : this->fieldMappings) {
        if (auto pattern = mapping.compileKvPattern(&mapping.compiledKvPatterns)) {
            mapping.compiledKvPattern = std::move(*pattern);
        } else {
            mapping.compiledKvPattern.reset();
            if (pattern.error().code != Code::InvalidRegex) continue;
            if (_warningLogger) {
                (*_warningLogger)("Warning: " + pattern.error().message);
            } else {
                std::cerr << "Warning: " << pattern.error().message << '\n';
            }
        }
    }
}

// Clone method implementation
std::unique_ptr<ILogParser> DefaultLogParser::clone() const {
    auto newParser = std::make_unique<DefaultLogParser>(
        patternString,
        logPattern,
        fieldMappings,
        customLevelMappings,
        logEntryStartRegex,
        logEntryStartPatternString,
        caseSensitive,
        _parserErrorAction,
        _maxMultiLineBufferSize,
        _enableMessageKvParsing,
        _warningLogger,
        _retainRaw
    );
    newParser->useDefaultLayout = useDefaultLayout;
    newParser->currentLogEntryBuffer = currentLogEntryBuffer;
    newParser->currentLogEntrySourceFile = currentLogEntrySourceFile;
    newParser->currentLogEntryStartLineNumber = currentLogEntryStartLineNumber;
    newParser->bufferedLineCount = bufferedLineCount;
    newParser->currentLogEntryTruncated = currentLogEntryTruncated;
    return newParser;
}


// Internal parsing logic
ErrorCode::Result<LogEntry> DefaultLogParser::parseLineInternal(std::string_view line, size_t lineNumber, const std::string& sourceFile,
                                                                bool truncated) const {
    std::match_results<std::string_view::const_iterator> matches;
    DefaultCaptures captures;
    std::string_view continuation;

    // Only a custom pattern can consume the continuation itself.
    if (useDefaultLayout || !std::regex_match(line.begin(), line.end(), matches, logPattern)) {
        const auto newline = logEntryStartRegex ? line.find('\n') : std::string_view::npos;
        const auto firstLine = line.substr(0, newline);
        const bool matched = useDefaultLayout
            ? matchDefaultLayout(firstLine, caseSensitive.value_or(true), captures)
            : newline != std::string_view::npos && std::regex_match(firstLine.begin(), firstLine.end(), matches, logPattern);
        if (!matched) {
            return std::unexpected(ErrorCode::Error(
                Code::MalformedLogEntry,
                "Line does not match log pattern: " + Utils::formatErrorPreview(line),
                std::to_string(lineNumber)));
        }
        if (newline != std::string_view::npos) continuation = line.substr(newline);
    }

    LogEntry entry;
    if (_retainRaw) entry.raw = line;
    entry.sourceFile = sourceFile;
    entry.sourceLineNumber = lineNumber;
    std::vector<std::pair<const std::string&, std::string>> namedCaptures;
    std::map<std::string, std::string> structuredPairs;
    const size_t groupCount = useDefaultLayout ? captures.size() : matches.size() - 1;
    bool skippedTimestamp = false, skippedLevel = false;
    bool matchedTimestamp = false, matchedLevel = false, matchedMessage = false;
    const auto emptyTimestamp = [&] {
        entry.parsingErrors.emplace_back(Code::TimestampParsingFailed,
            "Timestamp field empty (Line: " + std::to_string(lineNumber) + ")");
    };
    const auto unknownLevel = [&](std::string_view value) {
        entry.parsingErrors.emplace_back(Code::MalformedLogEntry,
            "Unknown log level: " + Utils::formatErrorPreview(value) + " (Line: " + std::to_string(lineNumber) + ")");
    };

    for (const auto& mapping : fieldMappings) {
        const auto* standardField = std::get_if<LogEntryField>(&mapping.field);
        const size_t groupIndex = mapping.groupIndex.value_or(0);
        if (groupIndex == 0 || groupIndex > groupCount) {
            if (standardField && *standardField != LogEntryField::CUSTOM) {
                const auto problem = mapping.groupIndex ? "Regex group index " + std::to_string(groupIndex) + " out of bounds for "
                                                        : std::string("No regex group index specified for ");
                entry.parsingErrors.emplace_back(Code::FieldNotFound,
                    problem + Utils::logEntryFieldToString(*standardField) + " (Line: " + std::to_string(lineNumber) + ")");
            }
            continue;
        }
        if (!useDefaultLayout && !matches[groupIndex].matched) {
            if (standardField && *standardField == LogEntryField::TIMESTAMP) skippedTimestamp = true;
            if (standardField && *standardField == LogEntryField::LEVEL) skippedLevel = true;
            continue;
        }
        std::string extractedValue = useDefaultLayout ? std::string(captures[groupIndex - 1]) : matches[groupIndex].str();

        if (standardField) {
            switch (*standardField) {
                case LogEntryField::TIMESTAMP: {
                    matchedTimestamp = true;
                    if (extractedValue.empty()) {
                        emptyTimestamp();
                        break;
                    }
                    auto result = Utils::parseTimeWithFormats(extractedValue, mapping.formats);
                    if (!result && result.error().code != Code::ConversionError && !mapping.formats.empty()) {
                        result = Utils::parseTime(extractedValue);
                    }
                    if (result.has_value()) {
                        entry.timestamp = result.value();
                    } else {
                        entry.parsingErrors.emplace_back(result.error());
                    }
                    break;
                }
                case LogEntryField::LEVEL: {
                    matchedLevel = true;
                    const auto mapped = customLevelMappings.find(extractedValue);
                    if (mapped != customLevelMappings.end()) {
                        entry.level = mapped->second;
                    } else if (const auto known = Config::LogLevelMap.find(extractedValue); known != Config::LogLevelMap.end()) {
                        entry.level = known->second;
                    } else {
                        entry.level = LogLevel::UNKNOWN;
                        unknownLevel(extractedValue);
                    }
                    break;
                }
                case LogEntryField::MESSAGE:
                    // Join first: a quoted value can span lines, and a later mapping wins over every pair in the message.
                    matchedMessage = true;
                    entry.message = std::move(extractedValue);
                    entry.message.append(continuation);
                    if (_enableMessageKvParsing) {
                        Utils::parseLegacyStructuredData(entry.message, entry.customFields);
                    }
                    break;
                case LogEntryField::THREAD_ID:
                    entry.threadId = std::move(extractedValue);
                    break;
                case LogEntryField::SOURCE_FILE:
                    entry.sourceFile = std::move(extractedValue);
                    break;
                case LogEntryField::LINE_NUMBER: {
                    if (!extractedValue.empty()) {
                        size_t parsedLineNumber = 0;
                        const char* begin = extractedValue.data();
                        const char* end = begin + extractedValue.size();
                        auto [ptr, ec] = std::from_chars(begin, end, parsedLineNumber);
                        if (ec == std::errc{} && ptr == end) {
                            entry.sourceLineNumber = parsedLineNumber;
                        } else {
                            entry.parsingErrors.emplace_back(
                                Code::ConversionError,
                                "Failed to convert line number to unsigned integer: '" + Utils::formatErrorPreview(extractedValue) + "'");
                        }
                    }
                    break;
                }
                case LogEntryField::MODULE:
                    entry.module = std::move(extractedValue);
                    break;
                case LogEntryField::HOST:
                    entry.host = std::move(extractedValue);
                    break;
                case LogEntryField::STRUCTURED_FIELD: {
                    entry.structuredData = std::move(extractedValue);
                    for (const auto& pattern : mapping.compiledKvPatterns) {
                        if (Utils::parseStructuredData(*entry.structuredData, structuredPairs, *pattern)) break;
                    }
                    break;
                }
                case LogEntryField::ID:
                    if (!extractedValue.empty()) {
                        size_t parsedId = 0;
                        const char* begin = extractedValue.data();
                        const char* end = begin + extractedValue.size();
                        auto [ptr, ec] = std::from_chars(begin, end, parsedId);
                        if (ec == std::errc{} && ptr == end) {
                            entry.id = parsedId;
                        } else {
                            entry.parsingErrors.emplace_back(
                                Code::ConversionError,
                                "Failed to convert ID to unsigned integer: '" + Utils::formatErrorPreview(extractedValue) + "'");
                        }
                    }
                    break;
                case LogEntryField::CUSTOM:
                    // Custom fields as LogEntryField::CUSTOM should not happen,
                    // they should be handled by the std::string alternative.
                    break;
                case LogEntryField::UNKNOWN:
                    entry.parsingErrors.emplace_back(Code::MalformedLogEntry, "Mapping to UNKNOWN field type");
                    break;
            }
        } else {
            namedCaptures.emplace_back(std::get<std::string>(mapping.field), std::move(extractedValue));
        }
    }

    if (skippedTimestamp && !matchedTimestamp) emptyTimestamp();
    if (!matchedLevel) {
        const auto mapped = customLevelMappings.find("");
        if (mapped != customLevelMappings.end()) entry.level = mapped->second;
        else if (skippedLevel) unknownLevel("");
    }

    if (!matchedMessage && !continuation.empty()) {
        entry.message.assign(continuation);
        if (_enableMessageKvParsing) {
            Utils::parseLegacyStructuredData(entry.message, entry.customFields);
        }
    }
    // Mapped pairs win over those of the message, whichever mapping comes first.
    for (auto& [name, value] : structuredPairs) {
        entry.customFields.insert_or_assign(name, std::move(value));
    }
    for (auto& [name, value] : namedCaptures) {
        entry.customFields.insert_or_assign(name, std::move(value));
    }

    if (truncated) {
        entry.parsingErrors.emplace_back(Code::BufferLimitExceeded, "Multi-line log entry truncated due to buffer limit");
    }
    if (entry.hasParsingErrors()) {
        const std::string physicalLine = std::to_string(lineNumber);
        for (auto& error : entry.parsingErrors) {
            error.jsonPath = physicalLine;
        }
        if (_parserErrorAction == ParserErrorAction::Throw) {
            return std::unexpected(std::move(entry.parsingErrors.front()));
        }
        if (_parserErrorAction == ParserErrorAction::Warn) {
            warnParseError(_warningLogger, lineNumber, sourceFile, entry.getParsingErrorsAsString());
        }
    }
    return entry;
}

// Public override for ILogParser::parseLine
ErrorCode::Result<LogEntry> DefaultLogParser::parseLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) const {
    auto result = parseLineInternal(line, lineNumber, sourceFile);
    if (result || _parserErrorAction == ParserErrorAction::Throw) {
        return result;
    }

    if (_parserErrorAction == ParserErrorAction::Warn) {
        warnParseError(_warningLogger, lineNumber, sourceFile, result.error().message);
    }

    const std::string_view prefix = _parserErrorAction == ParserErrorAction::Ignore
        ? "Parse ignored: " : "Parse failed (warn): ";
    LogEntry entry;
    if (_retainRaw) entry.raw = line;
    entry.sourceFile = sourceFile;
    entry.sourceLineNumber = lineNumber;
    entry.message.reserve(prefix.size() + line.size());
    entry.message.append(prefix).append(line);
    entry.parsingErrors.push_back(std::move(result.error()));
    return entry;
}

ErrorCode::Result<LogEntry> DefaultLogParser::parseBufferedEntry() const {
    return parseLineInternal(currentLogEntryBuffer, currentLogEntryStartLineNumber, currentLogEntrySourceFile, currentLogEntryTruncated);
}

// New API for multi-line log processing
std::optional<ErrorCode::Result<LogEntry>> DefaultLogParser::processLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) {
    // Without a start pattern, parse each line immediately with no buffering.
    if (!logEntryStartRegex) {
        return parseLineInternal(line, lineNumber, sourceFile);
    }

    std::optional<ErrorCode::Result<LogEntry>> result;
    if (bufferedLineCount == 0 || std::regex_search(line.begin(), line.end(), *logEntryStartRegex)) {
        if (bufferedLineCount != 0) result = parseBufferedEntry();
        // Keep the start line whole regardless of _maxMultiLineBufferSize.
        currentLogEntryBuffer.assign(line);
        bufferedLineCount = 1;
        currentLogEntryStartLineNumber = lineNumber;
        currentLogEntrySourceFile = sourceFile;
        currentLogEntryTruncated = false;
    } else if (!currentLogEntryTruncated) {
        const size_t used = currentLogEntryBuffer.size();
        if (used >= _maxMultiLineBufferSize) {
            currentLogEntryTruncated = true;
        } else {
            const auto kept = Utils::truncateUtf8(line, _maxMultiLineBufferSize - used - 1);
            currentLogEntryTruncated = kept.size() < line.size();
            // Only a blank input line can contribute just a separator.
            if (line.empty() || !kept.empty()) {
                currentLogEntryBuffer.push_back('\n');
                currentLogEntryBuffer.append(kept);
                ++bufferedLineCount;
            }
        }
    }

    return result;
}

std::vector<ErrorCode::Result<LogEntry>> DefaultLogParser::flushRemaining() {
    std::vector<ErrorCode::Result<LogEntry>> flushedEntries;
    if (bufferedLineCount != 0) {
        flushedEntries.push_back(parseBufferedEntry());
        currentLogEntryBuffer.clear();
        bufferedLineCount = 0;
        currentLogEntryStartLineNumber = 0;
        currentLogEntrySourceFile.clear();
        currentLogEntryTruncated = false;
    }
    return flushedEntries;
}

void DefaultLogParser::processStream(
    std::istream& inputStream, 
    const std::function<void(ErrorCode::Result<LogEntry>)>& onEntry,
    const std::string& sourceFile)
{
    std::string line;
    size_t lineNumber = 0;
    while (Utils::readLogLine(inputStream, line, lineNumber == 0)) {
        lineNumber++;
        auto optionalResult = processLine(line, lineNumber, sourceFile);
        if (optionalResult) {
            try {
                onEntry(*optionalResult);
            } catch (...) {
                // The next stream must not begin with an entry of this one.
                currentLogEntryBuffer.clear();
                bufferedLineCount = 0;
                throw;
            }
        }
    }
    const auto remaining = flushRemaining();
    if (inputStream.bad()) {
        // The pending entry can be incomplete.
        onEntry(std::unexpected(ErrorCode::Error::fileNotReadable(sourceFile)));
        return;
    }
    for (const auto& result : remaining) {
        onEntry(result);
    }
}




