// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "export/core.h"
#include "config/common_types.h"
#include "utils/dedup.h"
#include "utils/string.h"
#include "../utils/log_json.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <vector>
#include <map>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

// The serializer doubles its initial 512 spaces only once before the first write.
constexpr int maxJsonIndent = 1024;

std::string dumpLogJson(const json& value, int indent) {
    return value.dump(std::min(indent, maxJsonIndent), ' ', false, json::error_handler_t::replace);
}

// JSON conversion for ExportFieldMapping
void to_json(nlohmann::json& j, const ExportFieldMapping& efm) {
    j["customHeader"] = efm.customHeader;
    std::visit([&](auto&& arg) {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, LogEntryField>) {
            j["field"] = Utils::logEntryFieldToString(arg);
        } else if constexpr (std::is_same_v<T, std::string>) {
            if (!efm.prefixedName.empty()) {
                j["field"] = efm.prefixedName;
                return;
            }
            const bool needsPrefix = arg.starts_with("custom.") ||
                                     Utils::stringToLogEntryField(arg) != LogEntryField::UNKNOWN;
            j["field"] = needsPrefix ? "custom." + arg : arg;
            if (needsPrefix && efm.customHeader.empty()) {
                j["customHeader"] = arg; // Else the prefix would become part of the output name.
            }
        }
    }, efm.field);
    if (efm.datetimeFormat) {
        j["datetimeFormat"] = *efm.datetimeFormat;
    }
}

void from_json(const nlohmann::json& j, ExportFieldMapping& efm) {
    if (!j.is_object()) {
        throw ExportException("ExportFieldMapping must be a JSON object.");
    }
    if (j.contains("field") && j.at("field").is_string()) {
        auto mapping = ExportFieldMapping::fromName(Utils::trim(j.at("field").get<std::string>()));
        if (!mapping) {
            throw ExportException("ExportFieldMapping 'field': " + mapping.error().message);
        }
        efm = std::move(*mapping);
    } else {
        throw ExportException("ExportFieldMapping is missing or has invalid 'field'.");
    }

    if (const auto it = j.find("customHeader"); it != j.end() && !it->is_null()) {
        if (it->is_string()) {
            if (!it->get_ref<const std::string&>().empty()) {
                efm.customHeader = it->get<std::string>();
            }
        } else {
            throw ExportException("ExportFieldMapping has invalid 'customHeader' type; expected string or null.");
        }
    }

    if (j.contains("datetimeFormat")) {
        if (j.at("datetimeFormat").is_null()) {
            efm.datetimeFormat.reset();
        } else if (j.at("datetimeFormat").is_string()) {
            const std::string trimmedFormat = Utils::trim(j.at("datetimeFormat").get<std::string>());
            if (trimmedFormat.empty()) {
                throw ExportException("ExportFieldMapping 'datetimeFormat' cannot be empty.");
            }
            efm.datetimeFormat = trimmedFormat;
        } else {
            throw ExportException("ExportFieldMapping has invalid 'datetimeFormat' type; expected string or null.");
        }
    }

    if (efm.datetimeFormat && std::holds_alternative<LogEntryField>(efm.field)) {
        if (std::get<LogEntryField>(efm.field) != LogEntryField::TIMESTAMP) {
            throw ExportException("ExportFieldMapping 'datetimeFormat' is only valid for TIMESTAMP field.");
        }
    }
    if (efm.datetimeFormat && std::holds_alternative<std::string>(efm.field)) {
        throw ExportException("ExportFieldMapping 'datetimeFormat' is not supported for custom fields.");
    }
}

