// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef LOG_TYPES_H
#define LOG_TYPES_H

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <regex> // Required for std::regex
#include <limits> // Required for std::numeric_limits
#include <variant> // Required for std::variant
#include <nlohmann/json.hpp> // Required for JSON serialization
#include "core/error.h" // For Error struct and Result alias
#include "core/log/parser_utils.h"
#include "core/CaseInsensitiveLess.h" // Include the new header for CaseInsensitiveLess comparator
#include "utils/string.h"

// Enum for different pattern matching types
enum class PatternType { Literal, Regex, Wildcard };

enum class LogLevel {
    TRACE,
    DEBUG,
    INFO,
    WARNING,
    ERROR,
    CRITICAL,
    FATAL,
    UNKNOWN
};

// Moved into Utils namespace
namespace Utils {
    LogLevel stringToLogLevel(const std::string &levelStr, const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> &customMappings);
    LogLevel stringToLogLevel(const std::string &levelStr);
    // The level of a name in a log, first as written, then without the blanks around it: log4j and logback write "[INFO ]".
    std::optional<LogLevel> findLogLevel(const std::string& name, const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess>& custom,
                                         const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess>& known);
    std::string logLevelToString(LogLevel level);
}


// Specifies which LogEntry field a regex capture group maps to
enum class LogEntryField {
  UNKNOWN,
  ID,
  TIMESTAMP,
  LEVEL,
  MESSAGE,
  SOURCE_FILE,
  LINE_NUMBER,
  THREAD_ID,
  MODULE,
  HOST,
  CUSTOM,
  STRUCTURED_FIELD,
  RAW // The original text of an entry. Only an export names it. Elsewhere, raw is a custom field.
};

// Defines the mapping from a regex capture group, or from a key of JSON input, to a LogEntry field
struct FieldMapping {
  std::variant<LogEntryField, std::string> field;
  std::optional<size_t> groupIndex; // Use std::optional to represent unset index
  std::vector<std::string> formats; // Time formats for TIMESTAMP, regexes of the key-value pairs for STRUCTURED_FIELD
  std::optional<std::string> customFieldType; // For custom fields, explicitly state the type if known (e.g., "int", "string", "datetime")
  using KvPattern = std::shared_ptr<const std::regex>;
  KvPattern compiledKvPattern; // The first pattern remains available to single-pattern callers.
  std::vector<KvPattern> compiledKvPatterns;
  std::optional<std::string> key; // For JSON input: the key, or a.b for the key b in the object a. Text input reads groupIndex.

  // Default constructor
  FieldMapping() : field(LogEntryField::UNKNOWN) {}

  // Constructor for enum fields (existing behavior, adapted for variant)
  FieldMapping(LogEntryField f, std::optional<size_t> groupIdx = std::nullopt, const std::vector<std::string>& fmts = {})
      : field(f), groupIndex(groupIdx), formats(fmts) {}

  // Constructor for enum fields with int groupIndex (for backward compatibility with old API)
  [[deprecated("Use constructor with std::optional<size_t> for groupIndex")]]
  FieldMapping(LogEntryField f, int gi, const std::string& fmt = "")
      : field(f), groupIndex(gi == -1 ? std::nullopt : std::make_optional(static_cast<size_t>(gi))) {
    if (!fmt.empty()) {
        formats.push_back(fmt);
    }
  }

  // Constructor for enum fields with int groupIndex and const char* format (for backward compatibility)
  [[deprecated("Use constructor with std::optional<size_t> for groupIndex and std::vector<std::string> for formats")]]
  FieldMapping(LogEntryField f, int gi, const char* fmt)
      : field(f), groupIndex(gi == -1 ? std::nullopt : std::make_optional(static_cast<size_t>(gi))) {
    if (fmt != nullptr && *fmt != '\0') {
        formats.push_back(fmt);
    }
  }

  // Constructor for custom string fields
  FieldMapping(const std::string& customFieldName, std::optional<size_t> groupIdx = std::nullopt, const std::vector<std::string>& fmts = {}, const std::optional<std::string>& customType = std::nullopt)
      : field(customFieldName), groupIndex(groupIdx), formats(fmts), customFieldType(customType) {}

  // Convenience overload for custom string fields with a single format string
  FieldMapping(const std::string& customFieldName, std::optional<size_t> groupIdx, const std::string& format, const std::optional<std::string>& customType = std::nullopt)
      : field(customFieldName), groupIndex(groupIdx), formats({format}), customFieldType(customType) {}

  // Explicitly defined copy and move constructors/assignment operators for robust vector usage
  FieldMapping(const FieldMapping&) = default;
  FieldMapping(FieldMapping&&) = default;
  FieldMapping& operator=(const FieldMapping&) = default;
  FieldMapping& operator=(FieldMapping&&) = default;

