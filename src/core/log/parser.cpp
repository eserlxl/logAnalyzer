// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

// Default implementation of ILogParser using regex
#include "config/common_types.h"
#include "config/settings.h"
#include "core/log/json_parser.h"
#include "core/log/known_formats.h"
#include "core/log/parser.h"
#include "core/log/parser_utils.h"

#include "utils/time.h"
#include "utils/string.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <utility>

namespace {

using WarningLogger = std::optional<std::function<void(const std::string&)>>;

void warn(const WarningLogger& logger, const std::string& warning) {
    if (logger) {
        (*logger)(warning);
    } else {
        std::cerr << warning << '\n';
    }
}

void warnParseError(const WarningLogger& logger, size_t lineNumber, const std::string& sourceFile, const std::string& message) {
    warn(logger, "Warning: Failed to parse line " + std::to_string(lineNumber) + " in " + sourceFile + ": " + message);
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

struct DefaultLogParser::TimeCache {
    std::mutex mutex;
    std::optional<std::string> zone;
    std::string text;
    std::chrono::system_clock::time_point instant;
};

ErrorCode::Result<std::unique_ptr<DefaultLogParser>> DefaultLogParser::create(const LogAnalyzerSettings& settings) {
    auto parser = create(settings.lineParsePattern, settings.fieldMappings, settings.customLogLevelMappings,
                         settings.logEntryStartPattern, settings.caseSensitiveParsing,
                         settings.parserErrorAction.value_or(ParserErrorAction::Warn),
                         settings.maxMultilineBufferSize.value_or(DEFAULT_MAX_BUFFER_SIZE), true, std::nullopt,
                         settings.exportSettings.usesRawText());
    if (parser && (*parser)->useDefaultLayout && settings.recognizeFormats) {
        // Clones share only the object reader. The outer parser handles raw text, errors and warnings.
        (*parser)->jsonParser = std::make_shared<const JsonLogParser>(
            settings.customLogLevelMappings, ParserErrorAction::Ignore, std::nullopt, false, settings.fieldMappings);
        (*parser)->retainRecognizedText = settings.exportSettings.keepRecognizedText;
    }
    return parser;
}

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
    auto flags = std::regex::optimize;
    if (!caseSensitive.value_or(true)) flags |= std::regex::icase;
    try {
        compiledLogPattern = Utils::compileRegex(pattern, flags);
    } catch (const std::regex_error& e) {
        return std::unexpected(ErrorCode::Error(Code::InvalidRegex, "Invalid main regex pattern: " + std::string(e.what())));
    }

    std::optional<std::regex> compiledLogEntryStartRegex;
    // An empty pattern would match every line and hold each entry back until the next line.
    if (logEntryStartPattern == "") logEntryStartPattern.reset();
    if (logEntryStartPattern) {
        try {
            compiledLogEntryStartRegex = Utils::compileRegex(*logEntryStartPattern, flags);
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
    parser->useDefaultLayout = parser->patternString == defaultLayoutPattern;
    if (parser->useDefaultLayout) parser->lastTime = std::make_shared<TimeCache>();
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
            warn(_warningLogger, "Warning: " + pattern.error().message);
        }
    }
}

// Clone method implementation
std::unique_ptr<ILogParser> DefaultLogParser::clone() const {
    auto copy = std::make_unique<DefaultLogParser>(*this);
    if (lastTime) copy->lastTime = std::make_shared<TimeCache>();
    return copy;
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
        if (newline != std::string_view::npos) continuation = line.substr(newline);
        if (!matched && jsonParser) {
            const auto finishKnown = [&](LogEntry& entry, bool messagePairs) {
                entry.message.append(continuation);
                return finishEntry(std::move(entry), lineNumber, sourceFile, truncated, messagePairs);
            };
            const auto readObject = [&](std::string_view text) -> std::optional<ErrorCode::Result<LogEntry>> {
                if (KnownFormats::startsJsonObject(text)) return jsonParser->parseLineInternal(text, lineNumber, sourceFile);
                auto pairs = KnownFormats::parseLogfmt(text);
                if (!pairs || !jsonParser->holdsEntry(*pairs)) return std::nullopt;
                return jsonParser->parseObject(std::move(*pairs), text, lineNumber, sourceFile);
            };
            LogEntry entry;
            const bool json = KnownFormats::startsJsonObject(firstLine);
            const bool access = !json && KnownFormats::parseAccessLog(firstLine, entry, _enableMessageKvParsing, customLevelMappings);
            if (auto object = access ? std::nullopt : readObject(firstLine)) {
                if (!*object) return *object;
                if (_retainRaw) (*object)->raw = line;
                return finishKnown(**object, !json);
            }
            constexpr LogLevel unset{-1}; // A header can name every other value, also the one for lines without a level.
            entry.level = unset;
            if (access || KnownFormats::parseLevelAndTime(firstLine, customLevelMappings, entry, _enableMessageKvParsing)) {
                if (entry.level == unset) {
                    const auto it = customLevelMappings.find("");
                    entry.level = it == customLevelMappings.end() ? LogLevel::UNKNOWN : it->second;
                    // An entry in JSON or logfmt behind a syslog tag or a docker logs -t time gives the level too.
                    const auto object = access ? std::nullopt : readObject(entry.message);
                    const auto noMessage = [](const auto& error) { return error.message == "Missing 'message' field"; };
                    if (object && *object && std::ranges::none_of((*object)->parsingErrors, noMessage) && (*object)->level != LogLevel::UNKNOWN) {
                        entry.level = (*object)->level;
                    }
                }
                if (_retainRaw || retainRecognizedText) entry.raw = line;
                entry.sourceFile = sourceFile;
                entry.sourceLineNumber = lineNumber;
                return finishKnown(entry, !access);
            }
        }
        if (!matched) {
            return std::unexpected(ErrorCode::Error(
                Code::MalformedLogEntry,
                "Line does not match log pattern: " + Utils::formatErrorPreview(line),
                std::to_string(lineNumber)));
        }
    }

