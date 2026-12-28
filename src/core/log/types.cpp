// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "core/log/types.h"
#include "utils/time.h" // For Utils::formatTimestamp
#include "../../utils/log_json.h"

nlohmann::json LogEntry::toJson() const {
    nlohmann::json j;
    const auto jsonOrText = [](const std::string& value) -> nlohmann::json {
        if (value.size() > 1 && ((value.front() == '{' && value.back() == '}') ||
                                 (value.front() == '[' && value.back() == ']'))) {
            auto parsed = Utils::parseLogJson(value);
            if (!parsed.is_discarded()) return parsed;
        }
        return value;
    };

    if (id) j["id"] = *id;
    j["sourceFile"] = sourceFile;
    if (sourceLineNumber) j["sourceLineNumber"] = *sourceLineNumber;
    if (timestamp) j["timestamp"] = Utils::formatTimestamp(*timestamp);
    j["level"] = Utils::logLevelToString(level);
    j["message"] = message;
    if (threadId) j["threadId"] = *threadId;
    if (module) j["module"] = *module;
    if (host) j["host"] = *host;

    if (!customFields.empty()) {
        nlohmann::json custom_json;
        for (const auto& [key, value] : customFields) {
            custom_json[key] = jsonOrText(value);
        }
        j["customFields"] = custom_json;
    }

    if (structuredData) {
        j["structuredData"] = jsonOrText(*structuredData);
    }

    if (!parsingErrors.empty()) {
        nlohmann::json errors_json = nlohmann::json::array();
        for (const auto& err : parsingErrors) {
            errors_json.push_back({
                {"code", ErrorCode::toString(err.code)},
                {"message", err.message}
            });
        }
        j["parsingErrors"] = errors_json;
    }

    return j;
}
