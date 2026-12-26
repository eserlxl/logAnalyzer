// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "utils/version.h"
#include "utils/string.h" // For Utils::split
#include <regex>
#include <charconv> // For std::from_chars in C++17
#include <cctype>

namespace Utils {

static bool parseComponent(std::string digits, unsigned int& value, std::string& large) {
    const auto end = digits.data() + digits.size();
    const auto [ptr, ec] = std::from_chars(digits.data(), end, value);
    if (ptr != end) return false;
    if (ec == std::errc::result_out_of_range) {
        large = std::move(digits);
        return true;
    }
    return ec == std::errc{};
}

static int compareDigits(const std::string& a, const std::string& b) {
    if (a.size() < b.size()) return -1;
    if (a.size() > b.size()) return 1;
    return a.compare(b);
}

// Helper for comparing prerelease identifiers
static int comparePrerelease(const std::string& pr1, const std::string& pr2) {
    if (pr1.empty() && pr2.empty()) return 0;
    if (pr1.empty()) return 1; // No prerelease is greater than prerelease
    if (pr2.empty()) return -1; // Prerelease is less than no prerelease

    auto split1 = Utils::split(pr1, '.');
    auto split2 = Utils::split(pr2, '.');

    for (size_t i = 0; i < std::min(split1.size(), split2.size()); ++i) {
        // Numeric identifiers have lower precedence than non-numeric
        bool isNum1 = std::all_of(split1[i].begin(), split1[i].end(), [](unsigned char c) {
            return std::isdigit(c) != 0;
        });
        bool isNum2 = std::all_of(split2[i].begin(), split2[i].end(), [](unsigned char c) {
            return std::isdigit(c) != 0;
        });

        if (isNum1 && isNum2) {
            if (int cmp = compareDigits(split1[i], split2[i])) return cmp;
        } else if (isNum1) { // num1 is numeric, num2 is not (numeric is lower)
            return -1;
        } else if (isNum2) { // num2 is numeric, num1 is not (numeric is lower)
            return 1;
        } else { // Both are non-numeric strings
            int cmp = split1[i].compare(split2[i]);
            if (cmp < 0) return -1;
            if (cmp > 0) return 1;
        }
    }

    if (split1.size() < split2.size()) return -1; // Shorter prerelease has lower precedence
    if (split1.size() > split2.size()) return 1;

    return 0; // Equal
}

// Comparison operators
bool SemanticVersion::operator!=(const SemanticVersion& other) const {
    return !(*this == other);
}

bool SemanticVersion::operator<(const SemanticVersion& other) const {
    if (int cmp = compareDigits(largeMajor, other.largeMajor)) return cmp < 0;
    if (major != other.major) return major < other.major;

    if (int cmp = compareDigits(largeMinor, other.largeMinor)) return cmp < 0;
    if (minor != other.minor) return minor < other.minor;

    if (int cmp = compareDigits(largePatch, other.largePatch)) return cmp < 0;
    if (patch != other.patch) return patch < other.patch;

    return comparePrerelease(prerelease, other.prerelease) < 0;
}

bool SemanticVersion::operator<=(const SemanticVersion& other) const {
    // <= for precedence must ignore build metadata; derive from strict ordering only.
    return !(other < *this);
}

bool SemanticVersion::operator>(const SemanticVersion& other) const {
    return other < *this;
}

bool SemanticVersion::operator>=(const SemanticVersion& other) const {
    return !(*this < other);
}

// Utility function to convert to string
std::string SemanticVersion::toString() const {
    std::string s = largeMajor.empty() ? std::to_string(major) : largeMajor;
    s += "." + (largeMinor.empty() ? std::to_string(minor) : largeMinor);
    s += "." + (largePatch.empty() ? std::to_string(patch) : largePatch);
    if (!prerelease.empty()) {
        s += "-" + prerelease;
    }
    if (!build.empty()) {
        s += "+" + build;
    }
    return s;
}

std::optional<SemanticVersion> parseSemanticVersion(const std::string& versionStr) {
    if (versionStr.empty() || !std::isdigit(static_cast<unsigned char>(versionStr.front()))) {
        return std::nullopt;
    }
    const size_t firstDot = versionStr.find('.');
    if (firstDot == std::string::npos || versionStr.find('.', firstDot + 1) == std::string::npos) {
        return std::nullopt;
    }

    // Strict SemVer 2.0.0 regex:
    // - Major/minor/patch: no leading zeros unless the number is exactly zero.
    // - Prerelease identifiers: dot-separated, non-empty, [0-9A-Za-z-], numeric identifiers
    //   cannot include leading zeros unless equal to "0".
    // - Build identifiers: dot-separated, non-empty, [0-9A-Za-z-].
    static const std::regex semverRegex(
        R"(^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-((?:0|[1-9]\d*|[0-9A-Za-z-]*[A-Za-z-][0-9A-Za-z-]*)(?:\.(?:0|[1-9]\d*|[0-9A-Za-z-]*[A-Za-z-][0-9A-Za-z-]*))*))?(?:\+([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?$)"
    );

    std::smatch matches;
    if (!std::regex_match(versionStr, matches, semverRegex)) return std::nullopt;

    SemanticVersion sv;
    if (!parseComponent(matches[1].str(), sv.major, sv.largeMajor) ||
        !parseComponent(matches[2].str(), sv.minor, sv.largeMinor) ||
        !parseComponent(matches[3].str(), sv.patch, sv.largePatch)) {
        return std::nullopt;
    }
    sv.prerelease = matches[4].str();
    sv.build = matches[5].str();
    return sv;
}

} // namespace Utils
