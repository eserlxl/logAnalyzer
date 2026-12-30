// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "config/cli_helpers.h"
#include "config/cli.h"
#include "config/utils.h"
#include "core/log/parser_utils.h"
#include <regex>
#include <sstream>

namespace CLIConfigHelpers {

void trimInPlace(std::string& s) {
    s = Utils::trim(s, " \t");
}

std::optional<StatisticConfig> parseStatisticConfig(const std::string& statStr) {
    StatisticConfig config;
    std::string normalized = statStr;
    trimInPlace(normalized);
    const std::string normalizedLower = Utils::toLower(normalized);
    
    struct Shorthand {
        std::string_view prefix;
        StatisticType type;
        const char* param;
        bool isNumber;
        std::chrono::milliseconds unit{0}; // Of a number that is a time
    };
    static constexpr Shorthand shorthands[] = {
        {"top_messages:", StatisticType::TOP_MESSAGES, "top_n", true},
        {"percentile_stats:", StatisticType::PERCENTILE_STATS, "field", false},
        {"moving_average_rate:", StatisticType::MOVING_AVERAGE_RATE, "bucket", true, std::chrono::seconds(1)},
        {"find_gaps:", StatisticType::FIND_GAPS, "threshold_ms", true, std::chrono::milliseconds(1)},
        {"time_bucket_histogram:", StatisticType::TIME_BUCKET_HISTOGRAM, "bucket", true, std::chrono::seconds(1)},
    };
    for (const auto& [prefix, type, param, isNumber, unit] : shorthands) {
        if (!normalizedLower.starts_with(prefix)) continue;
        std::string value = normalized.substr(prefix.size());
        trimInPlace(value);
        if (value.empty()) return std::nullopt;
        if (isNumber && value.find_first_not_of("0123456789") != std::string::npos) { // 1h
            const auto time = Utils::parseDuration(value);
            if (!time || unit.count() == 0 || *time % unit != std::chrono::milliseconds::zero()) return std::nullopt;
            value = std::to_string(*time / unit);
        }
        config.type = type;
        config.params[param] = value;
        return config;
    }

    auto legacyType = Utils::stringToStatisticType(normalized);
    if (legacyType) {
        config.type = *legacyType;
        return config;
    }

    bool typeFound = false;
    std::string token;
    std::istringstream tokenStream(normalized);
    
    while (std::getline(tokenStream, token, ',')) {
        trimInPlace(token);
        if (token.empty()) continue;
        // A word without '=' is the name of the statistic.
        const auto pos = token.find('=');
        std::string key = pos == std::string::npos ? "type" : Utils::toLower(token.substr(0, pos));
        std::string value = token.substr(pos + 1);
        trimInPlace(key);
        trimInPlace(value);
        if (key.empty()) return std::nullopt;
        if (key != "type") {
            config.params[key] = value;
            continue;
        }
        const auto type = Utils::stringToStatisticType(value);
        if (!type || typeFound) return std::nullopt;
        config.type = *type;
        typeFound = true;
    }
    return typeFound ? std::optional<StatisticConfig>(config) : std::nullopt;
}

std::pair<std::string, std::string> parseFieldAlias(const std::string& fieldStr) {
    // A field can itself be named "as", so the keyword needs a name in front of it.
    static const std::regex aliasPattern = Utils::compileRegex(R"(\s+[aA][sS](\s+|$))");
    static const std::regex missingField = Utils::compileRegex(R"(^[aA][sS]\s)");
    std::string field = fieldStr;
    trimInPlace(field);
    std::smatch match;
    if (std::regex_search(field, match, aliasPattern)) {
        std::string alias = match.suffix().str();
        if (alias.empty()) return {"", ""};
        return {match.prefix().str(), std::move(alias)};
    }
    if (std::regex_search(field, missingField)) return {"", ""};
    return {std::move(field), ""};
}

} // namespace CLIConfigHelpers
