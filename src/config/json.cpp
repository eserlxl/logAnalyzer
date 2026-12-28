// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "config/settings.h"
#include "config/utils.h"
#include "config/common_types.h"
#include "filter/core.h"
#include "export/core.h"
#include "stats/core.h"
#include "utils/string.h"
#include "../utils/log_json.h"
#include <fstream>
#include <nlohmann/json.hpp>
#include <cstdlib> // for getenv
#include <set>
#include <filesystem>

namespace {

std::string expandEnvironmentVariables(std::string_view content, std::set<std::string>& unset) {
    std::string result;
    result.reserve(content.size());
    bool noClosingBrace = false;
    size_t pos = 0;
    while (pos < content.size()) {
        bool escaped = false;
        while (pos < content.size() && content[pos] != '$') {
            const char c = content[pos++];
            escaped = c == '\\' && !escaped;
            result += c;
        }
        if (pos == content.size()) break;

        const auto dollar = pos++;
        std::string_view name;
        if (!noClosingBrace && content.substr(pos).starts_with('{')) {
            const auto close = content.find('}', pos + 1);
            if (close == std::string_view::npos) {
                // Later open braces cannot match either, but bare variables still can.
                noClosingBrace = true;
            } else if (close > pos + 1) {
                name = content.substr(pos + 1, close - pos - 1);
                pos = close + 1;
            }
        } else {
            while (pos < content.size()) {
                const char c = content[pos];
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' ||
                      (c >= '0' && c <= '9' && pos > dollar + 1))) break;
                ++pos;
            }
            name = content.substr(dollar + 1, pos - dollar - 1);
        }

        if (name.empty()) {
            result += '$';
        } else if (escaped) {
            result.pop_back();
            result.append(content.substr(dollar, pos - dollar));
        } else if (const char* value = std::getenv(std::string(name).c_str())) {
            result += value;
        } else {
            unset.emplace(name);
        }
    }
    return result;
}

void expandStringValues(nlohmann::json& value, std::set<std::string>& unset) {
    if (value.is_string()) {
        value = expandEnvironmentVariables(value.get_ref<const std::string&>(), unset);
    } else if (value.is_object() || value.is_array()) {
        for (auto& child : value) {
            expandStringValues(child, unset);
        }
    }
}

// Returns a message about the first key that no loader reads, or an empty string.
// The loader of rootFilterExpression checks its own keys.
std::string findUnknownKey(const nlohmann::json& object, const std::string& section = "configuration") {
    static const std::map<std::string, std::set<std::string>> keys{
        {"configuration", {"version", "includes", "lineParsePattern", "fieldMappings", "customLogLevelMappings",
                           "logEntryStartPattern", "caseSensitiveParsing", "filterRules", "exportSettings",
                           "parserErrorAction", "maxMultilineBufferSize", "statisticConfigs",
                           "rootFilterExpression"}},
        {"fieldMappings", {"field", "groupIndex", "formats", "customFieldType"}},
        {"filterRules", {"field", "op", "value", "caseSensitive"}},
        {"exportSettings", {"outputPath", "format", "fieldsToExport", "includeHeader", "jsonIndent", "separator",
                            "textFormatString", "useAnsiColors", "sortBy", "sortOrder", "includeSummary"}},
        {"fieldsToExport", {"field", "customHeader", "datetimeFormat"}},
        {"statisticConfigs", {"type", "params"}},
    };
    if (!object.is_object()) {
        return {}; // The loader reports the wrong type.
    }
    for (const auto& [key, value] : object.items()) {
        if (!keys.at(section).contains(key)) {
            return "Unknown key '" + key + "'" + (section == "configuration" ? "" : " in " + section);
        }
        if (!keys.contains(key)) {
            continue;
        }
        // The key is a section itself: exportSettings is one object, the others are arrays of objects.
        const bool isArray = key != "exportSettings";
        if (value.is_array() != isArray) {
            continue; // The loader reports the wrong type.
        }
        for (std::size_t i = 0; i < (isArray ? value.size() : 1); ++i) {
            if (auto message = findUnknownKey(isArray ? value[i] : value, key); !message.empty()) {
                return message;
            }
        }
    }
    return {};
}

