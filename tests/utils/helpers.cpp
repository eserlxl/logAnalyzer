// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>
#include "core/CaseInsensitiveLess.h"
#include "utils/core.h"
#include "utils/ip_address.h"
#include "utils/string.h"
#include "utils/time.h"

#include <atomic>
#include <chrono>
#include <clocale>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <locale>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

namespace {

class ScopedTimezone {
public:
    explicit ScopedTimezone(const char* tz)
        : hadOld_(std::getenv("TZ") != nullptr),
          old_(hadOld_ ? std::getenv("TZ") : "") {
        setenv("TZ", tz, 1);
        tzset();
    }

    ~ScopedTimezone() {
        if (hadOld_) {
            setenv("TZ", old_.c_str(), 1);
        } else {
            unsetenv("TZ");
        }
        tzset();
    }

private:
    bool hadOld_;
    std::string old_;
};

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

std::chrono::system_clock::time_point makeUtc(int year, unsigned month, unsigned day, int hour, int minute, int second) {
    using namespace std::chrono;
    const sys_days ymd = year_month_day{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
    return ymd + hours{hour} + minutes{minute} + seconds{second};
}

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

TEST(UtilsHelpersTest, FormatZoneUsesRequestedZoneInsteadOfProcessZone) {
    ScopedTimezone tz("UTC");
    const auto tp = makeUtc(2023, 6, 15, 12, 0, 0);

    const auto* tokyo = std::chrono::locate_zone("Asia/Tokyo");
    const auto* ny = std::chrono::locate_zone("America/New_York");
    ASSERT_NE(tokyo, nullptr);
    ASSERT_NE(ny, nullptr);

    EXPECT_EQ(Utils::format_zone(tp, tokyo, "%Y-%m-%d %H:%M:%S %Z"), "2023-06-15 21:00:00 JST");
    EXPECT_EQ(Utils::format_zone(tp, ny, "%Y-%m-%d %H:%M:%S %Z"), "2023-06-15 08:00:00 EDT");
    EXPECT_EQ(Utils::format_zone(tp, ny, "%Y-%m-%d %H:%M:%S"), "2023-06-15 08:00:00");
    EXPECT_EQ(Utils::format_zone(tp, ny, "at %H h"), "at 08 h");
    EXPECT_EQ(Utils::format_zone(tp, ny, "no conversion"), "no conversion");
    EXPECT_EQ(Utils::format_zone(tp, ny, ""), "");
    EXPECT_EQ(Utils::format_zone(tp, ny, "{%Y-%m-%d}"), "{2023-06-15}");
    EXPECT_EQ(Utils::format_zone(tp, ny, "%Y{x}%m}{"), "2023{x}06}{");
    EXPECT_EQ(Utils::format_zone(tp, nullptr, "%Y-%m-%d"), "Invalid time zone");
}

TEST(UtilsHelpersTest, ConvertZonePreservesInstantAndValidatesZones) {
    const auto tp = makeUtc(2023, 6, 15, 12, 0, 0);
    const auto* ny = std::chrono::locate_zone("America/New_York");
    const auto* tokyo = std::chrono::locate_zone("Asia/Tokyo");
    ASSERT_NE(ny, nullptr);
    ASSERT_NE(tokyo, nullptr);

    EXPECT_EQ(Utils::convert_zone(tp, ny, tokyo), tp);
    EXPECT_EQ(Utils::convert_zone(tp, tokyo, ny), tp);
    EXPECT_THROW(Utils::convert_zone(tp, nullptr, tokyo), std::runtime_error);
    EXPECT_THROW(Utils::convert_zone(tp, ny, nullptr), std::runtime_error);
}

TEST(UtilsHelpersTest, ParseZoneHandlesZoneOffsetsAndRejectsTrailingText) {
    const auto expected = makeUtc(2023, 6, 15, 12, 0, 0);
    const auto* ny = std::chrono::locate_zone("America/New_York");
    const auto* tokyo = std::chrono::locate_zone("Asia/Tokyo");
    ASSERT_NE(ny, nullptr);
    ASSERT_NE(tokyo, nullptr);

    // Without %z, the given zone interprets the wall-clock time.
    EXPECT_EQ(Utils::parse_zone("2023-06-15 08:00:00", ny, "%Y-%m-%d %H:%M:%S"), expected);
    EXPECT_EQ(Utils::parse_zone("2023-06-15 21:00:00", tokyo, "%Y-%m-%d %H:%M:%S"), expected);

    // With %z, the explicit offset is used instead of the zone parameter.
    EXPECT_EQ(Utils::parse_zone("2023-06-15 14:00:00 +0200", ny, "%Y-%m-%d %H:%M:%S %z"), expected);
    EXPECT_EQ(Utils::parse_zone("2023-06-15 12:00:00 +0000", tokyo, "%Y-%m-%d %H:%M:%S %z"), expected);
    EXPECT_EQ(Utils::parse_zone("2023-06-15 07:00:00 -0500", tokyo, "%Y-%m-%d %H:%M:%S %z"), expected);

    // Trailing non-whitespace text must be rejected.
    EXPECT_THROW(Utils::parse_zone("2023-06-15 08:00:00 trailing", ny, "%Y-%m-%d %H:%M:%S"), std::runtime_error);
    EXPECT_THROW(Utils::parse_zone("2023-06-15 14:00:00 +0200 extra", ny, "%Y-%m-%d %H:%M:%S %z"), std::runtime_error);
    EXPECT_THROW(Utils::parse_zone("2023-06-15 08:00:00", nullptr, "%Y-%m-%d %H:%M:%S"), std::runtime_error);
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
    EXPECT_TRUE(v4Low->isIPv4());
    EXPECT_FALSE(v4Low->isIPv6());
    EXPECT_EQ(v4Low->toString(), "10.0.0.1");
    EXPECT_TRUE(v6Low->isIPv6());
    EXPECT_FALSE(v6Low->isIPv4());
    EXPECT_EQ(v6Low->toString(), "::1");
    Utils::IpAddress misfit = *v4Low;
    misfit.family = v6Low->family;
    EXPECT_EQ(misfit.toString(), "");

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

TEST(UtilsHelpersTest, HighResTimerStopBeforeStartAndDoubleStop) {
    Utils::HighResTimer timer;
    timer.stop();
    EXPECT_DOUBLE_EQ(timer.elapsedSeconds(), 0.0);
    EXPECT_DOUBLE_EQ(timer.elapsedNanoseconds(), 0.0);

    timer.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    timer.stop();
    const double firstElapsed = timer.elapsedNanoseconds();
    EXPECT_GT(firstElapsed, 0.0);

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    timer.stop();
    const double secondElapsed = timer.elapsedNanoseconds();
    EXPECT_DOUBLE_EQ(firstElapsed, secondElapsed);
}

TEST(UtilsHelpersTest, ParseErrorConversionsIncludeAllEnumerators) {
    EXPECT_EQ(Utils::parseErrorToString(ParseError::FILE_ERROR), "File Error");
    EXPECT_EQ(Utils::parseErrorToString(ParseError::SETTINGS_RESTORE_FAILED), "Settings Restore Failed");
    EXPECT_EQ(Utils::parseErrorToString(ParseError::CANCELLED), "Cancelled");

    EXPECT_EQ(Utils::stringToParseError("File Error"), ParseError::FILE_ERROR);
    EXPECT_EQ(Utils::stringToParseError("FILE_ERROR"), ParseError::FILE_ERROR);
    EXPECT_EQ(Utils::stringToParseError("Settings Restore Failed"), ParseError::SETTINGS_RESTORE_FAILED);
    EXPECT_EQ(Utils::stringToParseError("SETTINGS_RESTORE_FAILED"), ParseError::SETTINGS_RESTORE_FAILED);
    EXPECT_EQ(Utils::stringToParseError("Cancelled"), ParseError::CANCELLED);
    EXPECT_EQ(Utils::stringToParseError("cancelled"), ParseError::CANCELLED);

    for (ParseError err : {
             ParseError::SUCCESS,
             ParseError::PARTIAL_FAILURE,
             ParseError::UNKNOWN_ERROR,
             ParseError::INVALID_REGEX_PATTERN,
             ParseError::FILE_ERROR,
             ParseError::SETTINGS_RESTORE_FAILED,
             ParseError::CANCELLED}) {
        const std::string name = Utils::parseErrorToString(err);
        EXPECT_NE(name, "Unknown");
        EXPECT_EQ(Utils::stringToParseError(name), err);
    }
}

TEST(UtilsHelpersTest, FileExistsDoesNotThrowOnUnsearchableDirectory) {
    if (geteuid() == 0) {
        GTEST_SKIP() << "Root bypasses directory search permission checks";
    }

    static std::atomic<uint64_t> counter{0};
    const auto baseDir = std::filesystem::temp_directory_path() /
                         ("loganalyzer_fileexists_test_" + std::to_string(getpid()) + "_" +
                          std::to_string(counter.fetch_add(1)));
    const auto innerFile = baseDir / "secret.log";

    std::filesystem::create_directories(baseDir);
    {
        std::ofstream ofs(innerFile);
        ofs << "data\n";
    }
    ASSERT_TRUE(Utils::fileExists(innerFile.string()));
    ASSERT_FALSE(Utils::fileExists(baseDir.string()));

    struct PermissionCleanup {
        std::filesystem::path dir;
        ~PermissionCleanup() {
            chmod(dir.c_str(), 0700);
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } cleanup{baseDir};

    ASSERT_EQ(chmod(baseDir.c_str(), 0000), 0);
    bool existsResult = true;
    EXPECT_NO_THROW({ existsResult = Utils::fileExists(innerFile.string()); });
    EXPECT_FALSE(existsResult);
}

TEST(UtilsHelpersTest, SplitSinglePassHandlesAllEdgeCases) {
    EXPECT_EQ(Utils::split("", ','), (std::vector<std::string>{}));
    EXPECT_EQ(Utils::split("a,b,c", ','), (std::vector<std::string>{"a", "b", "c"}));
    EXPECT_EQ(Utils::split(",a,,b,", ','), (std::vector<std::string>{"", "a", "", "b", ""}));
    EXPECT_EQ(Utils::split(",a,,b,", ',', true), (std::vector<std::string>{"a", "b"}));
    EXPECT_EQ(Utils::split(",,,", ',', false), (std::vector<std::string>{"", "", "", ""}));
    EXPECT_EQ(Utils::split(",,,", ',', true), (std::vector<std::string>{}));
}
