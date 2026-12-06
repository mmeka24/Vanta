#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <map>
#include <optional>
#include <stdexcept>
#include <string>

#include "vanta/hedge/config.hpp"

using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::Equals;
using Catch::Matchers::WithinAbs;
using vanta::parseDollarsToTicks;

namespace {

using Environment = std::map<std::string, std::string, std::less<>>;

Environment validEnvironment() {
    return {{"VANTA_STRIKE", "100.5"}, {"VANTA_EXPIRATION", "2027-01-04T14:30:00.5Z"}};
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

TEST_CASE("dollar amounts convert to ticks exactly", "[hedge_config][dollars]") {
    CHECK(parseDollarsToTicks("100") == 1'000'000);
    CHECK(parseDollarsToTicks("100.5") == 1'005'000);
    CHECK(parseDollarsToTicks("100.25") == 1'002'500);
    CHECK(parseDollarsToTicks("0.0001") == 1);
    CHECK(parseDollarsToTicks("190.2599") == 1'902'599);
}

TEST_CASE("bad dollar amounts are refused", "[hedge_config][dollars]") {
    for (const char* text : {"", "0", "0.0000", "-1", "+1", ".5", "5.", "1e3", "abc", "1 0",
                             "100.12345", "1234567890", "1,000"}) {
        CAPTURE(text);
        CHECK_FALSE(parseDollarsToTicks(text));
    }
}

TEST_CASE("the required settings load and the rest take defaults", "[hedge_config]") {
    const Environment environment = validEnvironment();
    const vanta::HedgeConfig config = vanta::loadHedgeConfig(lookupIn(environment));

    CHECK(config.strike_ticks == 1'005'000);
    CHECK(config.expiration_ns == 1'799'073'000'500'000'000);  // checked with Python datetime
    CHECK(config.contracts == 1);
    CHECK_THAT(config.volatility, WithinAbs(0.30, 0.0));
    CHECK(config.max_quote_age_ns == 5'000'000'000);
    CHECK(config.band_shares == 5);
}

TEST_CASE("optional settings override the defaults", "[hedge_config]") {
    Environment environment = validEnvironment();
    environment["VANTA_CONTRACTS"] = "3";
    environment["VANTA_VOLATILITY"] = "0.45";
    environment["VANTA_MAX_QUOTE_AGE_SECONDS"] = "10";
    environment["VANTA_BAND_SHARES"] = "8";
    const vanta::HedgeConfig config = vanta::loadHedgeConfig(lookupIn(environment));

    CHECK(config.contracts == 3);
    CHECK_THAT(config.volatility, WithinAbs(0.45, 0.0));
    CHECK(config.max_quote_age_ns == 10'000'000'000);
    CHECK(config.band_shares == 8);
}

TEST_CASE("the hedger is only requested when a strike is set", "[hedge_config]") {
    Environment environment;
    CHECK_FALSE(vanta::hedgeRequested(lookupIn(environment)));
    environment["VANTA_STRIKE"] = "";
    CHECK_FALSE(vanta::hedgeRequested(lookupIn(environment)));
    environment["VANTA_STRIKE"] = "100";
    CHECK(vanta::hedgeRequested(lookupIn(environment)));
}

TEST_CASE("a missing required setting is named", "[hedge_config]") {
    Environment no_strike = validEnvironment();
    no_strike.erase("VANTA_STRIKE");
    CHECK_THROWS_WITH(vanta::loadHedgeConfig(lookupIn(no_strike)),
                      ContainsSubstring("VANTA_STRIKE"));

    Environment no_expiration = validEnvironment();
    no_expiration.erase("VANTA_EXPIRATION");
    CHECK_THROWS_WITH(vanta::loadHedgeConfig(lookupIn(no_expiration)),
                      ContainsSubstring("VANTA_EXPIRATION"));
}

TEST_CASE("an invalid setting is named and its value is not repeated", "[hedge_config]") {
    const std::pair<const char*, const char*> bad[] = {
        {"VANTA_STRIKE", "oops-strike"},
        {"VANTA_STRIKE", "0"},
        {"VANTA_EXPIRATION", "tomorrow-ish"},
        {"VANTA_EXPIRATION", "2027-01-04"},
        {"VANTA_CONTRACTS", "0"},
        {"VANTA_CONTRACTS", "1001"},
        {"VANTA_CONTRACTS", "two"},
        {"VANTA_CONTRACTS", "2.5"},
        {"VANTA_VOLATILITY", "0"},
        {"VANTA_VOLATILITY", "-0.3"},
        {"VANTA_VOLATILITY", "6"},
        {"VANTA_VOLATILITY", "nan"},
        {"VANTA_VOLATILITY", "0.3x"},
        {"VANTA_MAX_QUOTE_AGE_SECONDS", "0"},
        {"VANTA_MAX_QUOTE_AGE_SECONDS", "3601"},
        {"VANTA_MAX_QUOTE_AGE_SECONDS", "soon"},
        {"VANTA_BAND_SHARES", "-1"},
        {"VANTA_BAND_SHARES", "10001"},
        {"VANTA_BAND_SHARES", "five"},
    };
    for (const auto& [name, value] : bad) {
        CAPTURE(name, value);
        Environment environment = validEnvironment();
        environment[name] = value;
        try {
            vanta::loadHedgeConfig(lookupIn(environment));
            FAIL("expected an exception");
        } catch (const std::runtime_error& error) {
            CHECK_THAT(error.what(), ContainsSubstring(name));
            // Short values like "0" can appear in the rule text by coincidence,
            // so only longer, distinctive values are checked for leaking.
            if (std::string(value).size() > 3) {
                CHECK_THAT(error.what(), !ContainsSubstring(value));
            }
        }
    }
}