// Builds what nlohmann::json::parse builds, but limits the depth, because copying and converting parsed JSON use stack space
// proportional to it, and keeps all digits of an integer beyond 64 bits in a "value" by making it text.
struct ConfigurationReader {
    using Json = nlohmann::json;

    Json root{};
    std::vector<Json*> open{};
    std::string name{};

    Json& add(Json value) {
        auto& slot = open.empty() ? root : open.back()->is_array() ? open.back()->emplace_back() : (*open.back())[name];
        return slot = std::move(value);
    }

    bool enter(Json container) {
        if (open.size() == Utils::maxLogJsonDepth) {
            throw std::runtime_error("JSON nesting exceeds the limit of " + std::to_string(Utils::maxLogJsonDepth) + " levels.");
        }
        open.push_back(&add(std::move(container)));
        return true;
    }

    bool leave() { open.pop_back(); return true; }

    // The parser calls these functions.
    bool null() { add(nullptr); return true; }
    bool boolean(bool value) { add(value); return true; }
    bool number_integer(std::int64_t value) { add(value); return true; }
    bool number_unsigned(std::uint64_t value) { add(value); return true; }
    bool number_float(double value, const std::string& text) {
        const bool integer = text.find_first_not_of("-0123456789") == std::string::npos;
        add(integer && name == "value" ? Json(text) : Json(value));
        return true;
    }
    bool string(std::string& value) { add(std::move(value)); return true; }
    bool binary(Json::binary_t&) { return false; }
    bool key(std::string& value) { name = std::move(value); return true; }
    bool start_object(std::size_t) { return enter(Json::object()); }
    bool end_object() { return leave(); }
    bool start_array(std::size_t) { return enter(Json::array()); }
    bool end_array() { return leave(); }
    bool parse_error(std::size_t, const std::string&, const auto& error) { throw error; }
};

nlohmann::json parseConfiguration(auto&& input) {
    ConfigurationReader reader;
    nlohmann::json::sax_parse(input, &reader);
    return std::move(reader.root);
}

constexpr size_t maxIncludeDepth = 64;
constexpr size_t maxIncludedFiles = 1024;