    LogEntry entry;
    if (_retainRaw) entry.raw = line;
    entry.sourceFile = sourceFile;
    entry.sourceLineNumber = lineNumber;
    std::vector<std::pair<const std::string&, std::string>> namedCaptures;
    std::vector<std::string> earlierMessages;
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
            if (!mapping.groupIndex && mapping.key) continue; // For JSON input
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
        // Other formats can infer the year or interpret the same capture differently.
        std::unique_lock<std::mutex> timeLock;
        if (lastTime && groupIndex == 1 && standardField && *standardField == LogEntryField::TIMESTAMP &&
            mapping.formats.size() == 1 && mapping.formats.front() == "%Y-%m-%d %H:%M:%S") {
            std::optional<std::string_view> zone;
            if (const char* tz = std::getenv("TZ")) zone = tz;
            timeLock = std::unique_lock(lastTime->mutex);
            if (lastTime->zone != zone) {
                lastTime->text.clear();
                lastTime->zone = zone;
            } else if (lastTime->text == captures[0]) {
                matchedTimestamp = true;
                entry.timestamp = lastTime->instant;
                continue;
            }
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
                    auto result = Utils::parseMappedTime(extractedValue, mapping.formats);
                    if (result.has_value()) {
                        entry.timestamp = result.value();
                        if (timeLock) {
                            lastTime->text = std::move(extractedValue);
                            lastTime->instant = *result;
                        }
                    } else {
                        entry.parsingErrors.emplace_back(result.error());
                    }
                    break;
                }
                case LogEntryField::LEVEL: {
                    matchedLevel = true;
                    auto level = Utils::findLogLevel(extractedValue, customLevelMappings, Config::logLevelMap());
                    if (!level && jsonParser && groupIndex == 2 && extractedValue == "LOG") level = LogLevel::INFO;
                    entry.level = level.value_or(LogLevel::UNKNOWN);
                    if (!level) unknownLevel(extractedValue);
                    break;
                }
                case LogEntryField::MESSAGE:
                    // Only the last capture supplies the message, but all captures contribute pairs.
                    if (matchedMessage && _enableMessageKvParsing) earlierMessages.push_back(std::move(entry.message));
                    matchedMessage = true;
                    entry.message = std::move(extractedValue);
                    entry.message.append(continuation);
                    break;
                case LogEntryField::THREAD_ID:
                    entry.threadId = std::move(extractedValue);
                    break;
                case LogEntryField::SOURCE_FILE:
                    entry.sourceFile = std::move(extractedValue);
                    break;
                case LogEntryField::LINE_NUMBER:
                    Utils::readNumber(extractedValue, entry.sourceLineNumber, "line number", entry.parsingErrors);
                    break;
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
                    Utils::readNumber(extractedValue, entry.id, "ID", entry.parsingErrors);
                    break;
                case LogEntryField::CUSTOM:
                case LogEntryField::RAW:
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