// Build the per-entry JSON object shared by the JSON and NDJSON exporters.
// Expects resolvedFields to be pre-resolved via resolveExportFieldMappings.
json Exporter::buildEntryJson(const LogEntry& entry, const std::vector<ExportFieldMapping>& resolvedFields) {
    json entryJson = json::object();
    for (const auto& fieldMapping : resolvedFields) {
        const auto key = outputName(fieldMapping);
        json value_json;

        std::visit([&](auto&& arg) {
            using T = std::decay_t<decltype(arg)>;
            if constexpr (std::is_same_v<T, std::string>) {
                const auto it = Utils::findCustomField(entry, fieldMapping.prefixedName, arg);
                if (it != entry.customFields.end()) {
                    value_json = it->second;
                } else {
                    value_json = nullptr;
                }
            } else if constexpr (std::is_same_v<T, LogEntryField>) {
                switch (arg) {
                    case LogEntryField::ID:
                        value_json = entry.id ? json(*entry.id) : nullptr;
                        break;
                    case LogEntryField::TIMESTAMP: {
                        if (entry.timestamp) {
                            if (fieldMapping.datetimeFormat) {
                                value_json = Utils::formatTimestamp(*entry.timestamp, *fieldMapping.datetimeFormat);
                            } else {
                                value_json = Utils::formatTimestamp(*entry.timestamp);
                            }
                        } else {
                            value_json = nullptr;
                        }
                        break;
                    }
                    case LogEntryField::LEVEL:
                        value_json = Utils::logLevelToString(entry.level);
                        break;
                    case LogEntryField::MESSAGE:
                        value_json = entry.message;
                        break;
                    case LogEntryField::SOURCE_FILE:
                        value_json = entry.sourceFile;
                        break;
                    case LogEntryField::LINE_NUMBER:
                        value_json = entry.sourceLineNumber ? json(*entry.sourceLineNumber) : nullptr;
                        break;
                    case LogEntryField::THREAD_ID:
                        value_json = entry.threadId ? json(*entry.threadId) : nullptr;
                        break;
                    case LogEntryField::MODULE:
                        value_json = entry.module ? json(*entry.module) : nullptr;
                        break;
                    case LogEntryField::HOST:
                        value_json = entry.host ? json(*entry.host) : nullptr;
                        break;
                    case LogEntryField::STRUCTURED_FIELD:
                        if (entry.structuredData.has_value()) {
                            value_json = Utils::parseLogJson(*entry.structuredData);
                            if (value_json.is_discarded()) {
                                value_json = *entry.structuredData;
                            }
                        } else {
                            value_json = nullptr;
                        }
                        break;
                    case LogEntryField::UNKNOWN:
                    default:
                        value_json = nullptr;
                        break;
                }
            }
        }, fieldMapping.field);

        if (!key.empty()) {
            bool isStandardField = std::holds_alternative<LogEntryField>(fieldMapping.field);
            if (isStandardField || !value_json.is_null()) {
                entryJson[key] = value_json;
            }
        }
    }
    return entryJson;
}

json Exporter::buildDefaultEntryJson(const LogEntry& entry, bool includeExtendedFields) {
    json entryJson = json::object();
    entryJson["ID"] = entry.id ? json(*entry.id) : nullptr;
    entryJson["TIMESTAMP"] = entry.timestamp ? json(Utils::formatTimestamp(*entry.timestamp)) : nullptr;
    entryJson["LEVEL"] = Utils::logLevelToString(entry.level);
    entryJson["MESSAGE"] = entry.message;
    if (includeExtendedFields) {
        entryJson["SOURCE_FILE"] = entry.sourceFile;
        entryJson["LINE_NUMBER"] = entry.sourceLineNumber ? json(*entry.sourceLineNumber) : nullptr;
        entryJson["THREAD_ID"] = entry.threadId ? json(*entry.threadId) : nullptr;
        entryJson["MODULE"] = entry.module ? json(*entry.module) : nullptr;
        entryJson["HOST"] = entry.host ? json(*entry.host) : nullptr;
    }
    for (const auto& [key, value] : entry.customFields) {
        if (!isDefaultStandardFieldName(key, includeExtendedFields)) {
            entryJson[key] = value;
        } else {
            entryJson[disambiguateCustomKey(entry.customFields, key)] = value;
        }
    }
    return entryJson;
}

