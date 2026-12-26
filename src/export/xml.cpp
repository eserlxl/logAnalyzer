// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "export/core.h"
#include "../utils/log_json.h"
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

// Helper namespace for XML utilities
namespace {
    constexpr const char* kReplacementCharUtf8 = "\xEF\xBF\xBD";

    bool isValidXml10CodePoint(uint32_t cp) noexcept {
        return cp == 0x09 || cp == 0x0A || cp == 0x0D ||
               (cp >= 0x20 && cp <= 0xD7FF) ||
               (cp >= 0xE000 && cp <= 0xFFFD) ||
               (cp >= 0x10000 && cp <= 0x10FFFF);
    }

    bool isUtf8Continuation(unsigned char b) noexcept {
        return (b & 0xC0) == 0x80;
    }

    std::string xmlEscape(const std::string& data) {
        std::string buffer;
        buffer.reserve(data.size());
        const size_t n = data.size();

        for (size_t i = 0; i < n; ++i) {
            const auto b0 = static_cast<unsigned char>(data[i]);

            if (b0 < 0x80) {
                switch (b0) {
                    case '&':  buffer.append("&amp;");  break;
                    case '"':  buffer.append("&quot;"); break;
                    case '\'': buffer.append("&apos;"); break;
                    case '<':  buffer.append("&lt;");   break;
                    case '>':  buffer.append("&gt;");   break;
                    case '\r': buffer.append("&#13;");  break; // A reader would turn a plain one into a line feed.
                    default:
                        if (isValidXml10CodePoint(b0)) {
                            buffer.push_back(static_cast<char>(b0));
                        } else {
                            buffer.append(kReplacementCharUtf8);
                        }
                        break;
                }
                continue;
            }

            // Decode multi-byte UTF-8; replace any invalid sequence or XML-forbidden code point with U+FFFD.
            size_t expectedLen = 0;
            uint32_t cp = 0;
            if ((b0 & 0xE0) == 0xC0) {
                expectedLen = 2;
                cp = b0 & 0x1F;
            } else if ((b0 & 0xF0) == 0xE0) {
                expectedLen = 3;
                cp = b0 & 0x0F;
            } else if ((b0 & 0xF8) == 0xF0) {
                expectedLen = 4;
                cp = b0 & 0x07;
            } else {
                buffer.append(kReplacementCharUtf8);
                continue;
            }

            size_t actualLen = 1;
            while (actualLen < expectedLen && (i + actualLen) < n &&
                   isUtf8Continuation(static_cast<unsigned char>(data[i + actualLen]))) {
                cp = (cp << 6) | (static_cast<unsigned char>(data[i + actualLen]) & 0x3F);
                ++actualLen;
            }

            bool validUtf8 = (actualLen == expectedLen);
            if (validUtf8) {
                if (expectedLen == 2 && cp < 0x80) validUtf8 = false;
                else if (expectedLen == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) validUtf8 = false;
                else if (expectedLen == 4 && (cp < 0x10000 || cp > 0x10FFFF)) validUtf8 = false;
            }

            if (validUtf8 && isValidXml10CodePoint(cp)) {
                buffer.append(data, i, expectedLen);
            } else {
                buffer.append(kReplacementCharUtf8);
            }
            i += actualLen - 1;
        }
        return buffer;
    }

    // Coerce an arbitrary key into a well-formed, namespace-free XML element name
    // using locale-independent ASCII rules. Colons and unsupported characters map to '_'.
    std::string sanitizeXmlName(const std::string& key) {
        const auto isAsciiAlpha = [](unsigned char c) noexcept {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        };
        const auto isAsciiDigit = [](unsigned char c) noexcept {
            return c >= '0' && c <= '9';
        };
        const auto isNameStart = [&](unsigned char c) noexcept {
            return isAsciiAlpha(c) || c == '_';
        };
        const auto isNameChar = [&](unsigned char c) noexcept {
            return isNameStart(c) || isAsciiDigit(c) || c == '-' || c == '.';
        };
        std::string result;
        result.reserve(key.size() + 1);
        for (char ch : key) {
            const auto uc = static_cast<unsigned char>(ch);
            result += isNameChar(uc) ? ch : '_';
        }
        if (result.empty() || !isNameStart(static_cast<unsigned char>(result.front()))) {
            result.insert(result.begin(), '_');
        }
        return result;
    }

    void assignXmlTags(std::vector<std::string>& names) {
        std::map<std::string, size_t> nextSuffix;
        std::vector<size_t> pending;

        // An unchanged name takes priority even when it occurs later in the group.
        for (size_t i = 0; i < names.size(); ++i) {
            auto tag = sanitizeXmlName(names[i]);
            if (tag == names[i] && nextSuffix.try_emplace(tag, 2).second) continue;
            names[i] = std::move(tag);
            pending.push_back(i);
        }

        for (const auto i : pending) {
            auto& tag = names[i];
            auto [base, available] = nextSuffix.try_emplace(tag, 2);
            if (available) continue;
            do {
                tag = base->first + "_" + std::to_string(base->second++);
            } while (!nextSuffix.try_emplace(tag, 2).second);
        }
    }

