// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "stats/core.h"
#include "stats/helpers.h"
#include "core/log/parser_utils.h"
#include "export/core.h"
#include "utils/string.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <vector>

using stats::detail::normalizeTargetFieldName;
using stats::detail::trimInPlace;
using stats::detail::tryParseStrictPositiveInt;
using stats::detail::extractFieldValue;
using stats::detail::parsePercentileList;
using stats::detail::percentileKey;

namespace {
constexpr int kDefaultTopN = 10;

std::string statisticLabel(std::string value) {
    if (Utils::isValidUtf8(value)) return value;
    // Group by the exact text a JSON reader sees, including replacement characters.
    return json::parse(dumpLogJson(value)).get<std::string>();
}

auto elapsed(std::chrono::system_clock::time_point start, std::chrono::system_clock::time_point end) {
    // Ordered endpoints can span more ticks than a signed clock duration holds.
    using Span = std::chrono::duration<std::uintmax_t, std::chrono::system_clock::period>;
    return Span(end.time_since_epoch()) - Span(start.time_since_epoch());
}

long long bucketStart(std::chrono::system_clock::time_point timestamp, int bucketSeconds) {
    const auto epoch = std::chrono::floor<std::chrono::seconds>(timestamp.time_since_epoch()).count();
    const auto remainder = epoch % bucketSeconds;
    return epoch - remainder - (remainder < 0 ? bucketSeconds : 0);
}
} // namespace

// UniqueMessagesCollector implementation
void UniqueMessagesCollector::collect(const LogEntry& entry) {
    _counts[statisticLabel(entry.message)]++;
}

json UniqueMessagesCollector::generateReport() const {
    json report;
    report["name"] = getName();
    report["total_unique_messages"] = _counts.size();
    report["counts"] = _counts;
    return report;
}

// TopMessagesCollector implementation
TopMessagesCollector::TopMessagesCollector(int topN) : _topN(topN > 0 ? topN : kDefaultTopN) {}

void TopMessagesCollector::collect(const LogEntry& entry) {
    _counts[statisticLabel(entry.message)]++;
}

json TopMessagesCollector::generateReport() const {
    using MessageCount = decltype(_counts)::value_type;
    std::vector<const MessageCount*> ranked;
    ranked.reserve(_counts.size());
    for (const auto& item : _counts) ranked.push_back(&item);

    const auto count = std::min(ranked.size(), static_cast<size_t>(_topN));
    std::partial_sort(ranked.begin(), ranked.begin() + count, ranked.end(), [](const auto* a, const auto* b) {
        if (a->second != b->second) return a->second > b->second;
        return a->first < b->first;
    });
    ranked.resize(count);

    json report;
    report["name"] = getName();
    report["top_n"] = _topN;
    report["messages"] = json::array();
    for (const auto* item : ranked) {
        report["messages"].push_back({
            {"message", item->first},
            {"count", item->second}
        });
    }
    return report;
}

// EntryRateCollector implementation
void EntryRateCollector::collect(const LogEntry& entry) {
    if (!entry.timestamp) {
        return;
    }
    if (_count == 0) {
        _earliest = _latest = *entry.timestamp;
    } else {
        _earliest = std::min(_earliest, *entry.timestamp);
        _latest = std::max(_latest, *entry.timestamp);
    }
    ++_count;
}

json EntryRateCollector::generateReport() const {
    json report;
    report["name"] = getName();
    if (_count < 2) {
        report["average_rate_per_sec"] = 0;
        report["total_entries"] = _count;
        report["duration_sec"] = 0;
        return report;
    }

    const auto span = elapsed(_earliest, _latest);
    const double seconds = std::chrono::duration<double>(span).count();
    const double rate = seconds > 0 ? static_cast<double>(_count) / seconds : static_cast<double>(_count);

    report["average_rate_per_sec"] = rate;
    report["total_entries"] = _count;
    report["duration_sec"] = std::chrono::duration_cast<std::chrono::seconds>(span).count();
    return report;
}

// LogLevelCountCollector implementation
void LogLevelCountCollector::collect(const LogEntry& entry) {
    _counts[entry.level]++;
}

