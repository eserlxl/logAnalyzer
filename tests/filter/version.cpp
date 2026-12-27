// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "helper.h"
#include "filter/expression.h" // Added
#include "filter/condition.h" // Added
#include "filter/types.h" // Added
#include "filter/concrete_filters.h" // Added for filter types used in createExpr
#include "core/log/types.h" // Added for LogEntry and LogLevel
#include <chrono>

using namespace filter;

// --- Tests for VERSION type ---

TEST_F(FilterTestFixture, EvaluateVersionComparison) {
    auto entry_v100 = createLogEntry(LogLevel::INFO, "Version 1.0.0", "ver.log", {{"app_version", "1.0.0"}});
    auto entry_v110 = createLogEntry(LogLevel::INFO, "Version 1.1.0", "ver.log", {{"app_version", "1.1.0"}});
    auto entry_v110_patch = createLogEntry(LogLevel::INFO, "Version 1.1.0-patch", "ver.log", {{"app_version", "1.1.0-patch"}});
    auto entry_v200 = createLogEntry(LogLevel::INFO, "Version 2.0.0", "ver.log", {{"app_version", "2.0.0"}});
    auto entry_v_invalid = createLogEntry(LogLevel::INFO, "Invalid version", "ver.log", {{"app_version", "invalid-version"}});

    // EQUALS
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(entry_v100).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.1.0", FilterValueType::VERSION, true, "app_version").evaluate(entry_v100).value_or(true));

    // GREATER_THAN
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(entry_v110).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.1.0-patch", FilterValueType::VERSION, true, "app_version").evaluate(entry_v110).value_or(false)); // 1.1.0 is greater than 1.1.0-patch
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.1.0", FilterValueType::VERSION, true, "app_version").evaluate(entry_v200).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "2.0.0", FilterValueType::VERSION, true, "app_version").evaluate(entry_v200).value_or(true));

    // LESS_THAN_OR_EQUAL
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "1.1.0", FilterValueType::VERSION, true, "app_version").evaluate(entry_v100).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "1.1.0-patch", FilterValueType::VERSION, true, "app_version").evaluate(entry_v110_patch).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "2.0.0", FilterValueType::VERSION, true, "app_version").evaluate(entry_v200).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(entry_v110).value_or(true));

    // Test with invalid version strings (should fail comparison)
    ASSERT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(entry_v_invalid).has_value());
    ASSERT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "invalid-version", FilterValueType::VERSION, true, "app_version").evaluate(entry_v100).has_value());
}

TEST_F(FilterTestFixture, EvaluateVersionEquals) {
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0.1", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(true));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0.0-alpha", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-alpha"}})).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0.0-beta", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-alpha"}})).value_or(true));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0.0+build123", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0+build123"}})).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0.0+build456", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0+build123"}})).value_or(true)); // Build metadata is considered for strict equality
}

TEST_F(FilterTestFixture, EvaluateVersionNotEquals) {
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::NOT_EQUALS, "1.0.1", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::NOT_EQUALS, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(true));
}

TEST_F(FilterTestFixture, EvaluateVersionGreaterThan) {
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.1"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.0.0-alpha", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-beta"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.0.0-rc.1", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(false)); // Prerelease < no prerelease
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(true));
}

TEST_F(FilterTestFixture, EvaluateVersionLessThan) {
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "1.0.1", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "1.0.0-beta", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-alpha"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-rc.1"}})).value_or(false)); // Prerelease < no prerelease
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(true));
}

TEST_F(FilterTestFixture, EvaluateVersionGreaterThanOrEqual) {
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN_OR_EQUAL, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN_OR_EQUAL, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.1"}})).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN_OR_EQUAL, "1.0.1", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(true));
}

TEST_F(FilterTestFixture, EvaluateVersionLessThanOrEqual) {
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "1.0.1", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(false));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "1.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.1"}})).value_or(true));
}

