#include <catch2/catch_test_macros.hpp>

#include "manual_clock.hpp"
#include "vanta/clock.hpp"
#include "vanta/utc_time.hpp"

using vanta::parseUtcTimestamp;

// Expected values were computed independently with Python's datetime.
TEST_CASE("timestamps parse to nanoseconds since the epoch", "[time]") {
    CHECK(parseUtcTimestamp("1970-01-01T00:00:00Z") == 0);
    CHECK(parseUtcTimestamp("2000-01-01T00:00:00Z") == 946'684'800'000'000'000);
    CHECK(parseUtcTimestamp("2026-12-05T14:30:00.5Z") == 1'796'481'000'500'000'000);
    CHECK(parseUtcTimestamp("2026-12-05T14:30:00.123456789Z") == 1'796'481'000'123'456'789);
}

TEST_CASE("leap days are real only in leap years", "[time]") {
    CHECK(parseUtcTimestamp("2024-02-29T12:00:00Z") == 1'709'208'000'000'000'000);
    CHECK_FALSE(parseUtcTimestamp("2026-02-29T12:00:00Z"));
    CHECK_FALSE(parseUtcTimestamp("2100-02-29T12:00:00Z"));  // 2100 is not a leap year
    CHECK(parseUtcTimestamp("2000-02-29T00:00:00Z"));        // 2000 is
}

TEST_CASE("one second of fraction digits is scaled correctly", "[time]") {
    const auto whole = parseUtcTimestamp("2026-12-05T14:30:00Z");
    REQUIRE(whole);
    CHECK(parseUtcTimestamp("2026-12-05T14:30:00.1Z") == *whole + 100'000'000);
    CHECK(parseUtcTimestamp("2026-12-05T14:30:00.000000001Z") == *whole + 1);
}

TEST_CASE("bad timestamps are rejected", "[time]") {
    for (const char* text :
         {"", "2026-12-05", "2026-12-05T14:30:00", "2026-12-05T14:30:00+00:00",
          "2026-12-05 14:30:00Z", "2026-13-05T14:30:00Z", "2026-00-05T14:30:00Z",
          "2026-12-32T14:30:00Z", "2026-12-05T24:30:00Z", "2026-12-05T14:60:00Z",
          "2026-12-05T14:30:60Z", "2026-12-05T14:30:00.Z", "2026-12-05T14:30:00.1234567890Z",
          "2026-12-05T14:30:00Zjunk", "1969-12-31T23:59:59Z", "2201-01-01T00:00:00Z",
          "20x6-12-05T14:30:00Z"}) {
        CAPTURE(text);
        CHECK_FALSE(parseUtcTimestamp(text));
    }
}

TEST_CASE("the manual clock only moves when told to", "[time][clock]") {
    ManualClock clock(100);
    CHECK(clock.nowNanos() == 100);
    clock.advance(50);
    CHECK(clock.nowNanos() == 150);
    clock.set(7);
    CHECK(clock.nowNanos() == 7);
}

TEST_CASE("the system clock is after the year 2020", "[time][clock]") {
    // 2020-01-01T00:00:00Z
    CHECK(vanta::systemClock().nowNanos() > 1'577'836'800'000'000'000);
}