json LogLevelCountCollector::generateReport() const {
    json report;
    report["name"] = getName();
    int totalEntries = 0;
    json levelCountsJson = json::object();
    for (const auto& pair : _counts) {
        // Assuming logLevelToString is available globally or via included headers
        levelCountsJson[Utils::logLevelToString(pair.first)] = pair.second;
        totalEntries += pair.second;
    }
    report["total_entries"] = totalEntries;
    report["counts"] = levelCountsJson;
    return report;
}

// FieldValueCountCollector implementation
FieldValueCountCollector::FieldValueCountCollector(const std::string& targetFieldName)
    : _targetFieldName(normalizeTargetFieldName(targetFieldName).value_or(targetFieldName)) {}

FieldValueCountCollector::FieldValueCountCollector(const std::string& targetFieldName, const std::string& customFieldKey)
    : _targetFieldName(normalizeTargetFieldName(targetFieldName).value_or(targetFieldName)), _customFieldKey(customFieldKey) {}

void FieldValueCountCollector::collect(const LogEntry& entry) {
    if (auto value = extractFieldValue(entry, _targetFieldName, _customFieldKey)) {
        _counts[statisticLabel(std::move(*value))]++;
    }
}

json FieldValueCountCollector::generateReport() const {
    json report;
    report["name"] = getName();
    report["target_field"] = _targetFieldName;
    if (!_customFieldKey.empty()) {
        report["custom_field_key"] = _customFieldKey;
    }
    report["total_unique_values"] = _counts.size();
    report["counts"] = _counts;
    return report;
}

// TopNFieldValuesCollector implementation
TopNFieldValuesCollector::TopNFieldValuesCollector(int topN, const std::string& targetFieldName)
    : TopNFieldValuesCollector(topN, targetFieldName, "") {}

TopNFieldValuesCollector::TopNFieldValuesCollector(int topN, const std::string& targetFieldName, const std::string& customFieldKey)
    : _topN(topN > 0 ? topN : kDefaultTopN),
      _targetFieldName(normalizeTargetFieldName(targetFieldName).value_or(targetFieldName)),
      _customFieldKey(customFieldKey) {}

void TopNFieldValuesCollector::collect(const LogEntry& entry) {
    if (auto value = extractFieldValue(entry, _targetFieldName, _customFieldKey)) {
        _counts[statisticLabel(std::move(*value))]++;
    }
}

json TopNFieldValuesCollector::generateReport() const {
    std::vector<std::pair<std::string, int>> sortedCounts(_counts.begin(), _counts.end());
    std::sort(sortedCounts.begin(), sortedCounts.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;
    });

    if (sortedCounts.size() > static_cast<size_t>(_topN)) {
        sortedCounts.resize(_topN);
    }

    json report;
    report["name"] = getName();
    report["top_n"] = _topN;
    report["target_field"] = _targetFieldName;
    if (!_customFieldKey.empty()) {
        report["custom_field_key"] = _customFieldKey;
    }
    report["values"] = json::array();
    for(const auto& p : sortedCounts) {
        report["values"].push_back({
            {"value", p.first},
            {"count", p.second}
        });
    }
    return report;
}

// --- New functionality for Iteration 11 ---

// TimeBucketHistogramCollector
TimeBucketHistogramCollector::TimeBucketHistogramCollector(int bucketSeconds)
    : _bucketSeconds(bucketSeconds > 0 ? bucketSeconds : 60) {}

void TimeBucketHistogramCollector::collect(const LogEntry& entry) {
    if (!entry.timestamp) return;
    _counts[bucketStart(*entry.timestamp, _bucketSeconds)]++;
}

json TimeBucketHistogramCollector::generateReport() const {
    json buckets = json::array();
    for (const auto& [start, count] : _counts) {
        buckets.push_back({{"start_time", start}, {"count", count}});
    }
    return {
        {"name", "time_bucket_histogram"},
        {"bucket_seconds", _bucketSeconds},
        {"buckets", buckets}
    };
}

// PercentileStatsCollector
namespace {
// The historical default percentile set, used when no custom percentiles are given.
const std::vector<double> kDefaultPercentiles{50.0, 95.0, 99.0};
} // namespace

PercentileStatsCollector::PercentileStatsCollector(std::string fieldName)
    : _fieldName(std::move(fieldName)), _percentiles(kDefaultPercentiles) {}

