// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include <algorithm>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include "core/error.h"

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
            return std::unexpected(makeError(Code::InvalidArgument, "Invalid type for key: '" + key + "'. Expected " +
                                                                    nlohmann::json(T{}).type_name() + ".", currentPath, key));
        }
    }

    /**
     * @brief Gets an optional value from JSON, returning an error if present with the wrong type.
     */
    template <typename T>
    inline ErrorCode::Result<std::optional<T>> getOptional(const nlohmann::json& j, const std::string& key, const std::string& currentPath) {
        if (!j.contains(key) || j.at(key).is_null()) {
            return std::optional<T>{std::nullopt};
        }
        try {
            return std::optional<T>{j.at(key).get<T>()};
        } catch (...) {
            return std::unexpected(makeError(Code::InvalidArgument, "Invalid type for key: '" + key + "'. Expected " +
                                                                    nlohmann::json(T{}).type_name() + ".", currentPath, key));
        }
    }

} // namespace FilterJsonUtils
} // namespace filter
