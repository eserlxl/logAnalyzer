// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "core/log/types.h"
#include "utils/core.h"
#include "utils/string.h"
#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Utils {

inline auto findCustomField(const LogEntry& entry, const std::string& prefixedName, const std::string& key) {
    if (!prefixedName.empty()) {
        const auto it = entry.customFields.find(prefixedName);
        if (it != entry.customFields.end()) return it;
    }
    return entry.customFields.find(key);
}

// Looks up a name as the user wrote it: `custom.KEY` also finds the field KEY.
inline auto findCustomField(const LogEntry& entry, const std::string& name) {
    constexpr std::string_view prefix = "custom.";
    return name.starts_with(prefix) ? findCustomField(entry, name, name.substr(prefix.size())) : entry.customFields.find(name);
}

inline std::optional<std::string> getDedupKey(const LogEntry& entry, const std::string& field) {
    if (!field.starts_with("custom.")) {
        const auto name = toLower(field);
        if (name == "level") return logLevelToString(entry.level);
        if (name == "message") return entry.message;
        if (name == "source" || name == "source_file" || name == "sourcefile") return entry.sourceFile;
        if (name == "id") {
            return entry.id ? std::optional{std::to_string(*entry.id)} : std::nullopt;
        }
        if (name == "line_number" || name == "line" || name == "linenumber") {
            return entry.sourceLineNumber ? std::optional{std::to_string(*entry.sourceLineNumber)} : std::nullopt;
        }
        if (name == "thread_id" || name == "thread" || name == "threadid" || name == "tid") return entry.threadId;
        if (name == "module") return entry.module;
        if (name == "host") return entry.host;
        if (name == "timestamp" || name == "time") {
            return entry.timestamp ? std::optional{std::to_string(entry.timestamp->time_since_epoch().count())}
                                   : std::nullopt;
        }
    }
    const auto it = findCustomField(entry, field);
    if (it == entry.customFields.end()) return std::nullopt;
    return it->second;
}

inline std::optional<std::string> getDedupKey(const LogEntry& entry, const std::string& field,
                                              std::span<const std::string> additionalFields) {
    if (additionalFields.empty()) return getDedupKey(entry, field);

    std::string key;
    for (std::size_t i = 0; i <= additionalFields.size(); ++i) {
        const auto value = getDedupKey(entry, i == 0 ? field : additionalFields[i - 1]);
        if (!value) return std::nullopt;
        key += std::to_string(value->size());
        key += ':';
        key += *value;
    }
    return key;
}

// Returns whether any entry has a value in every field.
inline bool applyDedupField(std::vector<LogEntry>& entries, std::string_view field,
                            bool keepLast = false, std::span<const std::string> additionalFields = {}) {
    if (field.empty()) return false;
    const std::string fieldStr(field);
    std::unordered_set<std::string> seen;
    const auto isDuplicate = [&](const LogEntry& entry) {
        auto key = getDedupKey(entry, fieldStr, additionalFields);
        return key && !seen.insert(std::move(*key)).second;
    };
    if (!keepLast) {
        entries.erase(std::remove_if(entries.begin(), entries.end(), isDuplicate), entries.end());
        return !seen.empty();
    }
    // Scan backward to keep the last occurrence without reordering the output.
    std::vector<bool> keep(entries.size(), false);
    for (std::size_t i = entries.size(); i-- > 0;) {
        if (!isDuplicate(entries[i])) {
            keep[i] = true;
        }
    }
    std::size_t write = 0;
    for (std::size_t read = 0; read < entries.size(); ++read) {
        if (keep[read]) {
            if (write != read) entries[write] = std::move(entries[read]);
            ++write;
        }
    }
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(write), entries.end());
    return !seen.empty();
}

} // namespace Utils
