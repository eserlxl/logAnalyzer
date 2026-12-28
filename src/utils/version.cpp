// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/version.h"
#include "utils/string.h" // For Utils::split
#include <algorithm>
#include <charconv>
#include <cctype>
#include <string_view>

namespace Utils {

static bool parseComponent(std::string_view& text, unsigned int& value, std::string& large) {
    const auto begin = text.data();
    const auto [ptr, ec] = std::from_chars(begin, begin + text.size(), value);
    if (ptr == begin || (ptr - begin > 1 && *begin == '0')) return false;
    if (ec == std::errc::result_out_of_range) {
        large.assign(begin, ptr);
    } else if (ec != std::errc{}) {
        return false;
    }
    text.remove_prefix(ptr - begin);
    return true;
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
    std::string_view text = versionStr;
    const auto consume = [&](char c) {
        if (!text.starts_with(c)) return false;
        text.remove_prefix(1);
        return true;
    };

    SemanticVersion sv;
    if (!parseComponent(text, sv.major, sv.largeMajor) || !consume('.') ||
        !parseComponent(text, sv.minor, sv.largeMinor) || !consume('.') ||
        !parseComponent(text, sv.patch, sv.largePatch)) {
        return std::nullopt;
    }

    const auto parseIdentifiers = [&](char prefix, std::string& identifiers) {
        if (!consume(prefix)) return true;
        const auto start = text.data();
        do {
            const auto token = text.data();
            bool numeric = true;
            while (!text.empty()) {
                const char c = text.front();
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-') {
                    numeric = false;
                } else if (c < '0' || c > '9') {
                    break;
                }
                text.remove_prefix(1);
            }
            if (text.data() == token) return false;
            if (prefix == '-' && numeric && text.data() - token > 1 && *token == '0') return false;
        } while (consume('.'));
        identifiers.assign(start, text.data());
        return true;
    };

    if (!parseIdentifiers('-', sv.prerelease) || !parseIdentifiers('+', sv.build) || !text.empty()) {
        return std::nullopt;
    }
    return sv;
}

} // namespace Utils
