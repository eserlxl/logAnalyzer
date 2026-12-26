// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

// Default implementation of ILogParser using regex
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

// Static default log level mappings
const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> DefaultLogParser::DEFAULT_LEVEL_MAPPINGS = {
    {"TRACE", LogLevel::TRACE},
    {"DEBUG", LogLevel::DEBUG},
    {"INFO", LogLevel::INFO},
    {"WARN", LogLevel::WARNING},
    {"WARNING", LogLevel::WARNING},
    {"ERROR", LogLevel::ERROR},
    {"CRITICAL", LogLevel::CRITICAL},
    {"FATAL", LogLevel::FATAL}
};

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
    std::optional<std::function<void(const std::string&)>> warningLogger) {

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
        std::move(warningLogger)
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
    std::optional<std::function<void(const std::string&)>> warningLogger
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
        _warningLogger
    );
    newParser->useDefaultLayout = useDefaultLayout;
    newParser->currentLogEntryBuffer = currentLogEntryBuffer;
    newParser->currentLogEntrySourceFile = currentLogEntrySourceFile;
    newParser->currentLogEntryStartLineNumber = currentLogEntryStartLineNumber;
    newParser->lastProcessedLineNumber = lastProcessedLineNumber;
    newParser->currentLogEntryTruncated = currentLogEntryTruncated;
    newParser->bufferedLineNumbers = bufferedLineNumbers;
    return newParser;
}


