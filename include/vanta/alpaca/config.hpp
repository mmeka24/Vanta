#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace vanta {

struct AlpacaConfig {
    std::string feed_url;  // e.g. wss://stream.data.alpaca.markets/v2/iex
    std::string key_id;
    std::string secret_key;
    std::string feed;
    std::string symbol;
};

// Returns the value of an environment variable, or nullopt if it is not set.
using EnvironmentLookup = std::function<std::optional<std::string>(std::string_view name)>;

// The real process environment.
EnvironmentLookup processEnvironment();

// Reads the recorder's settings from environment variables. Throws
// std::runtime_error naming the first missing variable. The message never
// contains a variable's value, so it is safe to log. VANTA_SYMBOL is optional
// and defaults to AAPL; any other value must look like a ticker.
AlpacaConfig loadAlpacaConfig(const EnvironmentLookup& lookup);

// Same as above, reading the real process environment.
AlpacaConfig loadAlpacaConfigFromEnvironment();

}  // namespace vanta