// Returns false when the includes exceed a limit, which ends the whole walk. Paths are expanded if there is a set for the
// names of unset variables.
bool resolveIncludes(
    const std::filesystem::path& currentFile,
    nlohmann::json rootJson,
    nlohmann::json& merged,
    std::set<std::filesystem::path>& visitedFiles,
    std::vector<std::string>& errors,
    std::set<std::string>* unsetVariables,
    std::vector<std::string>& loadedFiles)
{
    loadedFiles.push_back(currentFile.string());
    if (!rootJson.is_object()) {
        errors.push_back("Configuration must be a JSON object in file: " + currentFile.string());
        return true;
    }
    if (const auto message = findUnknownKey(rootJson); !message.empty()) {
        errors.push_back(message + " in file: " + currentFile.string());
        return true;
    }
    if (visitedFiles.empty() && !rootJson.contains("includes")) {
        merged = std::move(rootJson);
        return true;
    }
    if (rootJson.contains("includes") && !rootJson.at("includes").is_array()) {
        errors.push_back("'includes' must be an array of strings in file: " + currentFile.string());
        return true;
    }
    if (!visitedFiles.insert(currentFile).second) {
        errors.push_back("Circular include detected: " + currentFile.string());
        return true;
    }

    if (rootJson.contains("includes")) {
        auto parentDir = currentFile.parent_path();

        for (const auto& includeNode : rootJson["includes"]) {
            // Deep chains use up the stack, and files that include others twice double the work at every level.
            if (visitedFiles.size() > maxIncludeDepth || loadedFiles.size() > maxIncludedFiles) {
                errors.push_back("Includes exceed the limit of " + std::to_string(maxIncludeDepth) + " levels or " +
                                 std::to_string(maxIncludedFiles) + " loaded files in file: " + currentFile.string());
                return false;
            }
            if (!includeNode.is_string()) {
                errors.push_back("Include path must be a string in file: " + currentFile.string());
                continue;
            }

            const auto& path = includeNode.get_ref<const std::string&>();
            const auto expandedPath = unsetVariables ? expandEnvironmentVariables(path, *unsetVariables) : path;
            if (expandedPath.empty()) {
                errors.push_back("Include path is empty in file: " + currentFile.string());
                continue;
            }
            if (expandedPath.contains('\0')) {
                errors.push_back("Path in 'includes' contains a NUL byte in file: " + currentFile.string());
                continue;
            }
            const auto requestedPath = parentDir / expandedPath;
            std::error_code ec;
            const auto includePath = std::filesystem::canonical(requestedPath, ec);
            if (ec) {
                errors.push_back("Failed to resolve include path: " + requestedPath.string() + " (Error: " + ec.message() + ")");
                continue;
            }

            std::ifstream ifs(includePath);
            if (!ifs.is_open()) {
                errors.push_back("Failed to open include file: " + includePath.string());
                continue;
            }

            try {
                if (!resolveIncludes(includePath, parseConfiguration(ifs), merged, visitedFiles, errors, unsetVariables, loadedFiles)) return false;
            } catch (const nlohmann::json::exception& e) {
                errors.push_back("JSON parsing error in include file " + includePath.string() + ": " + e.what());
            } catch (const std::exception& e) {
                errors.push_back("Failed to read include file " + includePath.string() + ": " + e.what());
            }
        }
        rootJson.erase("includes");
    }

    // JSON keys are case-sensitive, but a level name can replace or remove any earlier spelling.
    auto inherited = merged.find("customLogLevelMappings");
    auto levels = rootJson.find("customLogLevelMappings");
    if (inherited != merged.end() && inherited->is_object() && levels != rootJson.end() && levels->is_object()) {
        std::set<std::string, LogAnalyzerInternal::CaseInsensitiveLess> names;
        for (const auto& [name, value] : levels->items()) {
            names.insert(Utils::trim(name));
        }
        std::erase_if(inherited->get_ref<nlohmann::json::object_t&>(), [&](const auto& pair) {
            return names.contains(Utils::trim(pair.first));
        });
    }

    // Apply each patch to the full history so nested nulls reach earlier siblings.
    merged.merge_patch(rootJson);
    visitedFiles.erase(currentFile);
    return true;
}

std::string parserErrorActionToString(ParserErrorAction action) {
    switch (action) {
        case ParserErrorAction::Ignore: return "ignore";
        case ParserErrorAction::Warn: return "warn";
        case ParserErrorAction::Throw: return "throw";
        default: return "warn";
    }
}

