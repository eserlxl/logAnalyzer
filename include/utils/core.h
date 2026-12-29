// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef UTILS_H
#define UTILS_H

#include "core/log/types.h"   // For LogEntryField, LogLevel
#include "core/CaseInsensitiveLess.h"     // For CaseInsensitiveLess comparator
#include "core/error.h"      // For ErrorCode::Error
#include "utils/time.h"      // For time utilities

#include <string>
#include <string_view>
#include <vector>
#include <map>
#include <filesystem>
#include <chrono>
#include <expected>
#include <utility>
#include <algorithm>
#include <cctype>
#include <optional>

// Forward declarations to break include cycles
enum class ExportFormat;
enum class StatisticType;
namespace filter { enum class SortBy : uint8_t; }
namespace filter { enum class SortOrder : uint8_t; }


namespace Utils {

// ANSI Color Codes
namespace AnsiColor {
    inline constexpr std::string_view RESET = "\033[0m";
    inline constexpr std::string_view RED = "\033[31m";
    inline constexpr std::string_view GREEN = "\033[32m";
    inline constexpr std::string_view YELLOW = "\033[33m";
    inline constexpr std::string_view CYAN = "\033[36m";
} // namespace AnsiColor

// Constant for stdin file path representation
inline constexpr std::string_view STDIN_FILE_PATH = "-"; // Made inline constexpr

// --- General Utilities ---
// --- Time Utilities ---
// Provided by utils/time.h

std::expected<size_t, ErrorCode::Error> parseHumanReadableSize(std::string_view sizeStr);

size_t generateLogEntryId(const std::string& sourceFile, size_t lineNumber, std::string_view line);


// --- Enum to string and string to enum conversions ---
std::string logEntryFieldToString(LogEntryField field);
LogEntryField stringToLogEntryField(const std::string& fieldStr);

// LogLevel functions are declared in core/log/types.h inside namespace Utils

std::string exportFormatToString(ExportFormat format);
std::optional<ExportFormat> stringToExportFormat(const std::string& formatStr);

std::string statisticTypeToString(StatisticType type);
std::optional<StatisticType> stringToStatisticType(const std::string& typeStr);

std::string sortByToString(filter::SortBy sort);
std::optional<filter::SortBy> stringToSortBy(const std::string& sortStr);

std::string sortOrderToString(filter::SortOrder order);

} // namespace Utils

#endif // UTILS_H
