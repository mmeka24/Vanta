#include "vanta/alpaca/config.hpp"

#include <cstdlib>
#include <stdexcept>

namespace vanta {

namespace {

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
    config.symbol = require(lookup, "VANTA_SYMBOL");

    if (config.symbol != "AAPL") {
        throw std::runtime_error("VANTA_SYMBOL must be AAPL");
    }
    return config;
}

AlpacaConfig loadAlpacaConfigFromEnvironment() {
    return loadAlpacaConfig([](std::string_view name) -> std::optional<std::string> {
        const char* value = std::getenv(std::string(name).c_str());
        if (value == nullptr) {
            return std::nullopt;
        }
        return std::string(value);
    });
}

}  // namespace vanta
