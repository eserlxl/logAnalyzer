// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "export/core.h"
#include "config/common_types.h"
#include "utils/dedup.h"
#include "utils/string.h"
#include "../utils/log_json.h"
#include <algorithm>
#include <cstdint>
#include <format>
#include <iostream>
#include <vector>
#include <map>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

// The serializer doubles its initial 512 spaces only once before the first write.
constexpr int maxJsonIndent = 1024;

std::string dumpLogJson(const json& value, int indent, LogControls logControls) {
    auto text = value.dump(std::min(indent, maxJsonIndent), ' ', false, json::error_handler_t::replace);
    if (logControls == LogControls::Keep) return text;

    // The dump is valid UTF-8. DEL and C1 controls can only occur inside JSON strings.
    std::string escaped;
    size_t start = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = text[i];
        if (c != 0x7f && c != 0xc2) continue;
        const unsigned char code = c == 0xc2 ? text[i + 1] : c;
        if (code > 0x9f) continue;
        escaped.append(text, start, i - start);
        escaped += std::format("\\u{:04x}", code);
        if (c == 0xc2) ++i;
        start = i + 1;
    }
    if (start == 0) return text;
    escaped.append(text, start);
    return escaped;
}

// JSON conversion for ExportFieldMapping
void to_json(nlohmann::json& j, const ExportFieldMapping& efm) {
    j = json::object();
    j["customHeader"] = efm.customHeader;
    std::visit([&](auto&& arg) {
        using T = std::decay_t<decltype(arg)>;
        if constexpr (std::is_same_v<T, LogEntryField>) {
            j["field"] = Utils::logEntryFieldToString(arg);
        } else if constexpr (std::is_same_v<T, std::string>) {
            if (const auto& name = efm.matchingPrefixedName(); !name.empty()) {
                j["field"] = name;
                return;
            }
            const auto named = ExportFieldMapping::fromName(arg);
            const bool needsPrefix = arg.starts_with("custom.") || (named && std::holds_alternative<LogEntryField>(named->field));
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

namespace {

std::expected<void, std::string> validateDatetimeFormat(const ExportFieldMapping& mapping) {
    if (!mapping.datetimeFormat) return {};
    if (Utils::trim(*mapping.datetimeFormat).empty()) {
        return std::unexpected("ExportFieldMapping 'datetimeFormat' cannot be empty.");
    }
    const auto* field = std::get_if<LogEntryField>(&mapping.field);
    if (!field) return std::unexpected("ExportFieldMapping 'datetimeFormat' is not supported for custom fields.");
    if (*field != LogEntryField::TIMESTAMP) {
        return std::unexpected("ExportFieldMapping 'datetimeFormat' is only valid for TIMESTAMP field.");
    }
    return {};
}

} // namespace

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

    if (const auto it = j.find("datetimeFormat"); it != j.end() && !it->is_null()) {
        if (!it->is_string()) {
            throw ExportException("ExportFieldMapping has invalid 'datetimeFormat' type; expected string or null.");
        }
        efm.datetimeFormat = Utils::trim(it->get<std::string>());
        if (auto result = validateDatetimeFormat(efm); !result) throw ExportException(result.error());
    }
}

// Build the per-entry JSON object shared by the JSON and NDJSON exporters.
// Expects resolvedFields to be pre-resolved via resolveExportFieldMappings.
json Exporter::buildEntryJson(const LogEntry& entry, const std::vector<ExportFieldMapping>& resolvedFields) {
    json entryJson = json::object();
    for (const auto& fieldMapping : resolvedFields) {
        const auto& key = fieldMapping.customHeader;
        if (key.empty()) continue;
        if (const auto* name = std::get_if<std::string>(&fieldMapping.field)) {
            const auto it = Utils::findCustomField(entry, fieldMapping.matchingPrefixedName(), *name);
            if (it != entry.customFields.end()) entryJson[key] = it->second;
            else entryJson.erase(key);
            continue;
        }
        json& value = entryJson[key] = nullptr;
        const auto set = [&](const auto& optional) {
            if (optional) value = *optional;
        };
        switch (std::get<LogEntryField>(fieldMapping.field)) {
            case LogEntryField::ID: set(entry.id); break;
            case LogEntryField::TIMESTAMP:
                if (entry.timestamp) value = fieldValue(entry, fieldMapping);
                break;
            case LogEntryField::LEVEL: value = Utils::logLevelToString(entry.level); break;
            case LogEntryField::MESSAGE: value = entry.message; break;
            case LogEntryField::SOURCE_FILE: value = entry.sourceFile; break;
            case LogEntryField::LINE_NUMBER: set(entry.sourceLineNumber); break;
            case LogEntryField::THREAD_ID: set(entry.threadId); break;
            case LogEntryField::MODULE: set(entry.module); break;
            case LogEntryField::HOST: set(entry.host); break;
            case LogEntryField::STRUCTURED_FIELD:
                if (!entry.structuredData) break;
                value = Utils::parseLogJson(*entry.structuredData);
                if (value.is_discarded()) value = *entry.structuredData;
                break;
            case LogEntryField::RAW: set(entry.raw); break;
            default: break;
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
    JsonDocument document(os, settings);
    for (const auto& entry : entries) document.write(entry);
    document.end();
}

Exporter::JsonDocument::JsonDocument(std::ostream& os, const ExportSettings& settings)
    : os_(os), indent_(std::min(settings.jsonIndent.value_or(-1), maxJsonIndent)), fieldIndent_(std::max(indent_, 0), ' '),
      entryIndent_(fieldIndent_ + fieldIndent_), includeSummary_(settings.includeSummary.value_or(true)),
      logControls_(settings.logControls), fields_(resolveExportFieldMappings(settings.fieldsToExport)) {
    const bool pretty = indent_ >= 0;
    os_ << (pretty ? "{\n" : "{") << fieldIndent_ << (pretty ? "\"entries\": [" : "\"entries\":[");
}

void Exporter::JsonDocument::write(const LogEntry& entry) {
    if (count_++ != 0) os_ << ',';
    const auto entryJson = fields_.empty() ? buildDefaultEntryJson(entry, false) : buildEntryJson(entry, fields_);
    const auto serialized = dumpLogJson(entryJson, indent_, logControls_);
    if (indent_ < 0) {
        os_ << serialized;
        return;
    }
    std::string_view lines = serialized;
    auto end = lines.find('\n');
    while (end != std::string_view::npos) {
        os_ << '\n' << entryIndent_ << lines.substr(0, end);
        lines.remove_prefix(end + 1);
        end = lines.find('\n');
    }
    os_ << '\n' << entryIndent_ << lines;
}

void Exporter::JsonDocument::end() {
    const bool pretty = indent_ >= 0;
    if (pretty && count_ != 0) os_ << '\n' << fieldIndent_;
    os_ << ']';
    if (includeSummary_) {
        if (pretty) {
            os_ << ",\n" << fieldIndent_ << "\"summary\": {\n" << entryIndent_ << "\"count\": "
                << std::to_string(count_) << '\n' << fieldIndent_ << '}';
        } else {
            os_ << ",\"summary\":{\"count\":" << std::to_string(count_) << '}';
        }
    }
    if (pretty) os_ << '\n';
    os_ << "}\n";
}

Exporter::NdjsonWriter::NdjsonWriter(std::ostream& os, const ExportSettings& settings)
    : os_(os), logControls_(settings.logControls), fields_(resolveExportFieldMappings(settings.fieldsToExport)) {}

void Exporter::NdjsonWriter::write(const LogEntry& entry) const {
    const auto entryJson = fields_.empty() ? buildDefaultEntryJson(entry, true) : buildEntryJson(entry, fields_);
    os_ << dumpLogJson(entryJson, -1, logControls_) << '\n';
}

void Exporter::exportAsNdjson(
    std::ostream& os,
    const std::vector<LogEntry>& entries,
    const ExportSettings& settings) {
    NdjsonWriter writer(os, settings);
    for (const auto& entry : entries) writer.write(entry);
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

namespace LogAnalyzerInternal {

std::vector<std::string> validateExportSettings(const ExportSettings& es) {
    std::vector<std::string> errors;
    if (es.outputPath) {
        if (es.outputPath->empty()) errors.emplace_back("'outputPath' cannot be empty. Use null for standard output.");
        if (es.outputPath->contains('\0')) errors.emplace_back("'outputPath' cannot contain a NUL byte.");
    }
    for (const auto& mapping : es.fieldsToExport) {
        if (auto result = validateDatetimeFormat(mapping); !result) errors.push_back(std::move(result.error()));
    }
    if (es.format == ExportFormat::UNKNOWN) errors.emplace_back("Invalid format string provided.");
    if (es.separator == '"' || es.separator == '\r' || es.separator == '\n' || es.separator == '\0') {
        errors.emplace_back("'separator' cannot be a double quote, CR, LF or NUL.");
    }
    return errors;
}

} // namespace LogAnalyzerInternal

void from_json(const nlohmann::json& j, ExportSettings& es) {
    if (!j.is_object()) {
        throw ExportException("ExportSettings must be a JSON object.");
    }
    es = ExportSettings(); 
    if (const auto it = j.find("outputPath"); it != j.end() && !it->is_null()) {
        const auto* path = it->get_ptr<const std::string*>();
        if (!path) throw ExportException("'outputPath' must be a string or null.");
        es.outputPath = *path;
    }
    if (const auto it = j.find("fieldsToExport"); it != j.end() && !it->is_null()) {
        if (!it->is_array()) throw ExportException("'fieldsToExport' must be an array or null.");
        es.fieldsToExport = it->get<std::vector<ExportFieldMapping>>();
    }
    if (const auto it = j.find("format"); it != j.end() && !it->is_null()) {
        if (!it->is_string()) throw ExportException("'format' must be a string or null.");
        es.format = Utils::stringToExportFormat(Utils::trim(it->get<std::string>())).value_or(ExportFormat::UNKNOWN);
    }
    if (const auto it = j.find("includeHeader"); it != j.end() && !it->is_null()) {
        if (!it->is_boolean()) throw ExportException("'includeHeader' must be a boolean or null.");
        es.includeHeader = it->get<bool>();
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
        es.separator = value->front();
    }
    if (const auto it = j.find("textFormatString"); it != j.end() && !it->is_null()) {
        if (!it->is_string()) throw ExportException("'textFormatString' must be a string or null.");
        es.textFormatString = it->get<std::string>();
    }
    if (const auto it = j.find("useAnsiColors"); it != j.end() && !it->is_null()) {
        if (!it->is_boolean()) throw ExportException("'useAnsiColors' must be a boolean or null.");
        es.useAnsiColors = it->get<bool>();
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
        const auto order = Config::sortOrderMap().find(Utils::trim(it->get<std::string>()));
        if (order == Config::sortOrderMap().end()) {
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
    if (auto errors = LogAnalyzerInternal::validateExportSettings(es); !errors.empty()) {
        throw ExportException(errors.front());
    }
}