TEST_F(FilterTestFixture, EvaluateVersionPrereleasePrecedence) {
    auto rc2 = createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-rc.2"}});
    auto beforeRc1 = createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN,
                                "1.0.0-rc.1", FilterValueType::VERSION, true, "app_version");
    EXPECT_FALSE(beforeRc1.evaluate(rc2).value_or(true));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "1.0.0-alpha.1", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-alpha"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.0.0-alpha", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-beta"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.0.0-rc.1", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0"}})).value_or(false)); // Prerelease < no prerelease
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.0.0-alpha.0.0", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-alpha.0.0.1"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "1.0.0-alpha.0.0.1", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-alpha.0.0"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "1.0.0-alpha", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-2"}})).value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.0.0-2", FilterValueType::VERSION, true, "app_version").evaluate(createLogEntry(LogLevel::INFO, "", "ver.log", {{"app_version", "1.0.0-alpha"}})).value_or(false));
}
TEST_F(FilterTestFixture, EvaluateVersionInvalidInput) {
    LogEntry entry = createLogEntry(LogLevel::INFO, "Version test", "ver.log", {{"version_field", "not-a-version"}});
    FilterCondition cond = createCondition(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0.0", FilterValueType::VERSION, true, "version_field");
    FilterExpression expr = FilterExpression::create(cond);
    EXPECT_FALSE(expr.evaluate(entry).has_value());

    LogEntry entry2 = createLogEntry(LogLevel::INFO, "Version test", "ver.log", {{"version_field", "1.0.0"}});
    cond = createCondition(LogEntryField::CUSTOM, FilterOperator::EQUALS, "not-a-version", FilterValueType::VERSION, true, "version_field");
    expr = FilterExpression::create(cond);
    EXPECT_FALSE(expr.evaluate(entry2).has_value());
}

TEST_F(FilterTestFixture, EvaluateVersionRejectsInvalidSemverForms) {
    auto checkInvalid = [&](const std::string& rawVersion) {
        LogEntry entry = createLogEntry(LogLevel::INFO, "Version test", "ver.log", {{"version_field", rawVersion}});
        FilterCondition cond = createCondition(
            LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.0.0",
            FilterValueType::VERSION, true, "version_field");
        FilterExpression expr = FilterExpression::create(cond);
        EXPECT_FALSE(expr.evaluate(entry).has_value()) << rawVersion;
    };

    checkInvalid("01.2.3");          // Leading zero in major
    checkInvalid("1.02.3");          // Leading zero in minor
    checkInvalid("1.2.03");          // Leading zero in patch
    checkInvalid("1.2.3-alpha..1");  // Empty prerelease identifier
    checkInvalid("1.2.3-alpha.");    // Trailing prerelease separator
    checkInvalid("1.2.3+build..7");  // Empty build identifier
    checkInvalid("1.2.3+build.");    // Trailing build separator
    checkInvalid("1.2.3-ä");         // Non-ASCII identifier char
}

TEST_F(FilterTestFixture, LongPrereleaseIdentifiersScaleLinearly) {
    using Clock = std::chrono::steady_clock;
    for (int count : {10, 100, 1000, 40000}) {
        std::string version = "1.0.0-";
        for (int i = 0; i < count; ++i) version += "abc.";
        version += "123456789012345678!";

        auto fastest = Clock::duration::max();
        for (int attempt = 0; attempt < 3; ++attempt) {
            const auto start = Clock::now();
            const auto parsed = Utils::parseSemanticVersion(version);
            fastest = std::min(fastest, Clock::now() - start);
            EXPECT_FALSE(parsed);
        }
        ASSERT_LT(fastest, std::chrono::milliseconds(250)) << version.size();
        version.back() = '.';
        EXPECT_FALSE(Utils::parseSemanticVersion(version + "01"));
        version += "01A-.0+001.-";
        const auto parsed = Utils::parseSemanticVersion(version);
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->toString(), version);
    }
}

TEST_F(FilterTestFixture, LargeVersionComponentsPreserveDigitsAndSyntax) {
    const std::string text = "4294967296.18446744073709551616.20261226123456-rc.1+build.007";
    const auto version = Utils::parseSemanticVersion(text);
    ASSERT_TRUE(version);
    EXPECT_EQ(version->toString(), text);
    EXPECT_EQ(Utils::parseSemanticVersion(version->toString()), version);
    EXPECT_NE(*version, Utils::SemanticVersion(0, 0, 0, "rc.1", "build.007"));
    EXPECT_FALSE(Utils::parseSemanticVersion("1.0.04294967296"));
    EXPECT_FALSE(Utils::parseSemanticVersion("4294967296.1.0-01"));
    const Utils::SemanticVersion small(1, 2, 3, "rc.1", "build.007");
    EXPECT_EQ(Utils::parseSemanticVersion("1.2.3-rc.1+build.007"), small);
    EXPECT_EQ(small.toString(), "1.2.3-rc.1+build.007");
}

