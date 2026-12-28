// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "config/utils.h"
#include "core/log/parser_utils.h"
#include "utils/core.h"
#include <algorithm>
#include <charconv>
#include <regex>
#include <string>
#include <format>

namespace ConfigUtils {
    namespace {
        std::string_view trimView(std::string_view s) {
            const auto first = s.find_first_not_of(" \t");
            if (first == std::string_view::npos) {
                return {};
            }
            const auto last = s.find_last_not_of(" \t");
            return s.substr(first, last - first + 1);
        }
    } // namespace

    ErrorCode::Result<FieldMapping> parseFieldMappingString(std::string_view fieldMapStr) {
        // Expected format: "1=timestamp:%Y-%m-%d %H:%M:%S" or "2=level" or "3=customField"
        fieldMapStr = trimView(fieldMapStr);
        
        size_t eqPos = fieldMapStr.find('=');
        if (eqPos == std::string_view::npos) {
             return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, std::format("Invalid field map format. Expected 'INDEX=FIELD[:FORMAT]', got: {}", fieldMapStr)));
        }

        static const std::regex nextMapping(R"(,\s*\d+\s*=)");
        if (std::regex_search(fieldMapStr.begin(), fieldMapStr.end(), nextMapping)) {
             return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, std::format("Invalid field map '{}'. Repeat --field-map for each group.", fieldMapStr)));
        }

        size_t groupIndex = 0;
        const auto groupIndexStr = trimView(fieldMapStr.substr(0, eqPos));
        auto result = std::from_chars(groupIndexStr.data(), groupIndexStr.data() + groupIndexStr.size(), groupIndex);
        if (result.ec != std::errc() || result.ptr != groupIndexStr.data() + groupIndexStr.size()) {
             return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, std::format("Invalid group index in field map: {}", fieldMapStr)));
        }
        if (groupIndex == 0) {
             return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, std::format("Invalid group index 0 in field map (capture groups start at 1): {}", fieldMapStr)));
        }

        std::string_view remainder = trimView(fieldMapStr.substr(eqPos + 1));
        size_t colonPos = remainder.find(':');
        
        std::string_view fieldNameView = (colonPos == std::string_view::npos) ? remainder : trimView(remainder.substr(0, colonPos));
        
        if (fieldNameView.empty()) {
             return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, std::format("Invalid field map format. Field name cannot be empty: {}", fieldMapStr)));
        }

        std::string fieldName(fieldNameView);
        std::string format;
        if (colonPos != std::string_view::npos) {
            format = std::string(trimView(remainder.substr(colonPos + 1)));
        }

        LogEntryField field = Utils::stringToLogEntryField(fieldName);
        
        if (field != LogEntryField::UNKNOWN) {
            std::vector<std::string> formats;
            if (colonPos != std::string_view::npos &&
                (field == LogEntryField::STRUCTURED_FIELD || !Utils::isBlank(format))) {
                formats.push_back(std::move(format));
            }
            return FieldMapping(field, std::make_optional(groupIndex), formats);
        }             // Custom field
            std::vector<std::string> formats;
            if (!Utils::isBlank(format)) formats.push_back(std::move(format));
            return FieldMapping(std::move(fieldName), std::make_optional(groupIndex), std::move(formats));
       
    }

    ErrorCode::Result<std::vector<FieldMapping>> parseFieldMappingStrings(const std::vector<std::string>& fieldMapStrings) {
        std::vector<FieldMapping> mappings;
        mappings.reserve(fieldMapStrings.size());
        for (const auto& s : fieldMapStrings) {
            auto res = parseFieldMappingString(s);
            if (!res) {
                return std::unexpected(res.error());
            }
            if (const auto* field = std::get_if<LogEntryField>(&res->field); field && *field == LogEntryField::TIMESTAMP) {
                // Several formats for one captured time belong together. The one given last is tried first.
                const auto same = std::ranges::find_if(mappings, [&](const FieldMapping& mapping) {
                    return mapping.groupIndex == res->groupIndex && mapping.field == res->field;
                });
                if (same != mappings.end()) {
                    res->formats.insert(res->formats.end(), same->formats.begin(), same->formats.end());
                    mappings.erase(same);
                }
            }
            mappings.push_back(std::move(*res));
        }
        return mappings;
    }

} // namespace ConfigUtils