PercentileStatsCollector::PercentileStatsCollector(std::string fieldName, std::vector<double> percentiles)
    : _fieldName(std::move(fieldName)), _percentiles(std::move(percentiles)) {
    std::erase_if(_percentiles, [](double p) { return !(p > 0.0 && p <= 100.0); });
    if (_percentiles.empty()) {
        _percentiles = kDefaultPercentiles;
    }
}

void PercentileStatsCollector::collect(const LogEntry& entry) {
    std::string valueStr;
    auto normalized = normalizeTargetFieldName(_fieldName);
    if (normalized == "id" || normalized == "lineNumber") {
        valueStr = extractFieldValue(entry, *normalized, "").value_or("");
    } else if (const auto it = entry.customFields.find(_fieldName); it != entry.customFields.end()) {
        valueStr = Utils::trim(it->second);
    } else if (normalized == "message" || normalized == "threadId" || normalized == "module" || normalized == "host") {
        valueStr = Utils::trim(extractFieldValue(entry, *normalized, "").value_or(""));
    } else {
        return;
    }
    std::string_view text = valueStr;
    if (text.starts_with('+') && !text.starts_with("+-")) text.remove_prefix(1); // from_chars takes no plus sign.
    double value;
    const char* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || !std::isfinite(value)) return;

    const auto isUnitName = [](std::string_view name) {
        return !name.empty() && std::ranges::all_of(name, [](unsigned char c) {
            return c >= 0x80 || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        });
    };
    std::string unit = Utils::trim(std::string(ptr, end));
    if (!unit.empty() && unit != "%") {
        if (const auto slash = unit.find('/'); slash != std::string::npos) {
            if (!isUnitName(Utils::trim(unit.substr(slash + 1), " \t"))) return;
            unit = Utils::trim(unit.substr(0, slash), " \t");
        }
        // from_chars stops at the x in a hexadecimal literal. Units like xfer are valid.
        const auto magnitude = text.starts_with('-') ? text.substr(1) : text;
        if (unit.size() > 1 && (magnitude.starts_with("0x") || magnitude.starts_with("0X"))) return;
        if (!isUnitName(unit)) return;
    }
    _values.push_back(value);
}

json PercentileStatsCollector::generateReport() const {
    json report;
    report["name"] = "percentile_stats";
    report["field"] = _fieldName;
    report["count"] = _values.size();
    if (_values.empty()) {
        report["min"] = nullptr;
        report["max"] = nullptr;
        report["mean"] = nullptr;
        report["stddev"] = nullptr;
        for (const double p : _percentiles) {
            report[percentileKey(p)] = nullptr;
        }
        return report;
    }
    const auto [minimum, maximum] = std::ranges::minmax(_values);
    report["min"] = minimum;
    report["max"] = maximum;
    const double mean = std::accumulate(_values.begin(), _values.end(), 0.0) /
                        static_cast<double>(_values.size());
    report["mean"] = mean;
    // Population standard deviation over all collected values.
    double sumSquaredDeviations = 0.0;
    for (const double value : _values) {
        const double deviation = value - mean;
        sumSquaredDeviations += deviation * deviation;
    }
    report["stddev"] = std::sqrt(sumSquaredDeviations / static_cast<double>(_values.size()));
    auto values = _values;
    auto percentile = [&](double p) -> double {
        const double idx = p * static_cast<double>(values.size() - 1);
        const size_t lo = static_cast<size_t>(idx);
        if (lo + 1 >= values.size()) return maximum;
        const auto lower = values.begin() + lo;
        std::nth_element(values.begin(), lower, values.end());
        // nth_element leaves the upper partition unordered.
        const double upper = *std::min_element(lower + 1, values.end());
        const double frac = idx - static_cast<double>(lo);
        return *lower + frac * (upper - *lower);
    };
    for (const double p : _percentiles) {
        report[percentileKey(p)] = percentile(p / 100.0);
    }
    return report;
}

// GapDetectorCollector
GapDetectorCollector::GapDetectorCollector(long long thresholdMs)
    : _thresholdMs(thresholdMs > 0 ? thresholdMs : 1000) {}

