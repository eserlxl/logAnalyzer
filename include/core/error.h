// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include <string>
#include <expected> // For std::expected
#include <stdexcept> // For std::runtime_error

enum class Code {
    Unknown,
    InvalidArgument,
    FileNotFound,
    FileNotReadable,
    InvalidRegex,
    MalformedLogEntry,
    InvalidCLIOption,
    TimestampParsingFailed,
    BufferLimitExceeded, // Multi-line buffer overflow
    ConversionError, // Type conversion failures
    JsonParseError, // JSON parsing failures
    JsonTypeError, // For type mismatches in JSON processing
    MissingField, // For when a required field is missing in input data
    FieldNotFound, // When a log entry field is not found
    UnknownJsonError, // For generic JSON errors not covered by others
    ValidationError,
    Unexpected,
};

namespace ErrorCode {

// Define a common error structure for the application
struct Error : public std::runtime_error {
    Code code;
    std::string message;
    std::string jsonPath;

    // Constructor with message and jsonPath
    Error(Code c, std::string msg, std::string path) : std::runtime_error(msg), code(c), message(std::move(msg)), jsonPath(std::move(path)) {}

    // Constructor with message (jsonPath defaults to empty)
    Error(Code c, std::string msg) : Error(c, std::move(msg), "") {}

    // Default constructor for cases where only code is needed (jsonPath defaults to empty)
    Error(Code c) : Error(c, "Unknown Error", "") {}

    // Override what() method from std::runtime_error
    const char* what() const noexcept override {
        return message.c_str();
    }

    // Static factory for common errors
    static Error invalidArgument(const std::string& argName, const std::string& path = "") {
        return Error(Code::InvalidArgument, "Invalid argument: " + argName, path);
    }
    static Error fileNotFound(const std::string& filePath, const std::string& path = "") {
        return Error(Code::FileNotFound, "File not found: " + filePath, path);
    }
    static Error fileNotReadable(const std::string& filePath, const std::string& path = "") {
        return Error(Code::FileNotReadable, "File not readable: " + filePath, path);
    }
    static Error unexpected(const std::string& details, const std::string& path = "") {
        return Error(Code::Unexpected, "Unexpected error: " + details, path);
    }

    bool operator==(const Error& other) const {
        return code == other.code && message == other.message && jsonPath == other.jsonPath;
    }


    // Convert Code to string
    static std::string toString(Code code) {
        switch (code) {
            case Code::Unknown: return "Unknown";
            case Code::InvalidArgument: return "InvalidArgument";
            case Code::FileNotFound: return "FileNotFound";
            case Code::FileNotReadable: return "FileNotReadable";
            case Code::InvalidRegex: return "InvalidRegex";
            case Code::MalformedLogEntry: return "MalformedLogEntry";
            case Code::InvalidCLIOption: return "InvalidCLIOption";
            case Code::TimestampParsingFailed: return "TimestampParsingFailed";
            case Code::BufferLimitExceeded: return "BufferLimitExceeded";
            case Code::ConversionError: return "ConversionError";
            case Code::JsonParseError: return "JsonParseError";
            case Code::JsonTypeError: return "JsonTypeError";
            case Code::MissingField: return "MissingField";
            case Code::FieldNotFound: return "FieldNotFound";
            case Code::UnknownJsonError: return "UnknownJsonError";
            case Code::ValidationError: return "ValidationError";
            case Code::Unexpected: return "Unexpected";
            default: return "UnknownCode";
        }
    }

    // Convert to string for logging or display
    std::string toString() const {
        std::string fullMessage = toString(code);
        if (!message.empty()) {
            fullMessage += ": " + message;
        }
        if (!jsonPath.empty()) {
            // Parsers store a line number here. InvalidArgument comes from filters, whose callers can name a path "2".
            const bool line = code != Code::InvalidArgument && jsonPath.find_first_not_of("0123456789") == std::string::npos;
            fullMessage += line ? " at line " : " at JSON path: ";
            fullMessage += jsonPath;
        }
        return fullMessage;
    }
};

// Helper function to expose Code -> String conversion within namespace
inline std::string toString(Code code) {
    return Error::toString(code);
}

// Type alias for std::expected to simplify function signatures
template<typename T>
using Result = std::expected<T, Error>;

} // namespace ErrorCode