    std::string jsonPrimitiveToXmlText(const json& j) {
        if (j.is_string()) {
            return xmlEscape(j.get_ref<const std::string&>());
        }
        return xmlEscape(j.dump());
    }

    void jsonToXml(const json& j, std::ostream& os, int indentLevel) {
        std::string indent(indentLevel * 2, ' ');
        if (j.is_object()) {
            std::vector<std::string> tags;
            tags.reserve(j.size());
            for (auto it = j.begin(); it != j.end(); ++it) {
                tags.push_back(it.key());
            }
            assignXmlTags(tags);
            size_t index = 0;
            for (const auto& value : j) {
                const auto& tag = tags[index++];
                os << indent << "<" << tag << ">";
                if (value.is_primitive() || value.is_null()) {
                    os << jsonPrimitiveToXmlText(value);
                } else {
                    os << '\n';
                    jsonToXml(value, os, indentLevel + 1);
                    os << indent;
                }
                os << "</" << tag << ">" << '\n';
            }
        } else if (j.is_array()) {
            for (const auto& item : j) {
                os << indent << "<item>";
                if (item.is_primitive() || item.is_null()) {
                    os << jsonPrimitiveToXmlText(item);
                } else {
                    os << '\n';
                    jsonToXml(item, os, indentLevel + 1);
                    os << indent;
                }
                os << "</item>" << '\n';
            }
        }
    }
}

void Exporter::exportAsXml(
    std::ostream& os,
    const std::vector<LogEntry>& entries,
    const ExportSettings& settings) {

    os << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>" << '\n';
    os << "<log>" << '\n';

    if (settings.fieldsToExport.empty()) {
        for (const auto& entry : entries) {
            os << "  <entry>" << '\n';
            os << "    <ID>" << xmlEscape(standardFieldValue(entry, LogEntryField::ID, std::nullopt)) << "</ID>" << '\n';
            os << "    <TIMESTAMP>" << xmlEscape(standardFieldValue(entry, LogEntryField::TIMESTAMP, std::nullopt)) << "</TIMESTAMP>" << '\n';
            os << "    <LEVEL>" << xmlEscape(standardFieldValue(entry, LogEntryField::LEVEL, std::nullopt)) << "</LEVEL>" << '\n';
            os << "    <MESSAGE>" << xmlEscape(standardFieldValue(entry, LogEntryField::MESSAGE, std::nullopt)) << "</MESSAGE>" << '\n';
            std::vector<std::string> tags;
            tags.reserve(entry.customFields.size());
            for (const auto& [key, value] : entry.customFields) {
                if (key.empty()) continue;
                tags.push_back(isDefaultStandardFieldName(key, false)
                    ? disambiguateCustomKey(entry.customFields, key)
                    : key);
            }
            assignXmlTags(tags);
            size_t index = 0;
            for (const auto& [key, value] : entry.customFields) {
                if (key.empty()) continue;
                const auto& tag = tags[index++];
                os << "    <" << tag << ">" << xmlEscape(value) << "</" << tag << ">" << '\n';
            }
            os << "  </entry>" << '\n';
        }
        os << "</log>" << '\n';
        return;
    }

    auto fieldsToConsider = resolveExportFieldMappings(settings.fieldsToExport);
    std::erase_if(fieldsToConsider, [](const auto& mapping) {
        const auto* key = std::get_if<std::string>(&mapping.field);
        return key && key->empty() && mapping.customHeader.empty();
    });
    std::vector<std::string> xmlTags;
    xmlTags.reserve(fieldsToConsider.size());
    for (const auto& fieldMapping : fieldsToConsider) {
        xmlTags.push_back(outputName(fieldMapping));
    }
    assignXmlTags(xmlTags);

    for (const auto& entry : entries) {
        os << "  <entry>" << '\n';
        for (size_t i = 0; i < fieldsToConsider.size(); ++i) {
            const std::string& xmlTag = xmlTags[i];
            const auto& fieldMapping = fieldsToConsider[i];
            const auto value = fieldValue(entry, fieldMapping);
            const auto* field = std::get_if<LogEntryField>(&fieldMapping.field);

            os << "    <" << xmlTag << ">";
            if (field && *field == LogEntryField::STRUCTURED_FIELD) {
                const json structuredJson = Utils::parseLogJson(value);
                if (structuredJson.is_discarded()) {
                    os << xmlEscape(value);
                } else if (structuredJson.is_structured()) {
                    os << '\n';
                    jsonToXml(structuredJson, os, 3);
                    os << "    ";
                } else {
                    os << jsonPrimitiveToXmlText(structuredJson);
                }
            } else {
                os << xmlEscape(value);
            }
            os << "</" << xmlTag << ">" << '\n';
        }
        os << "  </entry>" << '\n';
    }
    os << "</log>" << '\n';
}