void GapDetectorCollector::collect(const LogEntry& entry) {
    if (entry.timestamp) _timestamps.push_back(*entry.timestamp);
}

json GapDetectorCollector::generateReport() const {
    json report;
    report["name"] = "gap_detector";
    report["threshold_ms"] = _thresholdMs;
    json gaps = json::array();
    if (_timestamps.size() >= 2) {
        const bool inOrder = std::ranges::is_sorted(_timestamps);
        decltype(_timestamps) reordered;
        if (!inOrder) {
            reordered = _timestamps;
            std::ranges::sort(reordered);
        }
        const auto& sorted = inOrder ? _timestamps : reordered;
        for (size_t i = 1; i < sorted.size(); ++i) {
            const auto gap = elapsed(sorted[i-1], sorted[i]);
            // Rounding up preserves a strict comparison with any integral millisecond threshold.
            const auto gapMs = std::chrono::ceil<std::chrono::milliseconds>(gap);
            if (gapMs.count() > _thresholdMs) {
                const json duration = gap == gapMs ? json(gapMs.count())
                    : json(std::chrono::duration<double, std::milli>(gap).count());
                gaps.push_back({
                    {"start", Utils::formatTimestamp(sorted[i-1])},
                    {"end",   Utils::formatTimestamp(sorted[i])},
                    {"duration_ms", duration}
                });
            }
        }
    }
    report["gap_count"] = static_cast<int>(gaps.size());
    report["gaps"] = gaps;
    return report;
}

// MovingAverageRateCollector
MovingAverageRateCollector::MovingAverageRateCollector(int bucketSeconds)
    : _bucketSeconds(bucketSeconds > 0 ? bucketSeconds : 60) {}

void MovingAverageRateCollector::collect(const LogEntry& entry) {
    if (!entry.timestamp) return;
    _counts[bucketStart(*entry.timestamp, _bucketSeconds)]++;
    _total++;
}

json MovingAverageRateCollector::generateReport() const {
    json report;
    report["name"] = "moving_average_rate";
    report["bucket_seconds"] = _bucketSeconds;
    report["total_entries"] = _total;
    if (_counts.empty()) {
        report["bucket_count"] = 0;
        report["mean_per_bucket"] = nullptr;
        report["min_per_bucket"] = nullptr;
        report["max_per_bucket"] = nullptr;
        return report;
    }
    int minCount = std::numeric_limits<int>::max();
    int maxCount = std::numeric_limits<int>::min();
    for (const auto& [bucket, count] : _counts) {
        if (count < minCount) minCount = count;
        if (count > maxCount) maxCount = count;
    }
    const auto bucketCount = (_counts.rbegin()->first - _counts.begin()->first) / _bucketSeconds + 1;
    report["bucket_count"] = bucketCount;
    report["mean_per_bucket"] = static_cast<double>(_total) / static_cast<double>(bucketCount);
    report["min_per_bucket"] = std::cmp_less(_counts.size(), bucketCount) ? 0 : minCount;
    report["max_per_bucket"] = maxCount;
    return report;
}

// Assuming 'Statistics' is a namespace based on header file content not defining a Statistics class.
namespace Statistics {

