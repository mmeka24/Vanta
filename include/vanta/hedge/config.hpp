#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "vanta/alpaca/config.hpp"

namespace vanta {

// The one hypothetical short call the hedger watches in a run. The ticker comes
// from AlpacaConfig, so there is a single place that says which stock this is.
struct HedgeConfig {
    std::int64_t strike_ticks = 0;                  // 1/10,000 dollar
    std::int64_t expiration_ns = 0;                 // nanoseconds since the Unix epoch (UTC)
    int contracts = 1;                              // one contract covers 100 shares
    double volatility = 0.30;                       // annualized, used to price and hedge
    std::int64_t max_quote_age_ns = 5'000'000'000;  // older quotes are stale
    std::int64_t band_shares = 5;  // a gap this size or smaller is not worth trading

    // Orders. Off unless asked for, and only ever to the Alpaca paper account.
    bool orders_enabled = false;
    std::int64_t max_order_shares = 100;     // largest single order
    std::int64_t max_position_shares = 100;  // most shares held at once
    std::string trading_url = "https://paper-api.alpaca.markets";
};

// True if the environment asks for the hedger (VANTA_STRIKE is set). Without it
// the program only records.
bool hedgeRequested(const EnvironmentLookup& lookup);

// Reads the hedge settings:
//   VANTA_STRIKE                  required, dollars with up to 4 decimals, e.g. 100 or 100.5
//   VANTA_EXPIRATION              required, UTC like 2026-12-18T21:00:00Z
//   VANTA_CONTRACTS               optional, 1 to 1000 (default 1)
//   VANTA_VOLATILITY              optional, annualized, above 0 and at most 5 (default 0.30)
//   VANTA_MAX_QUOTE_AGE_SECONDS   optional, 1 to 3600 (default 5)
//   VANTA_BAND_SHARES             optional, 0 to 10000 shares (default 5)
//   VANTA_ORDERS_ENABLED          optional, "true" or "false" (default false: decisions are only
//   logged) VANTA_MAX_ORDER_SHARES        optional, 1 to 1000000 (default 100 per contract)
//   VANTA_MAX_POSITION_SHARES     optional, 1 to 1000000 (default 100 per contract)
//   VANTA_ALPACA_TRADING_URL      optional, must be the Alpaca paper endpoint (the default)
// Throws std::runtime_error naming the variable that is missing or invalid. The
// message never contains the value.
HedgeConfig loadHedgeConfig(const EnvironmentLookup& lookup);

// Exact conversion of a decimal dollar amount to ticks, with no floating point.
// Accepts "100", "100.5" and "0.0001"; refuses signs, exponents, empty parts,
// more than 4 decimals, zero and absurdly large amounts.
std::optional<std::int64_t> parseDollarsToTicks(std::string_view text);

}  // namespace vanta
