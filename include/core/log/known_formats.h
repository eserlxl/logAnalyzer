// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef LOG_ANALYZER_KNOWN_FORMATS_H
#define LOG_ANALYZER_KNOWN_FORMATS_H

#include "core/log/types.h"

namespace KnownFormats {

using LevelMappings = std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess>;

bool startsJsonObject(std::string_view line);
bool parseAccessLog(std::string_view line, LogEntry& entry, bool customFields);
bool parseAccessLog(std::string_view line, LogEntry& entry, bool customFields, const LevelMappings& levels);
bool startsLogfmt(std::string_view line);
std::optional<nlohmann::json> parseLogfmt(std::string_view line);
bool parseLevelAndTime(std::string_view line, const LevelMappings& levels, LogEntry& entry, bool customFields);

} // namespace KnownFormats

#endif // LOG_ANALYZER_KNOWN_FORMATS_H