  ErrorCode::Result<KvPattern> compileKvPattern(std::vector<KvPattern>* patterns = nullptr) const {
    if (patterns) patterns->clear();
    const auto* type = std::get_if<LogEntryField>(&field);
    if (!type || *type != LogEntryField::STRUCTURED_FIELD) {
        return {};
    }
    std::vector<KvPattern> compiled;
    if (formats.empty()) {
        if (!compiledKvPattern) return {};
        compiled.push_back(compiledKvPattern);
    }
    for (const auto& pattern : formats) {
        if (Utils::isBlank(pattern)) continue;
        try {
            compiled.push_back(std::make_shared<const std::regex>(Utils::compileRegex(pattern, std::regex::optimize)));
        } catch (const std::regex_error& e) {
            return std::unexpected(ErrorCode::Error(Code::InvalidRegex,
                "Invalid regex pattern for STRUCTURED_FIELD: " + pattern + " - " + e.what()));
        }
    }
    if (compiled.empty()) {
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument,
            "FieldMapping for STRUCTURED_FIELD requires at least one non-empty regex format"));
    }
    auto first = compiled.front();
    if (patterns) *patterns = std::move(compiled);
    return first;
  }
};

// Forward declarations to break circular dependency with utils/core.h
namespace Utils {
    std::string logEntryFieldToString(LogEntryField field);
    LogEntryField stringToLogEntryField(const std::string& fieldStr);
}

// --- JSON Conversion for FieldMapping ---
inline void to_json(nlohmann::json& j, const FieldMapping& fm) {
    j = nlohmann::json::object();
    if (fm.key) j["key"] = *fm.key;
    if (fm.groupIndex) {
        j["groupIndex"] = *fm.groupIndex;
    } else if (!fm.key) {
        j["groupIndex"] = nullptr;
    }
    // Handle the variant for field
    if (std::holds_alternative<LogEntryField>(fm.field)) {
        const auto field = std::get<LogEntryField>(fm.field);
        j["field"] = Utils::logEntryFieldToString(field);
        if (field == LogEntryField::STRUCTURED_FIELD && fm.formats.empty()) return;
    } else if (std::holds_alternative<std::string>(fm.field)) {
        j["field"] = std::get<std::string>(fm.field);
        if (fm.customFieldType) {
            j["customFieldType"] = *fm.customFieldType;
        }
    }
    j["formats"] = fm.formats;
}

inline void from_json(const nlohmann::json& j, FieldMapping& fm) {
    fm = FieldMapping{};
    if (const auto key = j.find("key"); key != j.end() && !key->is_null()) {
        if (!key->is_string() || key->get_ref<const std::string&>().empty()) {
            throw nlohmann::json::type_error::create(302, "FieldMapping 'key' must be a non-empty string or null", &j);
        }
        fm.key = key->get<std::string>();
    }

    const auto groupIndex = j.find("groupIndex");
    if (groupIndex == j.end()) {
        if (!fm.key) throw nlohmann::json::parse_error::create(101, 0, "FieldMapping must contain 'groupIndex' or 'key'", &j);
    } else if (groupIndex->is_number_integer()) {
        if (!groupIndex->is_number_unsigned() && groupIndex->get<long long>() < 0) {
            throw nlohmann::json::type_error::create(302, "FieldMapping 'groupIndex' must be non-negative when provided", &j);
        }
        fm.groupIndex = groupIndex->get<size_t>();
    } else if (!groupIndex->is_null()) {
        throw nlohmann::json::type_error::create(302, "FieldMapping 'groupIndex' must be an integer or null", &j);
    }

    if (const auto formats = j.find("formats"); formats != j.end() && !formats->is_null()) {
        if (!formats->is_array()) {
            throw nlohmann::json::type_error::create(302, "FieldMapping 'formats' must be an array or null", &j);
        }
        fm.formats = formats->get<std::vector<std::string>>();
    }

    // Field identifier (enum or string)
    if (!j.contains("field")) {
        throw nlohmann::json::parse_error::create(101, 0, "FieldMapping must contain 'field'", &j);
    }

    if (j.at("field").is_string()) {
        const auto fieldStr = Utils::trim(j.at("field").get_ref<const std::string&>());
        if (fieldStr.empty()) {
            throw nlohmann::json::parse_error::create(101, 0, "FieldMapping 'field' cannot be empty", &j);
        }
        if (Utils::caseInsensitiveEquals(fieldStr, "CUSTOM")) {
            throw nlohmann::json::parse_error::create(101, 0, "FieldMapping 'field' cannot be reserved token 'CUSTOM'; provide a concrete custom field name", &j);
        }
        LogEntryField standardField = Utils::stringToLogEntryField(fieldStr);
        if (standardField != LogEntryField::UNKNOWN) {
            fm.field = standardField;
            if (standardField == LogEntryField::STRUCTURED_FIELD && j.contains("formats") &&
                j.at("formats").is_array() && fm.formats.empty()) {
                throw nlohmann::json::parse_error::create(101, 0, "STRUCTURED_FIELD 'formats' cannot be an empty array", &j);
            }
            if (j.contains("customFieldType")) {
                throw nlohmann::json::parse_error::create(101, 0, "FieldMapping 'customFieldType' is only valid for custom fields", &j);
            }
        } else {
            fm.field = fieldStr; // It's a custom field name
            if (const auto type = j.find("customFieldType"); type != j.end() && !type->is_null()) {
                if (!type->is_string()) {
                    throw nlohmann::json::type_error::create(302, "FieldMapping 'customFieldType' must be a string or null", &j);
                }
                fm.customFieldType = Utils::trim(type->get_ref<const std::string&>());
                if (fm.customFieldType->empty()) {
                    throw nlohmann::json::parse_error::create(101, 0, "FieldMapping 'customFieldType' cannot be empty", &j);
                }
            }
        }
    } else {
        throw nlohmann::json::type_error::create(302, "FieldMapping 'field' must be a string", &j);
    }

    auto pattern = fm.compileKvPattern(&fm.compiledKvPatterns);
    if (!pattern) {
        throw nlohmann::json::parse_error::create(101, 0, pattern.error().message, &j);
    }
    fm.compiledKvPattern = std::move(*pattern);
}