    if (!matchedMessage) entry.message.assign(continuation);
    for (auto& [name, value] : namedCaptures) {
        entry.customFields.insert_or_assign(name, std::move(value));
    }

    return finishEntry(std::move(entry), lineNumber, sourceFile, truncated, true, earlierMessages);
}

ErrorCode::Result<LogEntry> DefaultLogParser::finishEntry(LogEntry entry, size_t lineNumber, const std::string& sourceFile,
                                                         bool truncated, bool messagePairs, std::span<const std::string> earlierMessages) const {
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
    if (_enableMessageKvParsing && messagePairs && (!_messageKvPredicate || _messageKvPredicate(entry))) {
        // Mapped fields, headers and top-level logfmt keys win over message pairs.
        std::map<std::string, std::string> pairs;
        auto& fields = entry.customFields.empty() ? entry.customFields : pairs;
        for (const auto& message : earlierMessages) Utils::parseLegacyStructuredData(message, fields);
        Utils::parseLegacyStructuredData(entry.message, fields);
        entry.customFields.merge(pairs);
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

// A blank line holds no entry, as in JSON input, unless the pattern accepts it.
bool DefaultLogParser::isSkipped(std::string_view text) const {
    if (currentLogEntryTruncated || !Utils::isBlank(text)) return false;
    const auto firstLine = text.substr(0, text.find('\n'));
    return useDefaultLayout || !std::regex_match(firstLine.begin(), firstLine.end(), logPattern);
}

ErrorCode::Result<LogEntry> DefaultLogParser::parseBufferedEntry() const {
    return parseLineInternal(currentLogEntryBuffer, currentLogEntryStartLineNumber, currentLogEntrySourceFile, currentLogEntryTruncated);
}

// Multi-line log processing
std::optional<ErrorCode::Result<LogEntry>> DefaultLogParser::processLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) {
    // Without a start pattern, parse each line immediately with no buffering.
    if (!logEntryStartRegex) {
        if (isSkipped(line)) return std::nullopt;
        return parseLineInternal(line, lineNumber, sourceFile);
    }

    std::optional<ErrorCode::Result<LogEntry>> result;
    if (bufferedLineCount == 0 || std::regex_search(line.begin(), line.end(), *logEntryStartRegex)) {
        if (bufferedLineCount != 0 && !isSkipped(currentLogEntryBuffer)) result = parseBufferedEntry();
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
    if (bufferedLineCount != 0 && !isSkipped(currentLogEntryBuffer)) {
        if ((bufferedLineCount > 1 || currentLogEntryTruncated) && currentLogEntryStartLineNumber == 1) {
            const auto firstLine = std::string_view(currentLogEntryBuffer).substr(0, currentLogEntryBuffer.find('\n'));
            if (!std::regex_search(firstLine.begin(), firstLine.end(), *logEntryStartRegex)) {
                warn(_warningLogger, "Warning: No line of " + currentLogEntrySourceFile +
                                     " matches the multi-line start pattern, so all lines form one entry.");
            }
        }
        flushedEntries.push_back(parseBufferedEntry());
    }
    currentLogEntryBuffer.clear();
    bufferedLineCount = 0;
    currentLogEntryStartLineNumber = 0;
    currentLogEntrySourceFile.clear();
    currentLogEntryTruncated = false;
    if (lastTime) {
        std::lock_guard lock(lastTime->mutex);
        lastTime->text.clear();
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
                onEntry(std::move(*optionalResult));
            } catch (...) {
                // The next stream must not begin with an entry of this one.
                currentLogEntryBuffer.clear();
                bufferedLineCount = 0;
                throw;
            }
        }
    }
    auto remaining = flushRemaining();
    if (inputStream.bad()) {
        // The pending entry can be incomplete.
        onEntry(std::unexpected(ErrorCode::Error::fileNotReadable(sourceFile)));
        return;
    }
    for (auto& result : remaining) {
        onEntry(std::move(result));
    }
}




