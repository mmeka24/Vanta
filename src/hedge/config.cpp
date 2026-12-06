#include "vanta/hedge/config.hpp"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <string>

#include "vanta/alpaca/broker.hpp"
#include "vanta/alpaca/quote.hpp"
#include "vanta/hedge/decision.hpp"
#include "vanta/utc_time.hpp"

namespace vanta {

namespace {

std::optional<std::string> present(const EnvironmentLookup& lookup, std::string_view name) {
    std::optional<std::string> value = lookup(name);
    if (!value || value->empty()) {
        return std::nullopt;
    }
    return value;
}

[[noreturn]] void invalid(std::string_view name, std::string_view rule) {
    throw std::runtime_error(std::string(name) + " " + std::string(rule));
}

std::optional<int> parseWholeNumber(const std::string& text) {
    int value = 0;
    const char* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc() || result.ptr != end) {
        return std::nullopt;
    }
    return value;
}

}  // namespace

std::optional<std::int64_t> parseDollarsToTicks(std::string_view text) {
    std::size_t pos = 0;
    std::int64_t whole = 0;
    std::size_t whole_digits = 0;
    while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
        whole = whole * 10 + (text[pos] - '0');
        ++whole_digits;
        ++pos;
        if (whole_digits > 9) {
            return std::nullopt;  // far above any share price
        }
    }
    if (whole_digits == 0) {
        return std::nullopt;
    }

    std::int64_t fraction = 0;
    std::size_t fraction_digits = 0;
    if (pos < text.size() && text[pos] == '.') {
        ++pos;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
            if (fraction_digits == 4) {
                return std::nullopt;  // finer than a tick
            }
            fraction = fraction * 10 + (text[pos] - '0');
            ++fraction_digits;
            ++pos;
        }
        if (fraction_digits == 0) {
            return std::nullopt;  // "5." has nothing after the dot
        }
    }
    if (pos != text.size()) {
        return std::nullopt;
    }

    for (; fraction_digits < 4; ++fraction_digits) {
        fraction *= 10;
    }
    const std::int64_t ticks = whole * kTicksPerDollar + fraction;
    if (ticks <= 0) {
        return std::nullopt;
    }
    return ticks;
}

bool hedgeRequested(const EnvironmentLookup& lookup) {
    return present(lookup, "VANTA_STRIKE").has_value();
}

HedgeConfig loadHedgeConfig(const EnvironmentLookup& lookup) {
    HedgeConfig config;

    const auto strike = present(lookup, "VANTA_STRIKE");
    if (!strike) {
        throw std::runtime_error("missing required environment variable: VANTA_STRIKE");
    }
    const auto strike_ticks = parseDollarsToTicks(*strike);
    if (!strike_ticks) {
        invalid("VANTA_STRIKE", "must be a positive dollar amount with at most 4 decimals");
    }
    config.strike_ticks = *strike_ticks;

    const auto expiration = present(lookup, "VANTA_EXPIRATION");
    if (!expiration) {
        throw std::runtime_error("missing required environment variable: VANTA_EXPIRATION");
    }
    const auto expiration_ns = parseUtcTimestamp(*expiration);
    if (!expiration_ns) {
        invalid("VANTA_EXPIRATION", "must be a UTC time like 2026-12-18T21:00:00Z");
    }
    config.expiration_ns = *expiration_ns;

    if (const auto contracts = present(lookup, "VANTA_CONTRACTS")) {
        const auto value = parseWholeNumber(*contracts);
        if (!value || *value < 1 || *value > 1000) {
            invalid("VANTA_CONTRACTS", "must be a whole number from 1 to 1000");
        }
        config.contracts = *value;
    }

    if (const auto volatility = present(lookup, "VANTA_VOLATILITY")) {
        char* end = nullptr;
        const double value = std::strtod(volatility->c_str(), &end);
        if (end != volatility->c_str() + volatility->size() || !std::isfinite(value) ||
            value <= 0.0 || value > 5.0) {
            invalid("VANTA_VOLATILITY", "must be a number above 0 and at most 5");
        }
        config.volatility = value;
    }

    if (const auto age = present(lookup, "VANTA_MAX_QUOTE_AGE_SECONDS")) {
        const auto value = parseWholeNumber(*age);
        if (!value || *value < 1 || *value > 3600) {
            invalid("VANTA_MAX_QUOTE_AGE_SECONDS", "must be a whole number from 1 to 3600");
        }
        config.max_quote_age_ns = static_cast<std::int64_t>(*value) * 1'000'000'000;
    }

    if (const auto band = present(lookup, "VANTA_BAND_SHARES")) {
        const auto value = parseWholeNumber(*band);
        if (!value || *value < 0 || *value > 10000) {
            invalid("VANTA_BAND_SHARES", "must be a whole number from 0 to 10000");
        }
        config.band_shares = *value;
    }

    // The default limits allow one full hedge: 100 shares per contract.
    config.max_order_shares = static_cast<std::int64_t>(config.contracts) * kSharesPerContract;
    config.max_position_shares = config.max_order_shares;
    if (const auto limit = present(lookup, "VANTA_MAX_ORDER_SHARES")) {
        const auto value = parseWholeNumber(*limit);
        if (!value || *value < 1 || *value > 1'000'000) {
            invalid("VANTA_MAX_ORDER_SHARES", "must be a whole number from 1 to 1000000");
        }
        config.max_order_shares = *value;
    }
    if (const auto limit = present(lookup, "VANTA_MAX_POSITION_SHARES")) {
        const auto value = parseWholeNumber(*limit);
        if (!value || *value < 1 || *value > 1'000'000) {
            invalid("VANTA_MAX_POSITION_SHARES", "must be a whole number from 1 to 1000000");
        }
        config.max_position_shares = *value;
    }

    if (const auto enabled = present(lookup, "VANTA_ORDERS_ENABLED")) {
        if (*enabled == "true") {
            config.orders_enabled = true;
        } else if (*enabled == "false") {
            config.orders_enabled = false;
        } else {
            invalid("VANTA_ORDERS_ENABLED", "must be exactly true or false");
        }
    }
    if (const auto url = present(lookup, "VANTA_ALPACA_TRADING_URL")) {
        if (!isPaperBaseUrl(*url)) {
            invalid("VANTA_ALPACA_TRADING_URL", "must be the Alpaca paper endpoint");
        }
        config.trading_url = *url;
    }

    return config;
}

}  // namespace vanta
