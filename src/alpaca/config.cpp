#include "vanta/alpaca/config.hpp"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>

namespace vanta {

namespace {

// Capital letters and dots (for classes like BRK.B), starting with a letter.
bool isValidTicker(std::string_view ticker) {
    if (ticker.empty() || ticker.size() > 10 || ticker.front() < 'A' || ticker.front() > 'Z') {
        return false;
    }
    return std::all_of(ticker.begin(), ticker.end(),
                       [](char c) { return (c >= 'A' && c <= 'Z') || c == '.'; });
}

std::string require(const EnvironmentLookup& lookup, std::string_view name) {
    std::optional<std::string> value = lookup(name);
    if (!value || value->empty()) {
        throw std::runtime_error("missing required environment variable: " + std::string(name));
    }
    return *value;
}

}  // namespace

AlpacaConfig loadAlpacaConfig(const EnvironmentLookup& lookup) {
    AlpacaConfig config;
    config.feed_url = require(lookup, "VANTA_ALPACA_DATA_URL");
    config.key_id = require(lookup, "APCA_API_KEY_ID");
    config.secret_key = require(lookup, "APCA_API_SECRET_KEY");
    config.feed = require(lookup, "VANTA_ALPACA_FEED");

    // The ticker is optional and defaults to AAPL.
    const std::optional<std::string> symbol = lookup("VANTA_SYMBOL");
    config.symbol = (symbol && !symbol->empty()) ? *symbol : "AAPL";
    if (!isValidTicker(config.symbol)) {
        throw std::runtime_error("VANTA_SYMBOL is not a valid ticker");
    }
    return config;
}

EnvironmentLookup processEnvironment() {
    return [](std::string_view name) -> std::optional<std::string> {
        const char* value = std::getenv(std::string(name).c_str());
        if (value == nullptr) {
            return std::nullopt;
        }
        return std::string(value);
    };
}

AlpacaConfig loadAlpacaConfigFromEnvironment() {
    return loadAlpacaConfig(processEnvironment());
}

}  // namespace vanta
