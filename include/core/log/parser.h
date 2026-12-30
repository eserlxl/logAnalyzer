// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef LOG_PARSER_H
#define LOG_PARSER_H

#include "core/log/types.h" // Includes LogEntryField, FieldMapping, etc.
#include "core/error.h" // For Error struct and Result alias
#include "core/CaseInsensitiveLess.h"
#include <functional>
#include <istream>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class JsonLogParser;
struct LogAnalyzerSettings;

// Interface for pluggable log parsers
class ILogParser {
public:
    virtual ~ILogParser() = default;
    virtual ErrorCode::Result<LogEntry> parseLine(std::string_view line,
                                  size_t lineNumber,
                                  const std::string& sourceFile) const = 0; // Added sourceFile and ErrorCode::Result<LogEntry>
    virtual std::unique_ptr<ILogParser> clone() const = 0;

    // Multi-line log processing
    // Returns an optional ErrorCode::Result<LogEntry> if a full log entry is formed.
    // Otherwise, it accumulates the line internally.
    virtual std::optional<ErrorCode::Result<LogEntry>> processLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) = 0; // Added sourceFile and ErrorCode::Result<LogEntry>

    // Call this at the end of input to get any remaining buffered log entries.
    virtual std::vector<ErrorCode::Result<LogEntry>> flushRemaining() = 0; // Changed from ParseResult to ErrorCode::Result<LogEntry>

    /**
     * @brief Processes a whole stream of log data.
     * @param inputStream The input stream to read lines from.
     * @param onEntry A callback function invoked for each parsed LogEntry (or error).
     * @param sourceFile The filename associated with the stream (for error reporting).
     */
    virtual void processStream(
        std::istream& inputStream, 
        const std::function<void(ErrorCode::Result<LogEntry>)>& onEntry,
        const std::string& sourceFile = "stream") = 0;

    // Returns the raw pattern string used by the parser.
    virtual std::string getPatternString() const = 0;

    // Returns the field mappings configured for the parser.
    virtual const std::vector<FieldMapping>& getFieldMappings() const = 0;

    // Returns the optional pattern string used to identify the start of a log entry.
    virtual std::optional<std::string> getLogEntryStartPatternString() const = 0;

    // Returns the number of lines currently buffered for a multi-line entry.
    virtual size_t getCurrentBufferedLineCount() const = 0;

    // Returns the content currently buffered for a multi-line entry.
    virtual std::string_view getCurrentBufferedContent() const = 0;
};

// Default implementation of ILogParser using regex
//
// THIS CLASS IS NOT THREAD-SAFE.
// Instances of DefaultLogParser maintain internal state related to multi-line log entry
// processing (e.g., currentLogEntryBuffer, bufferedLineCount). Concurrent calls to
// state-modifying methods like processLine(), processStream(), or flushRemaining()
// on the same instance from multiple threads will lead to race conditions and
// undefined behavior.
//
// For multi-threaded environments, ensure that:
// 1. Each thread uses its own independent DefaultLogParser instance (e.g., by calling clone()).
// 2. Access to a shared DefaultLogParser instance is protected by external synchronization
//    mechanisms (e.g., mutexes).
class DefaultLogParser : public ILogParser {
public:
    static constexpr size_t DEFAULT_MAX_BUFFER_SIZE = 10 * 1024 * 1024; // 10 MiB

    static ErrorCode::Result<std::unique_ptr<DefaultLogParser>> create(const LogAnalyzerSettings& settings);

    // Factory function to handle constructor errors
    static ErrorCode::Result<std::unique_ptr<DefaultLogParser>> create( // Changed to Result
        std::string pattern,
        std::vector<FieldMapping> fieldMappings,
        const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> &levelMappings,
        std::optional<std::string> logEntryStartPattern, // Reverted to string
        std::optional<bool> caseSensitive, // Case sensitivity for regex
        ParserErrorAction errorAction,
        size_t maxMultiLineBufferSize,
        bool enableMessageKvParsing, // Explicitly enable legacy KV parsing in MESSAGE field
        std::optional<std::function<void(const std::string&)>> warningLogger = std::nullopt,
        bool retainRaw = false
        );

