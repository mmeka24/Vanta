#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace vanta {

namespace detail {

constexpr bool isLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

constexpr int daysInMonth(int year, int month) {
    constexpr std::array<int, 12> kDays{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return month == 2 && isLeapYear(year) ? 29 : kDays[static_cast<std::size_t>(month - 1)];
}

// Days from 1970-01-01 to the given date (civil calendar, proleptic Gregorian).
constexpr std::int64_t daysSinceEpoch(int year, int month, int day) {
    const int y = month <= 2 ? year - 1 : year;
    const int era = y / 400;  // years are always positive here
    const int year_of_era = y - era * 400;
    const int month_from_march = month > 2 ? month - 3 : month + 9;
    const int day_of_year = (153 * month_from_march + 2) / 5 + day - 1;
    const int day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return static_cast<std::int64_t>(era) * 146097 + day_of_era - 719468;
}

// Reads exactly `count` digits starting at `pos`. Moves `pos` past them.
inline std::optional<int> readDigits(std::string_view text, std::size_t& pos, std::size_t count) {
    if (pos + count > text.size()) {
        return std::nullopt;
    }
    int value = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const char c = text[pos + i];
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        value = value * 10 + (c - '0');
    }
    pos += count;
    return value;
}

inline bool readChar(std::string_view text, std::size_t& pos, char expected) {
    if (pos >= text.size() || text[pos] != expected) {
        return false;
    }
    ++pos;
    return true;
}

}  // namespace detail

// Parses "YYYY-MM-DDTHH:MM:SS[.fraction]Z" (UTC, up to 9 fraction digits) into
// nanoseconds since the Unix epoch. Anything else, including other time zones,
// real calendar mistakes like February 30, and years outside 1970-2200, gives
// nullopt. This is the format Alpaca uses for its quote timestamps.
inline std::optional<std::int64_t> parseUtcTimestamp(std::string_view text) {
    std::size_t pos = 0;
    const auto year = detail::readDigits(text, pos, 4);
    if (!year || !detail::readChar(text, pos, '-')) {
        return std::nullopt;
    }
    const auto month = detail::readDigits(text, pos, 2);
    if (!month || !detail::readChar(text, pos, '-')) {
        return std::nullopt;
    }
    const auto day = detail::readDigits(text, pos, 2);
    if (!day || !detail::readChar(text, pos, 'T')) {
        return std::nullopt;
    }
    const auto hour = detail::readDigits(text, pos, 2);
    if (!hour || !detail::readChar(text, pos, ':')) {
        return std::nullopt;
    }
    const auto minute = detail::readDigits(text, pos, 2);
    if (!minute || !detail::readChar(text, pos, ':')) {
        return std::nullopt;
    }
    const auto second = detail::readDigits(text, pos, 2);
    if (!second) {
        return std::nullopt;
    }

    std::int64_t fraction_ns = 0;
    if (detail::readChar(text, pos, '.')) {
        std::size_t digits = 0;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
            if (digits == 9) {
                return std::nullopt;  // finer than a nanosecond
            }
            fraction_ns = fraction_ns * 10 + (text[pos] - '0');
            ++digits;
            ++pos;
        }
        if (digits == 0) {
            return std::nullopt;
        }
        for (; digits < 9; ++digits) {
            fraction_ns *= 10;
        }
    }
    if (!detail::readChar(text, pos, 'Z') || pos != text.size()) {
        return std::nullopt;
    }

    if (*year < 1970 || *year > 2200 || *month < 1 || *month > 12 || *day < 1 ||
        *day > detail::daysInMonth(*year, *month) || *hour > 23 || *minute > 59 || *second > 59) {
        return std::nullopt;
    }

    const std::int64_t days = detail::daysSinceEpoch(*year, *month, *day);
    const std::int64_t seconds = days * 86400 + *hour * 3600 + *minute * 60 + *second;
    return seconds * 1'000'000'000 + fraction_ns;
}

}  // namespace vanta