void Exporter::exportAsJson(
    std::ostream& os,
    const std::vector<LogEntry>& entries,
    const ExportSettings& settings) {
    
    const int indent = std::min(settings.jsonIndent.value_or(-1), maxJsonIndent);
    const bool pretty = indent >= 0;
    const std::string fieldIndent(pretty ? indent : 0, ' ');
    const std::string entryIndent = fieldIndent + fieldIndent;
    const auto resolvedFields = settings.fieldsToExport.empty()
        ? std::vector<ExportFieldMapping>{}
        : resolveExportFieldMappings(settings.fieldsToExport);
    os << (pretty ? "{\n" : "{") << fieldIndent << (pretty ? "\"entries\": [" : "\"entries\":[");

    for (size_t i = 0; i < entries.size(); ++i) {
        if (i != 0) os << ',';
        const auto& entry = entries[i];
        const auto entryJson = resolvedFields.empty()
            ? buildDefaultEntryJson(entry, false)
            : buildEntryJson(entry, resolvedFields);
        const auto serialized = dumpLogJson(entryJson, indent);
        if (pretty) {
            std::string_view lines = serialized;
            auto end = lines.find('\n');
            while (end != std::string_view::npos) {
                os << '\n' << entryIndent << lines.substr(0, end);
                lines.remove_prefix(end + 1);
                end = lines.find('\n');
            }
            os << '\n' << entryIndent << lines;
        } else {
            os << serialized;
        }
    }
    if (pretty && !entries.empty()) os << '\n' << fieldIndent;
    os << ']';
    if (settings.includeSummary.value_or(true)) {
        if (pretty) {
            os << ",\n" << fieldIndent << "\"summary\": {\n" << entryIndent << "\"count\": "
               << std::to_string(entries.size()) << '\n' << fieldIndent << '}';
        } else {
            os << ",\"summary\":{\"count\":" << std::to_string(entries.size()) << '}';
        }
    }
    if (pretty) os << '\n';
    os << "}\n";
}

void Exporter::exportNdjsonEntry(
    std::ostream& os,
    const LogEntry& entry,
    const ExportSettings& settings) {
    if (settings.fieldsToExport.empty()) {
        os << dumpLogJson(buildDefaultEntryJson(entry, true)) << '\n';
    } else {
        os << dumpLogJson(buildEntryJson(entry, resolveExportFieldMappings(settings.fieldsToExport))) << '\n';
    }
}

void Exporter::exportAsNdjson(
    std::ostream& os,
    const std::vector<LogEntry>& entries,
    const ExportSettings& settings) {
    if (settings.fieldsToExport.empty()) {
        for (const auto& entry : entries) {
            os << dumpLogJson(buildDefaultEntryJson(entry, true)) << '\n';
        }
        return;
    }
    const auto resolvedFields = resolveExportFieldMappings(settings.fieldsToExport);
    for (const auto& entry : entries) {
        os << dumpLogJson(buildEntryJson(entry, resolvedFields)) << '\n';
    }
}

void to_json(nlohmann::json& j, const ExportSettings& es) {
    j = json::object();
    if (es.outputPath) j["outputPath"] = *es.outputPath;
    if (es.format) j["format"] = Utils::exportFormatToString(*es.format);
    if (es.includeHeader) j["includeHeader"] = *es.includeHeader;
    if (es.separator) j["separator"] = std::string(1, *es.separator);
    if (es.textFormatString) j["textFormatString"] = *es.textFormatString;
    if (es.useAnsiColors) j["useAnsiColors"] = *es.useAnsiColors;
    if (!es.customSortField.empty()) j["sortBy"] = "custom." + es.customSortField;
    else if (es.sortBy) j["sortBy"] = Utils::sortByToString(*es.sortBy);
    if (es.sortOrder) j["sortOrder"] = Utils::sortOrderToString(*es.sortOrder);
    if (es.includeSummary) j["includeSummary"] = *es.includeSummary;
    if (!es.fieldsToExport.empty()) j["fieldsToExport"] = es.fieldsToExport;
    if (es.jsonIndent && *es.jsonIndent >= 0) {
        j["jsonIndent"] = std::min(*es.jsonIndent, maxJsonIndent);
    }
}

