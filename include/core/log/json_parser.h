// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef JSON_LOG_PARSER_H
#define JSON_LOG_PARSER_H

#include "core/log/parser.h" // For ILogParser
#include <nlohmann/json.hpp> // For JSON parsing

class JsonLogParser : public ILogParser {
public:
    JsonLogParser(const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess>& levelMappings,
                  ParserErrorAction errorAction,
                  std::optional<std::function<void(const std::string&)>> warningLogger = std::nullopt,
                  bool retainRaw = false,
                  std::vector<FieldMapping> fieldMappings = {}); // Only those with a key apply to JSON input.

    // ILogParser overrides
    ErrorCode::Result<LogEntry> parseLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) const override;
    std::unique_ptr<ILogParser> clone() const override;

    std::optional<ErrorCode::Result<LogEntry>> processLine(std::string_view line, size_t lineNumber, const std::string& sourceFile) override;
    std::vector<ErrorCode::Result<LogEntry>> flushRemaining() override;

    void processStream(std::istream& inputStream, 
                       const std::function<void(ErrorCode::Result<LogEntry>)>& onEntry,
                       const std::string& sourceFile) override;

    std::string getPatternString() const override { return "json"; }
    const std::vector<FieldMapping>& getFieldMappings() const override { return fieldMappings_; }
    std::optional<std::string> getLogEntryStartPatternString() const override { return std::nullopt; }
    size_t getCurrentBufferedLineCount() const override { return 0; } // JSON parsing is line-by-line, no buffering
    std::string_view getCurrentBufferedContent() const override { return ""; } // No buffering

private:
    friend class LogAnalyzer;
    friend class DefaultLogParser;

    const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> customLevelMappings_;
    ParserErrorAction parserErrorAction_;
    std::optional<std::function<void(const std::string&)>> warningLogger_;
    bool retainRaw_;
    std::vector<FieldMapping> fieldMappings_;

    // With levelOnly the entry holds only its level and message. An entry inside another line gives no more than its level.
    ErrorCode::Result<LogEntry> parseLineInternal(std::string_view line, size_t lineNumber, const std::string& sourceFile, bool levelOnly = false) const;
    bool mentionsLevel(std::string_view text) const;
    bool holdsEntry(const nlohmann::json& object) const;
    ErrorCode::Result<LogEntry> parseObject(nlohmann::json j, std::string_view line, size_t lineNumber, const std::string& sourceFile, bool levelOnly) const;
    void warnParseError(std::string_view line, size_t lineNumber, const std::string& sourceFile,
                        const std::string& message) const;
};

#endif // JSON_LOG_PARSER_H
