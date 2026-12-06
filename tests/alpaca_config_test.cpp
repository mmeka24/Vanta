#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <map>
#include <optional>
#include <stdexcept>
#include <string>

#include "vanta/alpaca/config.hpp"

using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::Equals;

namespace {

using Environment = std::map<std::string, std::string, std::less<>>;

Environment validEnvironment() {
    return {{"VANTA_ALPACA_DATA_URL", "wss://stream.example.test/v2/test"},
            {"APCA_API_KEY_ID", "test-key"},
            {"APCA_API_SECRET_KEY", "test-secret"},
            {"VANTA_ALPACA_FEED", "test"},
            {"VANTA_SYMBOL", "AAPL"}};
}

vanta::EnvironmentLookup lookupIn(const Environment& environment) {
    return [&environment](std::string_view name) -> std::optional<std::string> {
        const auto found = environment.find(name);
        if (found == environment.end()) {
            return std::nullopt;
        }
        return found->second;
    };
}

}  // namespace

TEST_CASE("config loads every value from the environment", "[alpaca][config]") {
    const Environment environment = validEnvironment();
    const vanta::AlpacaConfig config = vanta::loadAlpacaConfig(lookupIn(environment));

    CHECK(config.feed_url == "wss://stream.example.test/v2/test");
    CHECK(config.key_id == "test-key");
    CHECK(config.secret_key == "test-secret");
    CHECK(config.feed == "test");
    CHECK(config.symbol == "AAPL");
}

TEST_CASE("a missing variable is named, and no values leak", "[alpaca][config][credentials]") {
    Environment environment = validEnvironment();
    environment.erase("APCA_API_SECRET_KEY");

    try {
        vanta::loadAlpacaConfig(lookupIn(environment));
        FAIL("expected an exception");
    } catch (const std::runtime_error& error) {
        CHECK_THAT(error.what(), ContainsSubstring("APCA_API_SECRET_KEY"));
        CHECK_THAT(error.what(), !ContainsSubstring("test-key"));
    }
}

TEST_CASE("the ticker defaults to AAPL", "[alpaca][config]") {
    Environment environment = validEnvironment();
    environment.erase("VANTA_SYMBOL");

    CHECK(vanta::loadAlpacaConfig(lookupIn(environment)).symbol == "AAPL");
}

TEST_CASE("other valid tickers are accepted", "[alpaca][config]") {
    for (const char* ticker : {"MSFT", "BRK.B", "A"}) {
        Environment environment = validEnvironment();
        environment["VANTA_SYMBOL"] = ticker;
        CHECK(vanta::loadAlpacaConfig(lookupIn(environment)).symbol == ticker);
    }
}

TEST_CASE("an invalid ticker is rejected", "[alpaca][config]") {
    for (const char* ticker : {"aapl", "AAPL ", "1ABC", ".AB", "AA PL", "TOOLONGTICKER", "AA;PL"}) {
        Environment environment = validEnvironment();
        environment["VANTA_SYMBOL"] = ticker;
        CHECK_THROWS_WITH(vanta::loadAlpacaConfig(lookupIn(environment)),
                          Equals("VANTA_SYMBOL is not a valid ticker"));
    }
}