std::expected<LogAnalyzerSettings, std::vector<std::string>> settingsFromJson(const nlohmann::json& j) {
    std::vector<std::string> errors;
    LogAnalyzerSettings settings = LogAnalyzerSettings::createDefault();

    try {
        if (!j.is_object()) {
            errors.push_back("Invalid top-level JSON type. Expected object.");
            return std::unexpected(errors);
        }
        if (j.contains("version") && j["version"].is_string()) {
            settings.version = Utils::trim(j["version"].get<std::string>());
            if (settings.version.empty()) {
                errors.push_back("Invalid value for 'version'. Expected non-empty string.");
            }
        } else if (j.contains("version")) {
            errors.push_back("Invalid type for 'version'. Expected string.");
        }

        if (j.contains("lineParsePattern") && j.at("lineParsePattern").is_string()) {
            settings.lineParsePattern = j.at("lineParsePattern").get<std::string>();
        } else if (j.contains("lineParsePattern")) {
            errors.push_back("Invalid type for 'lineParsePattern'. Expected string.");
        }

        if (j.contains("fieldMappings") && j.at("fieldMappings").is_array()) {
            try {
                // Overwrite default mappings if provided.
                settings.fieldMappings = j.at("fieldMappings").get<std::vector<FieldMapping>>();
            } catch (const std::exception& e) {
                errors.push_back("Error parsing 'fieldMappings': " + std::string(e.what()));
            }
        } else if (j.contains("fieldMappings")) {
            errors.push_back("Invalid type for 'fieldMappings'. Expected array.");
        }
        
        if (j.contains("customLogLevelMappings") && j.at("customLogLevelMappings").is_object()) {
            settings.customLogLevelMappings.clear(); // Clear defaults before adding new ones
            for (auto const& [levelStr, levelVal] : j.at("customLogLevelMappings").items()) {
                const std::string normalizedKey = Utils::trim(levelStr);
                if (normalizedKey.empty() && !levelStr.empty()) {
                    errors.push_back("Invalid customLogLevelMappings key: key cannot be blank.");
                    continue;
                }
                if (levelVal.is_string()) {
                    const auto level = Config::LogLevelMap.find(Utils::trim(levelVal.get<std::string>()));
                    if (level == Config::LogLevelMap.end()) {
                        errors.push_back("Invalid custom log level string '" + levelVal.get<std::string>() + "' for key '" + levelStr + "'.");
                    } else {
                        settings.customLogLevelMappings[normalizedKey] = level->second;
                    }
                } else {
                    errors.push_back("Invalid type for customLogLevelMapping value for key '" + levelStr + "'. Expected string.");
                }
            }
        } else if (j.contains("customLogLevelMappings")) {
            errors.push_back("Invalid type for 'customLogLevelMappings'. Expected object.");
        }

        if (j.contains("logEntryStartPattern") && j.at("logEntryStartPattern").is_string()) {
            settings.logEntryStartPattern = j.at("logEntryStartPattern").get<std::string>();
        } else if (j.contains("logEntryStartPattern") && !j.at("logEntryStartPattern").is_null()) {
            errors.push_back("Invalid type for 'logEntryStartPattern'. Expected string or null.");
        } else if (j.contains("logEntryStartPattern") && j.at("logEntryStartPattern").is_null()) {
            settings.logEntryStartPattern = std::nullopt;
        }

        if (j.contains("caseSensitiveParsing") && j.at("caseSensitiveParsing").is_boolean()) {
            settings.caseSensitiveParsing = j.at("caseSensitiveParsing").get<bool>();
        } else if (j.contains("caseSensitiveParsing")) {
            errors.push_back("Invalid type for 'caseSensitiveParsing'. Expected boolean.");
        }

        if (j.contains("filterRules") && j.at("filterRules").is_array()) {
            settings.filterRules.clear();
            for (const auto& ruleJson : j.at("filterRules")) {
                auto result = filter::from_json(ruleJson);
                if (!result.has_value()) {
                    errors.push_back("Error parsing 'filterRules': " + result.error().message);
                } else {
                    settings.filterRules.push_back(result.value());
                }
            }
        } else if (j.contains("filterRules")) {
            errors.push_back("Invalid type for 'filterRules'. Expected array.");
        }
        
        if (j.contains("exportSettings") && j.at("exportSettings").is_object()) {
            try {
                settings.exportSettings = j.at("exportSettings").get<ExportSettings>();
            } catch (const std::exception& e) {
                errors.push_back("Error parsing 'exportSettings': " + std::string(e.what()));
            }
        } else if (j.contains("exportSettings")) {
            errors.push_back("Invalid type for 'exportSettings'. Expected object.");
        }

        if (j.contains("parserErrorAction") && j.at("parserErrorAction").is_string()) {
            std::string actionStr = Utils::trim(j.at("parserErrorAction").get<std::string>());
            if (Config::ParserErrorActionMap.count(actionStr)) {
                settings.parserErrorAction = Config::ParserErrorActionMap.at(actionStr);
            } else {
                errors.push_back("Invalid value for 'parserErrorAction': " + actionStr);
            }
        } else if (j.contains("parserErrorAction")) {
            errors.push_back("Invalid type for 'parserErrorAction'. Expected string.");
        }

        if (j.contains("maxMultilineBufferSize") && j.at("maxMultilineBufferSize").is_number_integer()) {
            const auto& size = j.at("maxMultilineBufferSize");
            if (!size.is_number_unsigned() && size.get<long long>() < 0) {
                errors.push_back("Invalid value for 'maxMultilineBufferSize'. Expected non-negative integer or size string.");
            } else {
                settings.maxMultilineBufferSize = size.get<size_t>();
            }
        } else if (j.contains("maxMultilineBufferSize") && j.at("maxMultilineBufferSize").is_string()) {
            auto sizeRes = Utils::parseHumanReadableSize(j.at("maxMultilineBufferSize").get<std::string>());
            if (sizeRes) {
                settings.maxMultilineBufferSize = *sizeRes;
            } else {
                errors.push_back("Invalid human-readable size for 'maxMultilineBufferSize': " + j.at("maxMultilineBufferSize").get<std::string>());
            }
        } else if (j.contains("maxMultilineBufferSize") && j.at("maxMultilineBufferSize").is_null()) {
            settings.maxMultilineBufferSize = std::nullopt;
        } else if (j.contains("maxMultilineBufferSize")) {
            errors.push_back("Invalid type for 'maxMultilineBufferSize'. Expected non-negative integer, size string, or null.");
        }

        if (j.contains("statisticConfigs") && j.at("statisticConfigs").is_array()) {
            settings.statisticConfigs.clear();
            try {
                settings.statisticConfigs = j.at("statisticConfigs").get<std::vector<StatisticConfig>>();
            } catch (const std::exception& e) {
                errors.push_back("Error parsing 'statisticConfigs': " + std::string(e.what()));
            }
        } else if (j.contains("statisticConfigs") && j.at("statisticConfigs").is_null()) {
            settings.statisticConfigs.clear();
        } else if (j.contains("statisticConfigs")) {
            errors.push_back("Invalid type for 'statisticConfigs'. Expected array.");
        }

        if (j.contains("rootFilterExpression") && j.at("rootFilterExpression").is_object()) {
            filter::FilterExpression fe;
            auto result = filter::from_json(j.at("rootFilterExpression"), fe);
            if (result) {
                settings.rootFilterExpression = fe;
            } else {
                errors.push_back("Error parsing 'rootFilterExpression': " + result.error().message);
            }
        } else if (j.contains("rootFilterExpression") && j.at("rootFilterExpression").is_null()) {
            settings.rootFilterExpression = std::nullopt;
        } else if (j.contains("rootFilterExpression")) {
            errors.push_back("Invalid type for 'rootFilterExpression'. Expected object.");
        }

    } catch (const nlohmann::json::exception& e) {
        errors.push_back("JSON data error: " + std::string(e.what()));
    } catch (const std::exception& e) {
        errors.push_back("Exception during JSON processing: " + std::string(e.what()));
    }

    if (errors.empty()) {
        std::vector<std::string> validationErrors = settings.validate();
        if (!validationErrors.empty()) {
            errors.insert(errors.end(), validationErrors.begin(), validationErrors.end());
            return std::unexpected(errors);
        }
        return settings;
    } else {
        return std::unexpected(errors);
    }
}

} // namespace