    // Constructor with field mappings and level mappings, and optional log entry start pattern
    DefaultLogParser(
        std::string patternString, // The original pattern string
        std::regex compiledLogPattern, // The compiled pattern
        std::vector<FieldMapping> fieldMappings,
        const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> &levelMappings,
        std::optional<std::regex> compiledLogEntryStartRegex, // The compiled start regex
        std::optional<std::string> logEntryStartPatternString, // The original start regex string
        std::optional<bool> caseSensitive,
        ParserErrorAction errorAction,
        size_t maxMultiLineBufferSize,
        bool enableMessageKvParsing,
        std::optional<std::function<void(const std::string&)>> warningLogger = std::nullopt,
        bool retainRaw = false
        );

    // Disabling also omits access and syslog header keys. The predicate can skip just the message pairs.
    void setMessageKvParsing(bool enabled) {
        _enableMessageKvParsing = enabled;
        _messageKvPredicate = {};
    }
    void setMessageKvParsing(bool enabled, std::function<bool(const LogEntry&)> predicate) {
        _enableMessageKvParsing = enabled;
        _messageKvPredicate = std::move(predicate);
    }

    // Multi-line log processing
    std::optional<ErrorCode::Result<LogEntry>> processLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) override; // Changed to ErrorCode::Result<LogEntry>
    std::vector<ErrorCode::Result<LogEntry>> flushRemaining() override; // Changed to ErrorCode::Result<LogEntry>

    // processStream is not const because it calls processLine which modifies internal state.
    void processStream(
        std::istream& inputStream, 
        const std::function<void(ErrorCode::Result<LogEntry>)>& onEntry,
        const std::string& sourceFile) override;

    std::unique_ptr<ILogParser> clone() const override;

    // ILogParser overrides for introspection
    std::string getPatternString() const override { return patternString; }
    const std::vector<FieldMapping>& getFieldMappings() const override { return fieldMappings; }
    std::optional<std::string> getLogEntryStartPatternString() const override { return logEntryStartPatternString; }
    size_t getCurrentBufferedLineCount() const override { return bufferedLineCount; }
    std::string_view getCurrentBufferedContent() const override { return currentLogEntryBuffer; }

private:
    std::regex logPattern;
    std::string patternString;
    std::vector<FieldMapping> fieldMappings;
    std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> customLevelMappings;
    std::optional<std::regex> logEntryStartRegex; // Optional regex to identify the start of a log entry
    std::optional<std::string> logEntryStartPatternString;
    std::optional<bool> caseSensitive;
    bool useDefaultLayout = false;
    struct TimeCache;
    std::shared_ptr<TimeCache> lastTime;
    std::shared_ptr<const JsonLogParser> jsonParser;
    bool retainRecognizedText = false;

    std::string currentLogEntryBuffer;
    std::string currentLogEntrySourceFile; // To store the source file of the first line of a multi-line entry
    size_t currentLogEntryStartLineNumber = 0;
    size_t bufferedLineCount = 0;
    bool currentLogEntryTruncated = false;
    size_t _maxMultiLineBufferSize;
    bool _enableMessageKvParsing;
    std::function<bool(const LogEntry&)> _messageKvPredicate;
    std::optional<std::function<void(const std::string&)>> _warningLogger; // Configurable warning logger
    bool _retainRaw;

public:
    // Public override for ILogParser::parseLine
    // Concurrent calls share only immutable settings and the locked time cache.
    ErrorCode::Result<LogEntry> parseLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) const override; // Changed to ErrorCode::Result<LogEntry>

    // Internal parsing logic helper
    ErrorCode::Result<LogEntry> parseLineInternal(std::string_view line, size_t lineNumber, const std::string& sourceFile,
                                                  bool truncated = false) const;

    ParserErrorAction _parserErrorAction; // To store the error action

private:

    bool isSkipped(std::string_view text) const;
    ErrorCode::Result<LogEntry> finishEntry(LogEntry entry, size_t lineNumber, const std::string& sourceFile, bool truncated,
                                            bool messagePairs, std::span<const std::string> earlierMessages = {}) const;
    ErrorCode::Result<LogEntry> parseBufferedEntry() const;
};
#endif // LOG_PARSER_H