// Internal parsing logic
ErrorCode::Result<LogEntry> DefaultLogParser::parseLineInternal(std::string_view line, size_t lineNumber, const std::string& sourceFile) const {
    std::match_results<std::string_view::const_iterator> matches;
    DefaultCaptures captures;
    const bool fixed = useDefaultLayout && matchDefaultLayout(line, caseSensitive.value_or(true), captures);
    std::string_view continuation;

    if (!fixed && !std::regex_match(line.begin(), line.end(), matches, logPattern)) {
        // A single-line pattern can still match the first line of a buffered entry.
        const auto newline = line.find('\n');
        if (!logEntryStartRegex || newline == std::string_view::npos ||
            !std::regex_match(line.begin(), line.begin() + newline, matches, logPattern)) {
            return std::unexpected(ErrorCode::Error(
                Code::MalformedLogEntry,
                "Line does not match log pattern: " + Utils::formatErrorPreview(line),
                std::to_string(lineNumber)));
        }
        continuation = line.substr(newline);
    }

    LogEntry entry;
    entry.sourceFile = sourceFile;
    entry.sourceLineNumber = lineNumber;
    std::vector<std::pair<const std::string&, std::string>> namedCaptures;
    const size_t groupCount = fixed ? captures.size() : matches.size() - 1;

    for (const auto& mapping : fieldMappings) {
        size_t groupIndex = 0;
        if (mapping.groupIndex.has_value()) {
            groupIndex = mapping.groupIndex.value();
            if (groupIndex == 0 || groupIndex > groupCount) {
                const auto* field = std::get_if<LogEntryField>(&mapping.field);
                if (field && *field != LogEntryField::CUSTOM) {
                    entry.parsingErrors.emplace_back(Code::FieldNotFound, "Regex group index " + std::to_string(groupIndex) + " out of bounds for " + Utils::logEntryFieldToString(*field) + " (Line: " + std::to_string(lineNumber) + ")");
                }
                continue;
            }
        } else {
            // No group index specified, cannot extract from regex for standard fields
            if (std::holds_alternative<LogEntryField>(mapping.field) && std::get<LogEntryField>(mapping.field) != LogEntryField::CUSTOM) {
                entry.parsingErrors.emplace_back(ErrorCode::Error(Code::FieldNotFound, "No regex group index specified for " + Utils::logEntryFieldToString(std::get<LogEntryField>(mapping.field)) + " (Line: " + std::to_string(lineNumber) + ")"));
                continue; // Skip this mapping
            }
        }
        
        std::string extractedValue;
        if (mapping.groupIndex.has_value()) {
            if (!fixed && !matches[groupIndex].matched) {
                const auto* field = std::get_if<LogEntryField>(&mapping.field);
                // Missing timestamps and levels still need their usual diagnostics.
                if (!field || (*field != LogEntryField::TIMESTAMP && *field != LogEntryField::LEVEL)) {
                    continue;
                }
            }
            if (fixed) {
                extractedValue = captures[groupIndex - 1];
            } else {
                extractedValue = matches[groupIndex].str();
            }
        }

        if (std::holds_alternative<LogEntryField>(mapping.field)) {
            LogEntryField field = std::get<LogEntryField>(mapping.field);
            switch (field) {
                case LogEntryField::TIMESTAMP: {
                    if (extractedValue.empty() && mapping.groupIndex.has_value()) { // Only consider empty if it was supposed to be extracted
                        entry.parsingErrors.emplace_back(ErrorCode::Error(Code::TimestampParsingFailed, "Timestamp field empty (Line: " + std::to_string(lineNumber) + ")"));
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
                    const auto mapped = customLevelMappings.find(extractedValue);
                    if (mapped != customLevelMappings.end()) {
                        entry.level = mapped->second;
                    } else {
                        entry.level = Utils::stringToLogLevel(extractedValue);
                        if (entry.level == LogLevel::UNKNOWN) {
                            entry.parsingErrors.emplace_back(ErrorCode::Error(Code::MalformedLogEntry, "Unknown log level: " + Utils::formatErrorPreview(extractedValue) + " (Line: " + std::to_string(lineNumber) + ")"));
                        }
                    }
                    break;
                }
                case LogEntryField::MESSAGE:
                    entry.message = std::move(extractedValue);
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
                        if (Utils::parseStructuredData(*entry.structuredData, entry.customFields, *pattern)) break;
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

    if (!continuation.empty()) {
        entry.message.append(continuation);
        if (_enableMessageKvParsing) {
            Utils::parseLegacyStructuredData(std::string(continuation.substr(1)), entry.customFields);
        }
    }
    for (auto& [name, value] : namedCaptures) {
        entry.customFields.insert_or_assign(name, std::move(value));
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
    entry.sourceFile = sourceFile;
    entry.sourceLineNumber = lineNumber;
    entry.message.reserve(prefix.size() + line.size());
    entry.message.append(prefix).append(line);
    entry.parsingErrors.push_back(std::move(result.error()));
    return entry;
}

ErrorCode::Result<LogEntry> DefaultLogParser::parseBufferedEntry() const {
    auto res = parseLineInternal(currentLogEntryBuffer, currentLogEntryStartLineNumber, currentLogEntrySourceFile);
    if (res.has_value() && currentLogEntryTruncated) {
        res->parsingErrors.emplace_back(
            Code::BufferLimitExceeded,
            "Multi-line log entry truncated due to buffer limit",
            std::to_string(currentLogEntryStartLineNumber));
    }
    return res;
}

// New API for multi-line log processing
std::optional<ErrorCode::Result<LogEntry>> DefaultLogParser::processLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) {
    lastProcessedLineNumber = lineNumber;

    // Without a start pattern, parse each line immediately with no buffering.
    if (!logEntryStartRegex) {
        return parseLineInternal(line, lineNumber, sourceFile);
    }

    std::optional<ErrorCode::Result<LogEntry>> result;
    const bool isNewEntryStart = std::regex_search(line.begin(), line.end(), *logEntryStartRegex);

    if (isNewEntryStart && !bufferedLineNumbers.empty()) {
        result = parseBufferedEntry();
        currentLogEntryBuffer.clear();
        bufferedLineNumbers.clear();
        currentLogEntryStartLineNumber = 0;
        currentLogEntrySourceFile.clear();
        currentLogEntryTruncated = false;
    }

    if (bufferedLineNumbers.empty()) {
        // Keep the start line whole regardless of _maxMultiLineBufferSize.
        currentLogEntryBuffer = std::string(line);
        bufferedLineNumbers.push_back(lineNumber);
        currentLogEntryStartLineNumber = lineNumber;
        currentLogEntrySourceFile = sourceFile;
        currentLogEntryTruncated = false;
    } else if (!currentLogEntryTruncated) {
        const bool fits = currentLogEntryBuffer.size() < _maxMultiLineBufferSize &&
                          line.size() + 1 <= _maxMultiLineBufferSize - currentLogEntryBuffer.size();
        if (fits) {
            currentLogEntryBuffer.push_back('\n');
            currentLogEntryBuffer.append(line);
            bufferedLineNumbers.push_back(lineNumber);
        } else {
            if (currentLogEntryBuffer.size() + 1 < _maxMultiLineBufferSize) {
                const size_t maxLineBytes = _maxMultiLineBufferSize - currentLogEntryBuffer.size() - 1;
                const std::string_view cut = Utils::truncateUtf8(line, maxLineBytes);
                if (!cut.empty()) {
                    currentLogEntryBuffer.push_back('\n');
                    currentLogEntryBuffer.append(cut);
                    bufferedLineNumbers.push_back(lineNumber);
                }
            }
            currentLogEntryTruncated = true;
        }
    }

    return result;
}

std::vector<ErrorCode::Result<LogEntry>> DefaultLogParser::flushRemaining() {
    std::vector<ErrorCode::Result<LogEntry>> flushedEntries;
    if (!bufferedLineNumbers.empty()) {
        flushedEntries.push_back(parseBufferedEntry());
        currentLogEntryBuffer.clear();
        bufferedLineNumbers.clear();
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
            onEntry(*optionalResult);
        }
    }
    // Flush any remaining buffered log entries at the end of the stream
    for (auto& result : flushRemaining()) {
        onEntry(result);
    }
}