std::expected<LogAnalyzerSettings, std::vector<std::string>> LogAnalyzerSettings::fromFile(
    const std::filesystem::path& filePath,
    bool expandEnv,
    std::vector<std::string>* loadedFiles,
    std::set<std::string>* unsetVariables)
{
    std::error_code ec;
    const bool exists = std::filesystem::exists(filePath, ec);
    if (ec) {
        return std::unexpected<std::vector<std::string>>({"Failed to access configuration file: " + filePath.string() + " (" + ec.message() + ")"});
    }
    if (!exists) {
        return std::unexpected<std::vector<std::string>>({"Configuration file does not exist: " + filePath.string()});
    }

    std::ifstream ifs(filePath);
    if (!ifs.is_open()) {
        return std::unexpected<std::vector<std::string>>({"Failed to open configuration file: " + filePath.string()});
    }

    std::vector<std::string> errors;
    try {
        auto rootJson = parseConfiguration(ifs);

        std::set<std::filesystem::path> visitedFiles;
        auto absolutePath = std::filesystem::canonical(filePath, ec);
        if (ec) absolutePath = std::filesystem::absolute(filePath); // A pipe behind /dev/stdin has no path of its own.
        auto finalJson = nlohmann::json::object();
        std::vector<std::string> files;
        std::set<std::string> unset;
        if (!unsetVariables) unsetVariables = &unset;
        resolveIncludes(absolutePath, std::move(rootJson), finalJson, visitedFiles, errors, expandEnv ? unsetVariables : nullptr, files);
        if (loadedFiles) loadedFiles->insert(loadedFiles->end(), files.begin(), files.end());

        if (!errors.empty()) {
            return std::unexpected(errors);
        }

        if (expandEnv) expandStringValues(finalJson, *unsetVariables);
        auto settings = settingsFromJson(finalJson);
        if (!settings && files.size() > 1) {
            // The files are merged before their values are read.
            std::string names;
            std::set<std::string> named;
            for (const auto& file : files) {
                if (named.insert(file).second) names += (names.empty() ? "" : ", ") + file;
            }
            settings.error().push_back("The error can be in any of these files: " + names);
        }
        return settings;

    } catch (const nlohmann::json::exception& e) {
        return std::unexpected<std::vector<std::string>>({"JSON parsing error in " + filePath.string() + ": " + e.what()});
    } catch (const std::exception& e) {
        return std::unexpected<std::vector<std::string>>({"Failed to read configuration file " + filePath.string() + ": " + e.what()});
    }
}