// LogEntry structure enhancement

enum class ParseError {
    SUCCESS,
    PARTIAL_FAILURE,
    UNKNOWN_ERROR,
    INVALID_REGEX_PATTERN,
    FILE_ERROR, // For file not found/not readable errors
    SETTINGS_RESTORE_FAILED, // For when restoring settings fails
    CANCELLED // For operation cancellation
};

enum class ParserErrorAction {
    Ignore,
    Warn,
    Throw
};

struct LogParseError {
    ParseError error;
    std::string message;
    size_t lineNumber;
    std::optional<ErrorCode::Error> originalError; // The underlying ErrorCode::Error

    // Default constructor
    LogParseError(ParseError err = ParseError::UNKNOWN_ERROR, std::string msg = "", size_t line = 0)
        : error(err), message(std::move(msg)), lineNumber(line), originalError(std::nullopt) {}

    // Constructor with original ErrorCode::Error
    LogParseError(ParseError err, std::string msg, size_t line, const ErrorCode::Error& original)
        : error(err), message(std::move(msg)), lineNumber(line), originalError(original) {}
    
    // Constructor to convert ErrorCode::Error directly
    explicit LogParseError(const ErrorCode::Error& err, size_t line = 0)
        : message(err.message), lineNumber(line), originalError(err) {
            // Map ErrorCode::Code to ParseError if possible
            if (err.code == Code::FileNotFound || err.code == Code::FileNotReadable) {
                error = ParseError::FILE_ERROR;
            } else if (err.code == Code::InvalidRegex) {
                error = ParseError::INVALID_REGEX_PATTERN;
            } else if (err.code == Code::SettingsRestoreFailed) {
                error = ParseError::SETTINGS_RESTORE_FAILED;
            } else {
                error = ParseError::UNKNOWN_ERROR;
            }
        }
};

struct AnalysisReport {
    size_t linesProcessed = 0;
    size_t successfulParses = 0;
    std::vector<LogParseError> parseErrors;
    ParseError status = ParseError::SUCCESS;
};

struct LogEntry {
  std::optional<size_t> id; // Unique identifier for each log entry
  std::string sourceFile; // The file from which this entry was read
  std::optional<size_t> sourceLineNumber; // Line number in the source file
  std::optional<std::chrono::system_clock::time_point> timestamp;
  LogLevel level = LogLevel::UNKNOWN;
  std::string message;
  std::optional<std::string> threadId; // Direct member for thread ID
  std::optional<std::string> module;   // Direct member for module
  std::optional<std::string> host;     // Direct member for host
  std::map<std::string, std::string> customFields;
  std::optional<std::string> structuredData; // Raw structured data string
  std::vector<ErrorCode::Error> parsingErrors; // Added to store parsing errors
  std::optional<std::string> raw;

  // Helper to check if any parsing errors occurred
  bool hasParsingErrors() const {
      return !parsingErrors.empty();
  }

  // Helper to get all error messages concatenated
  std::string getParsingErrorsAsString() const {
      if (parsingErrors.empty()) {
          return "";
      }
      std::stringstream ss;
      for (size_t i = 0; i < parsingErrors.size(); ++i) {
          ss << parsingErrors[i].message;
          if (i < parsingErrors.size() - 1) {
              ss << "; ";
          }
      }
      return ss.str();
  }

  // Auto-generate C++20 default comparison
  // This is the simplest and most robust way to ensure all members are compared.
  // The compiler will do the right thing.
  bool operator==(const LogEntry &other) const = default;

  // Convert LogEntry to nlohmann::json
  nlohmann::json toJson() const;
};


#endif // LOG_TYPES_H
