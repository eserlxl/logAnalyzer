// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "core/CaseInsensitiveLess.h"
#include "utils/core.h"
#include "utils/ip_address.h"
#include "utils/string.h"

#include <clocale>
#include <locale>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

class ScopedGlobalLocale {
public:
    explicit ScopedGlobalLocale(const std::locale& loc) : previous_(std::locale::global(loc)) {}
    ~ScopedGlobalLocale() { std::locale::global(previous_); }

private:
    std::locale previous_;
};

// Simulates a locale (such as Turkish) where ASCII 'I' does not lower to 'i'.
class AlternateCaseCtype : public std::ctype<char> {
protected:
    char do_tolower(char c) const override {
        if (c == 'I') {
            return 'x';
        }
        return std::ctype<char>::do_tolower(c);
    }

    const char* do_tolower(char* low, const char* high) const override {
        for (; low != high; ++low) {
            *low = do_tolower(*low);
        }
        return high;
    }
};

} // namespace

// Kept first so a comparator that snapshots std::locale::global on first use is caught.
TEST(UtilsHelpersTest, CaseInsensitiveLessIgnoresGlobalLocaleCaseRules) {
    std::locale customLocale(std::locale::classic(), new AlternateCaseCtype());
    ScopedGlobalLocale guard(customLocale);

    LogAnalyzerInternal::CaseInsensitiveLess less;
    EXPECT_FALSE(less("INFO", "info"));
    EXPECT_FALSE(less("info", "INFO"));

    std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> levels;
    levels["INFO"] = LogLevel::INFO;
    ASSERT_TRUE(levels.contains("info"));
    EXPECT_EQ(levels.at("info"), LogLevel::INFO);

    // High-bit bytes are ordered as unsigned char rather than signed char.
    const std::string asciiZ = "z";
    const std::string highByte(1, static_cast<char>(0xFF));
    EXPECT_TRUE(less(asciiZ, highByte));
    EXPECT_FALSE(less(highByte, asciiZ));
}

TEST(UtilsHelpersTest, FractionalSizesIgnoreDecimalCommaLocale) {
    const std::string previous = std::setlocale(LC_ALL, nullptr);
    if (!std::setlocale(LC_ALL, "tr_TR.UTF-8")) {
        GTEST_SKIP() << "tr_TR.UTF-8 is unavailable";
    }
    const auto size = Utils::parseHumanReadableSize("1.5MB");
    const auto comma = Utils::parseHumanReadableSize("1,5MB");
    std::setlocale(LC_ALL, previous.c_str());

    ASSERT_TRUE(size);
    EXPECT_EQ(*size, 1572864u);
    EXPECT_FALSE(comma);
}

TEST(UtilsHelpersTest, IpAddressAllComparisonOperatorsAndSetKey) {
    const Utils::IpAddress def1;
    const Utils::IpAddress def2;
    const auto v4Zero = Utils::parseIpAddress("0.0.0.0");
    const auto v4Low = Utils::parseIpAddress("10.0.0.1");
    const auto v4High = Utils::parseIpAddress("192.168.1.1");
    const auto v6Low = Utils::parseIpAddress("::1");
    const auto v6High = Utils::parseIpAddress("2001:db8::1");
    ASSERT_TRUE(v4Zero && v4Low && v4High && v6Low && v6High);

    // Default addresses are equal to themselves and each other.
    EXPECT_TRUE(def1 == def1);
    EXPECT_TRUE(def1 == def2);
    EXPECT_FALSE(def1 != def2);
    EXPECT_FALSE(def1 < def2);
    EXPECT_TRUE(def1 <= def2);
    EXPECT_FALSE(def1 > def2);
    EXPECT_TRUE(def1 >= def2);

    // Ordered sequence: default < IPv4 zero < IPv4 low < IPv4 high < IPv6 low < IPv6 high.
    const std::vector<Utils::IpAddress> ordered = {def1, *v4Zero, *v4Low, *v4High, *v6Low, *v6High};
    for (size_t i = 0; i < ordered.size(); ++i) {
        for (size_t j = 0; j < ordered.size(); ++j) {
            const auto& a = ordered[i];
            const auto& b = ordered[j];
            EXPECT_EQ(a == b, i == j) << "i=" << i << " j=" << j;
            EXPECT_EQ(a != b, i != j) << "i=" << i << " j=" << j;
            EXPECT_EQ(a < b, i < j) << "i=" << i << " j=" << j;
            EXPECT_EQ(a <= b, i <= j) << "i=" << i << " j=" << j;
            EXPECT_EQ(a > b, i > j) << "i=" << i << " j=" << j;
            EXPECT_EQ(a >= b, i >= j) << "i=" << i << " j=" << j;
        }
    }

    // Strict weak ordering works with std::set, deduplicating default and parsed addresses.
    std::set<Utils::IpAddress> ipSet = {*v6High, def1, *v4High, *v6Low, def2, *v4Low, *v4Zero, *v4High};
    ASSERT_EQ(ipSet.size(), 6u);
    const std::vector<Utils::IpAddress> fromSet(ipSet.begin(), ipSet.end());
    EXPECT_EQ(fromSet, ordered);
}

TEST(UtilsHelpersTest, SplitSinglePassHandlesAllEdgeCases) {
    EXPECT_EQ(Utils::split("", ','), (std::vector<std::string>{}));
    EXPECT_EQ(Utils::split("a,b,c", ','), (std::vector<std::string>{"a", "b", "c"}));
    EXPECT_EQ(Utils::split(",a,,b,", ','), (std::vector<std::string>{"", "a", "", "b", ""}));
    EXPECT_EQ(Utils::split(",a,,b,", ',', true), (std::vector<std::string>{"a", "b"}));
    EXPECT_EQ(Utils::split(",,,", ',', false), (std::vector<std::string>{"", "", "", ""}));
    EXPECT_EQ(Utils::split(",,,", ',', true), (std::vector<std::string>{}));
}
