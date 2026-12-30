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

    ErrorCode::Result<FieldMapping> parseFieldMappingString(std::string_view fieldMapStr, bool jsonInput) {
        // Expected format: "1=timestamp:%Y-%m-%d %H:%M:%S" or "2=level" or "3=customField", for JSON input "log=message"
        fieldMapStr = trimView(fieldMapStr);
        
        size_t eqPos = fieldMapStr.find('=');
        if (eqPos == std::string_view::npos || (jsonInput && eqPos == 0)) {
             return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, std::format("Invalid field map format. Expected '{}=FIELD[:FORMAT]', got: {}",
                                                                                          jsonInput ? "KEY" : "INDEX", fieldMapStr)));
        }

        static const std::regex nextMapping = Utils::compileRegex(R"(,\s*\d+\s*=)");
        if (!jsonInput && std::regex_search(fieldMapStr.begin(), fieldMapStr.end(), nextMapping)) {
             return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, std::format("Invalid field map '{}'. Repeat --field-map for each group.", fieldMapStr)));
        }

        FieldMapping mapping;
        const auto source = trimView(fieldMapStr.substr(0, eqPos));
        if (jsonInput) {
            mapping.key = source;
        } else {
            size_t groupIndex = 0;
            auto result = std::from_chars(source.data(), source.data() + source.size(), groupIndex);
            if (result.ec != std::errc() || result.ptr != source.data() + source.size()) {
                 return std::unexpected(ErrorCode::Error(::Code::InvalidArgument,
                     std::format("Invalid group index in field map: {} (a key needs --input-format json, or a configuration file if not every line is JSON)", fieldMapStr)));
            }
            if (groupIndex == 0) {
                 return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, std::format("Invalid group index 0 in field map (capture groups start at 1): {}", fieldMapStr)));
            }
            mapping.groupIndex = groupIndex;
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

        const LogEntryField field = Utils::stringToLogEntryField(fieldName);
        // The pattern of a structured field can hold a comma and an equals sign too.
        if (jsonInput && (fieldName.contains('=') ||
                          (field != LogEntryField::STRUCTURED_FIELD && format.find('=', format.find(',')) != std::string::npos))) {
             return std::unexpected(ErrorCode::Error(::Code::InvalidArgument, std::format("Invalid field map '{}'. Repeat --field-map for each key.", fieldMapStr)));
        }
        if (!Utils::isBlank(format) || (field == LogEntryField::STRUCTURED_FIELD && colonPos != std::string_view::npos)) {
            mapping.formats.push_back(std::move(format));
        }
        if (field != LogEntryField::UNKNOWN) mapping.field = field;
        else mapping.field = std::move(fieldName);
        return mapping;
    }

    ErrorCode::Result<std::vector<FieldMapping>> parseFieldMappingStrings(const std::vector<std::string>& fieldMapStrings, bool jsonInput) {
        std::vector<FieldMapping> mappings;
        mappings.reserve(fieldMapStrings.size());
        for (const auto& s : fieldMapStrings) {
            auto res = parseFieldMappingString(s, jsonInput);
            if (!res) {
                return std::unexpected(res.error());
            }
            if (const auto* field = std::get_if<LogEntryField>(&res->field); field && *field == LogEntryField::TIMESTAMP) {
                // Several formats for one time belong together. The one given last is tried first.
                const auto same = std::ranges::find_if(mappings, [&](const FieldMapping& mapping) {
                    return mapping.groupIndex == res->groupIndex && mapping.key == res->key && mapping.field == res->field;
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