void from_json(const nlohmann::json& j, ExportSettings& es) {
    if (!j.is_object()) {
        throw ExportException("ExportSettings must be a JSON object.");
    }
    es = ExportSettings(); 
    if (j.contains("outputPath")) {
        if (j.at("outputPath").is_null()) {
            es.outputPath.reset();
        } else if (j.at("outputPath").is_string()) {
            const auto& path = j.at("outputPath").get_ref<const std::string&>();
            if (path.empty()) {
                throw ExportException("'outputPath' cannot be empty. Use null for standard output.");
            }
            if (path.contains('\0')) {
                throw ExportException("'outputPath' cannot contain a NUL byte.");
            }
            es.outputPath = path;
        } else {
            throw ExportException("'outputPath' must be a string or null.");
        }
    }
    if (j.contains("fieldsToExport")) {
        if (j.at("fieldsToExport").is_null()) {
            es.fieldsToExport.clear();
        } else if (j.at("fieldsToExport").is_array()) {
            es.fieldsToExport = j.at("fieldsToExport").get<std::vector<ExportFieldMapping>>();
        } else {
            throw ExportException("'fieldsToExport' must be an array or null.");
        }
    }
    if (j.contains("format")) {
        if (j.at("format").is_null()) {
            es.format.reset();
        } else if (j.at("format").is_string()) {
            auto formatOpt = Utils::stringToExportFormat(Utils::trim(j.at("format").get<std::string>()));
            if (formatOpt) es.format = *formatOpt;
            else throw ExportException("Invalid format string provided.");
        } else {
            throw ExportException("'format' must be a string or null.");
        }
    }
    if (j.contains("includeHeader")) {
        if (j.at("includeHeader").is_null()) {
            es.includeHeader.reset();
        } else if (j.at("includeHeader").is_boolean()) {
            es.includeHeader = j.at("includeHeader").get<bool>();
        } else {
            throw ExportException("'includeHeader' must be a boolean or null.");
        }
    }
    if (const auto it = j.find("jsonIndent"); it != j.end() && !it->is_null()) {
        if (!it->is_number_integer() ||
            (!it->is_number_unsigned() && it->get<std::int64_t>() < 0) ||
            it->get<std::uint64_t>() > maxJsonIndent) {
            throw ExportException("'jsonIndent' must be an integer from 0 to " + std::to_string(maxJsonIndent) + " or null.");
        }
        es.jsonIndent = it->get<int>();
    }
    if (const auto it = j.find("separator"); it != j.end() && !it->is_null()) {
        const auto* value = it->get_ptr<const std::string*>();
        if (!value || value->size() != 1) {
            throw ExportException("'separator' must be a single-character string or null.");
        }
        const char sep = value->front();
        if (sep == '"' || sep == '\r' || sep == '\n' || sep == '\0') {
            throw ExportException("'separator' cannot be a double quote, CR, LF or NUL.");
        }
        es.separator = sep;
    }
    if (j.contains("textFormatString")) {
        if (j.at("textFormatString").is_null()) {
            es.textFormatString.reset();
        } else if (j.at("textFormatString").is_string()) {
            es.textFormatString = j.at("textFormatString").get<std::string>();
        } else {
            throw ExportException("'textFormatString' must be a string or null.");
        }
    }
    if (j.contains("useAnsiColors")) {
        if (j.at("useAnsiColors").is_null()) {
            es.useAnsiColors.reset();
        } else if (j.at("useAnsiColors").is_boolean()) {
            es.useAnsiColors = j.at("useAnsiColors").get<bool>();
        } else {
            throw ExportException("'useAnsiColors' must be a boolean or null.");
        }
    }
    if (const auto it = j.find("sortBy"); it != j.end() && !it->is_null()) {
        if (!it->is_string()) {
            throw ExportException("'sortBy' must be a string or null.");
        }
        const auto& name = it->get_ref<const std::string&>();
        es.customSortField = ExportSettings::customSortKey(name);
        if (es.customSortField.empty()) {
            es.sortBy = Utils::stringToSortBy(Utils::trim(name));
            if (!es.sortBy) throw ExportException("Invalid 'sortBy' value. Use a standard field or custom.KEY.");
        }
    }
    if (const auto it = j.find("sortOrder"); it != j.end() && !it->is_null()) {
        if (!it->is_string()) {
            throw ExportException("'sortOrder' must be a string or null.");
        }
        const auto order = Config::SortOrderMap.find(Utils::trim(it->get<std::string>()));
        if (order == Config::SortOrderMap.end()) {
            throw ExportException("Invalid 'sortOrder' value.");
        }
        es.sortOrder = order->second;
    }
    if (const auto it = j.find("includeSummary"); it != j.end() && !it->is_null()) {
        if (!it->is_boolean()) {
            throw ExportException("'includeSummary' must be a boolean or null.");
        }
        es.includeSummary = it->get<bool>();
    }
}