TEST_F(FilterTestFixture, ExplicitVersionOrdersLargeComponentsNumerically) {
    testVersionComparison("1.0.4294967296", "1.0.4294967295", FilterOperator::GREATER_THAN, true);
    testVersionComparison("1.0.9", "1.0.4294967296", FilterOperator::LESS_THAN, true);
    testVersionComparison("9999999999.9.9", "10000000000.0.0", FilterOperator::LESS_THAN, true);
    testVersionComparison("1.18446744073709551617.0", "1.18446744073709551616.9", FilterOperator::GREATER_THAN, true);
    testVersionComparison("1.0.4294967296", "1.0.4294967297", FilterOperator::EQUALS, false);
    testVersionComparison("1.0.4294967296-rc.1", "1.0.4294967296", FilterOperator::LESS_THAN, true);
    testVersionComparison("1.0.4294967296+a", "1.0.4294967296+b", FilterOperator::LESS_THAN, false);
    testVersionComparison("1.0.4294967296+a", "1.0.4294967296+b", FilterOperator::GREATER_THAN_OR_EQUAL, true);
    testVersionComparison("1.0.4294967296+a", "1.0.4294967296+b", FilterOperator::EQUALS, false);
}

TEST_F(FilterTestFixture, EvaluateVersionComparesLargeNumericPrereleaseIdentifiersSafely) {
    // SemVer numeric prerelease identifiers compare numerically even when they exceed
    // native integer widths.
    auto huge = createLogEntry(
        LogLevel::INFO, "Version huge", "ver.log",
        {{"app_version", "1.0.0-18446744073709551616"}});

    auto tiny = createLogEntry(
        LogLevel::INFO, "Version tiny", "ver.log",
        {{"app_version", "1.0.0-2"}});

    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.0.0-2",
                           FilterValueType::VERSION, true, "app_version")
                    .evaluate(huge)
                    .value_or(false));

    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "1.0.0-18446744073709551616",
                           FilterValueType::VERSION, true, "app_version")
                    .evaluate(tiny)
                    .value_or(false));
}

TEST_F(FilterTestFixture, EvaluateVersionOrderingIgnoresBuildMetadata) {
    auto build123 = createLogEntry(
        LogLevel::INFO, "Build 123", "ver.log", {{"app_version", "1.2.3+build123"}});
    auto build456 = createLogEntry(
        LogLevel::INFO, "Build 456", "ver.log", {{"app_version", "1.2.3+build456"}});

    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN, "1.2.3+build456",
                            FilterValueType::VERSION, true, "app_version")
                     .evaluate(build123)
                     .value_or(true));
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN, "1.2.3+build456",
                            FilterValueType::VERSION, true, "app_version")
                     .evaluate(build123)
                     .value_or(true));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN_OR_EQUAL, "1.2.3+build456",
                           FilterValueType::VERSION, true, "app_version")
                    .evaluate(build123)
                    .value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "1.2.3+build456",
                           FilterValueType::VERSION, true, "app_version")
                    .evaluate(build123)
                    .value_or(false));

    // Strict equality remains build-sensitive by project behavior.
    EXPECT_FALSE(createExpr(LogEntryField::CUSTOM, FilterOperator::EQUALS, "1.2.3+build456",
                            FilterValueType::VERSION, true, "app_version")
                     .evaluate(build123)
                     .value_or(true));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::NOT_EQUALS, "1.2.3+build456",
                           FilterValueType::VERSION, true, "app_version")
                    .evaluate(build123)
                    .value_or(false));

    // Symmetry check for opposite entry.
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::LESS_THAN_OR_EQUAL, "1.2.3+build123",
                           FilterValueType::VERSION, true, "app_version")
                    .evaluate(build456)
                    .value_or(false));
    EXPECT_TRUE(createExpr(LogEntryField::CUSTOM, FilterOperator::GREATER_THAN_OR_EQUAL, "1.2.3+build123",
                           FilterValueType::VERSION, true, "app_version")
                    .evaluate(build456)
                    .value_or(false));
}