std::expected<LogAnalyzerSettings, std::vector<std::string>> LogAnalyzerSettings::fromJson(const std::string& jsonContent) {
    try {
        const auto config = parseConfiguration(jsonContent);
        if (const auto includes = config.find("includes");
            includes != config.end() && (!includes->is_array() || !includes->empty())) {
            return std::unexpected<std::vector<std::string>>({"'includes' requires a file path. Use fromFile instead."});
        }
        if (auto message = findUnknownKey(config); !message.empty()) {
            return std::unexpected(std::vector{std::move(message)});
        }
        return settingsFromJson(config);
    } catch (const nlohmann::json::parse_error& e) {
        return std::unexpected<std::vector<std::string>>({"JSON parsing error: " + std::string(e.what())});
    } catch (const std::exception& e) {
        return std::unexpected<std::vector<std::string>>({"JSON data error: " + std::string(e.what())});
    }
}

std::string LogAnalyzerSettings::toJson() const {
    nlohmann::json j;

    j["version"] = version;
    j["lineParsePattern"] = lineParsePattern;
    j["fieldMappings"] = fieldMappings;

    j["customLogLevelMappings"] = nlohmann::json::object();
    for (const auto& pair : customLogLevelMappings) {
        j["customLogLevelMappings"][pair.first] = Utils::logLevelToString(pair.second);
    }

    if (logEntryStartPattern) {
        j["logEntryStartPattern"] = *logEntryStartPattern;
    } else {
        j["logEntryStartPattern"] = nullptr;
    }
    
    if (caseSensitiveParsing.has_value()) {
        j["caseSensitiveParsing"] = caseSensitiveParsing.value();
    }

    if (parserErrorAction.has_value()) {
        j["parserErrorAction"] = parserErrorActionToString(parserErrorAction.value());
    }

    if (maxMultilineBufferSize.has_value()) {
        j["maxMultilineBufferSize"] = maxMultilineBufferSize.value();
    }

    if (!filterRules.empty()) {
        j["filterRules"] = filterRules;
    }
    j["exportSettings"] = exportSettings;

    if (!statisticConfigs.empty()) {
        j["statisticConfigs"] = statisticConfigs;
    }

    if (rootFilterExpression) {
        j["rootFilterExpression"] = *rootFilterExpression;
    }

    return j.dump(4);
}