    // Factory function to create statistic collectors based on configuration.
    // This function is responsible for instantiating the correct collector
    // based on the provided StatisticConfig.
    std::unique_ptr<IStatisticCollector> createCollector(const StatisticConfig& config) {
        switch (config.type) {
            case StatisticType::UNIQUE_MESSAGES:
                return std::make_unique<UniqueMessagesCollector>();
            case StatisticType::TOP_MESSAGES: {
                int topN = kDefaultTopN;
                if (config.params.count("top_n")) {
                    int parsedTopN = 0;
                    if (tryParseStrictPositiveInt(config.params.at("top_n"), parsedTopN)) {
                        topN = parsedTopN;
                    }
                }
                return std::make_unique<TopMessagesCollector>(topN);
            }
            case StatisticType::ENTRY_RATE:
                return std::make_unique<EntryRateCollector>();
            case StatisticType::LOG_LEVEL_COUNT:
                return std::make_unique<LogLevelCountCollector>();
            case StatisticType::FIELD_VALUE_COUNT: {
                if (!config.params.count("target_field")) {
                    // Error: target_field is required. Return nullptr to indicate failure.
                    return nullptr; 
                }
                const auto targetFieldOpt = normalizeTargetFieldName(config.params.at("target_field"));
                if (!targetFieldOpt) {
                    return nullptr;
                }
                const std::string targetField = *targetFieldOpt;
                if (targetField == "customFields" && config.params.count("custom_field_key")) {
                    std::string customFieldKey = config.params.at("custom_field_key");
                    trimInPlace(customFieldKey);
                    if (customFieldKey.empty()) {
                        return nullptr;
                    }
                    return std::make_unique<FieldValueCountCollector>(targetField, customFieldKey);
                } else {
                    if (targetField == "customFields") {
                        return nullptr;
                    }
                    return std::make_unique<FieldValueCountCollector>(targetField);
                }
            }
            case StatisticType::TOP_N_FIELD_VALUES: {
                if (!config.params.count("target_field") || !config.params.count("top_n")) {
                    // Error: target_field and top_n are required. Return nullptr.
                    return nullptr;
                }
                int topN = 0;
                if (!tryParseStrictPositiveInt(config.params.at("top_n"), topN)) {
                    return nullptr;
                }
                
                const auto targetFieldOpt = normalizeTargetFieldName(config.params.at("target_field"));
                if (!targetFieldOpt) {
                    return nullptr;
                }
                const std::string targetField = *targetFieldOpt;
                if (targetField == "customFields" && config.params.count("custom_field_key")) {
                    std::string customFieldKey = config.params.at("custom_field_key");
                    trimInPlace(customFieldKey);
                    if (customFieldKey.empty()) {
                        return nullptr;
                    }
                    return std::make_unique<TopNFieldValuesCollector>(topN, targetField, customFieldKey);
                } else {
                    if (targetField == "customFields") {
                        return nullptr;
                    }
                    return std::make_unique<TopNFieldValuesCollector>(topN, targetField);
                }
            }
            case StatisticType::TIME_BUCKET_HISTOGRAM: {
                int bucketSeconds = 60;
                if (config.params.count("bucket")) {
                    int parsed = 0;
                    if (tryParseStrictPositiveInt(config.params.at("bucket"), parsed)) {
                        bucketSeconds = parsed;
                    }
                }
                return std::make_unique<TimeBucketHistogramCollector>(bucketSeconds);
            }
            case StatisticType::PERCENTILE_STATS: {
                auto it = config.params.find("field");
                if (it == config.params.end()) return nullptr;
                std::string fieldName = it->second;
                trimInPlace(fieldName);
                if (fieldName.empty()) return nullptr;
                auto pIt = config.params.find("percentiles");
                if (pIt != config.params.end()) {
                    std::vector<double> percentiles;
                    if (parsePercentileList(pIt->second, percentiles)) {
                        return std::make_unique<PercentileStatsCollector>(std::move(fieldName), std::move(percentiles));
                    }
                    // Malformed percentiles fall back to the default set; validation
                    // (validateSettings) reports the error before this point.
                }
                return std::make_unique<PercentileStatsCollector>(std::move(fieldName));
            }
            case StatisticType::MOVING_AVERAGE_RATE: {
                int bucketSeconds = 60;
                if (config.params.count("bucket")) {
                    int parsed = 0;
                    if (tryParseStrictPositiveInt(config.params.at("bucket"), parsed)) {
                        bucketSeconds = parsed;
                    }
                }
                return std::make_unique<MovingAverageRateCollector>(bucketSeconds);
            }
            case StatisticType::FIND_GAPS: {
                long long thresholdMs = 1000;
                auto it = config.params.find("threshold_ms");
                if (it != config.params.end() && !it->second.empty()) {
                    long long parsed = 0;
                    const char* begin = it->second.data();
                    const char* end = begin + it->second.size();
                    auto [ptr, ec] = std::from_chars(begin, end, parsed);
                    if (ec == std::errc{} && ptr == end && parsed > 0) {
                        thresholdMs = parsed;
                    }
                }
                return std::make_unique<GapDetectorCollector>(thresholdMs);
            }
            case StatisticType::UNKNOWN:
            default:
                // Handle unknown statistic type. Return nullptr.
                return nullptr;
        }
    }

} // End of Statistics namespace
