// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include <algorithm>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector> // Required for std::vector in validateTimestamp
#include "core/error.h"
#include "utils/time.h" // For Utils::parseTimeWithFormats

namespace filter {
namespace FilterJsonUtils {

    /**
     * @brief Creates an error with a properly formatted JSON path.
     */
    inline ErrorCode::Error makeError(Code c, const std::string& msg, const std::string& currentPath, const std::string& fieldName) {
        std::string path = currentPath;
        if (path.empty()) {
            path = "/" + fieldName;
        } else if (path == "/") {
            path = "/" + fieldName;
        } else if (!fieldName.empty()) {
            path += "/" + fieldName;
        }
        return ErrorCode::Error(c, msg, path);
    }

    // A misspelt key would change the result without a word.
    inline ErrorCode::Result<void> refuseUnknownKeys(const nlohmann::json& j, std::initializer_list<std::string_view> known,
                                                     const std::string& type, const std::string& currentPath) {
        for (const auto& item : j.items()) {
            if (std::ranges::find(known, item.key()) == known.end()) {
                return std::unexpected(makeError(Code::InvalidArgument, "Unknown key '" + item.key() + "' in " + type + ".",
                                                 currentPath, item.key()));
            }
        }
        return {};
    }

    /**
     * @brief Gets a required value from JSON or returns an error.
     */
    template <typename T>
    inline ErrorCode::Result<T> getRequired(const nlohmann::json& j, const std::string& key, const std::string& currentPath) {
        if (!j.contains(key)) {
            return std::unexpected(makeError(Code::InvalidArgument, "Missing required key: '" + key + "'", currentPath, key));
        }
        try {
            return j.at(key).get<T>();
        } catch (...) {
            return std::unexpected(makeError(Code::InvalidArgument, "Invalid type for key: '" + key + "'", currentPath, key));
        }
    }

    /**
     * @brief Gets an optional value from JSON, returning an error if present with the wrong type.
     */
    template <typename T>
    inline ErrorCode::Result<std::optional<T>> getOptional(const nlohmann::json& j, const std::string& key, const std::string& currentPath = "/") {
        if (!j.contains(key) || j.at(key).is_null()) {
            return std::optional<T>{std::nullopt};
        }
        try {
            return std::optional<T>{j.at(key).get<T>()};
        } catch (...) {
            return std::unexpected(makeError(Code::InvalidArgument, "Invalid type for key: '" + key + "'", currentPath, key));
        }
    }

    /**
     * @brief Validates a datetime string against a set of formats.
     * @param datetimeStr The string to validate.
     * @param formats A vector of format strings to try.
     * @param currentPath The JSON path for error reporting.
     * @param fieldName The field name for error reporting.
     * @return ErrorCode::Result<void> indicating success or failure.
     */
    inline ErrorCode::Result<void> validateTimestamp(const std::string& datetimeStr, const std::vector<std::string>& formats, const std::string& currentPath, const std::string& fieldName) {
        if (formats.empty()) {
            return std::unexpected(makeError(Code::InvalidArgument, "No datetime formats provided for validation.", currentPath, fieldName));
        }
        
        auto parseResult = Utils::parseTimeWithFormats(datetimeStr, formats);
        if (!parseResult) {
            return std::unexpected(makeError(Code::InvalidArgument, "Failed to parse datetime value: " + parseResult.error().message, currentPath, fieldName));
        }
        return {}; // Success
    }

} // namespace FilterJsonUtils
} // namespace filter
