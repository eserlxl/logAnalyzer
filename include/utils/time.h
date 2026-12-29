// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef UTILS_TIME_H
#define UTILS_TIME_H

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <expected>
#include <ctime> // For std::tm

#include "core/error.h" // For ErrorCode::Error

namespace Utils {

namespace detail {
ErrorCode::Result<std::chrono::system_clock::time_point>
checkedEpochTime(long long wholeSeconds, std::string_view input, std::chrono::nanoseconds fraction = {});
bool sameDate(const std::tm& original, const std::tm& normalized);
bool readFormattedTime(const std::string& text, const std::string& format, std::tm& tm);
bool endsWithLiteralZ(std::string_view format);
size_t findTimeSpecifier(std::string_view format, std::string_view specifiers);
std::optional<std::chrono::sys_seconds>
resolveYearlessTime(std::tm tm, std::chrono::system_clock::time_point now,
                    std::optional<std::chrono::minutes> offset = std::nullopt, bool dateOnly = false);
std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
localMidnightOffsetDays(std::chrono::system_clock::time_point now, int dayOffset);
} // namespace detail

// Helper to validate if a date is valid (not normalized by mktime)
bool isTmValid(const std::tm& tm_orig, std::tm& tm_new);

// Portable timegm implementation
time_t portable_timegm(struct tm *tm);

// Thread-Safe UTC Time Handling
/**
 * @brief Formats a time_point to a UTC string. Thread-safe.
 *
 * @param tp The time_point to format.
 * @param format_str The desired output format string (e.g., "%Y-%m-%d %H:%M:%S UTC").
 * @return The formatted UTC string.
 */
std::string format_utc(const std::chrono::system_clock::time_point& tp, const std::string& format_str = "%Y-%m-%d %H:%M:%S UTC");

/**
 * @brief Parses a UTC time string into a time_point. Thread-safe.
 *
 * @param time_str The UTC time string to parse.
 * @param format_str The format of the input time string (e.g., "%Y-%m-%d %H:%M:%S UTC").
 *         Fields it leaves out are taken from 1970-01-01 00:00:00.
 * @return The parsed time_point.
 * @throws std::runtime_error for missing fields or literals, extra non-whitespace
 *         text, invalid dates or timestamps outside the system clock's range.
 */
std::chrono::system_clock::time_point parse_utc(const std::string& time_str, const std::string& format_str = "%Y-%m-%d %H:%M:%S UTC");

// Enhanced Parsing and Formatting
std::string format_iso8601(const std::chrono::system_clock::time_point& tp);


std::string formatTimestamp(std::chrono::system_clock::time_point tp, std::string_view format = "%Y-%m-%d %H:%M:%S");

std::expected<std::chrono::microseconds, ErrorCode::Error> parseDuration(const std::string& durationStr, bool allowExtendedUnits = false);

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
checkedShiftTime(std::chrono::system_clock::time_point base,
                 std::chrono::microseconds delta,
                 bool subtract = false);

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseRelativeTime(const std::string& timeStr);

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseAbsoluteTime(const std::string& timeStr);

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseISO8601(const std::string& timeStr);

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error> parseTime(const std::string& timeStr);

std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
parseTimeWithFormats(const std::string& timeStr, const std::vector<std::string>& formats);

// Tries the formats of a field mapping and then those of parseTime.
std::expected<std::chrono::system_clock::time_point, ErrorCode::Error>
parseMappedTime(const std::string& timeStr, const std::vector<std::string>& formats);

} // namespace Utils

#endif // UTILS_TIME_H
