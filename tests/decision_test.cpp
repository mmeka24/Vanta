#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <string>

#include "vanta/hedge/decision.hpp"

using vanta::Action;
using vanta::decide;
using vanta::targetShares;

TEST_CASE("target shares are delta x 100 x contracts, rounded", "[decision][target]") {
    CHECK(targetShares(0.5171506932193899, 1) == 52);  // 51.7 (tools/hedge_sim.py delta)
    CHECK(targetShares(0.5, 1) == 50);
    CHECK(targetShares(0.5, 2) == 100);
    CHECK(targetShares(0.0, 3) == 0);
    CHECK(targetShares(1.0, 3) == 300);
    CHECK(targetShares(0.504, 1) == 50);  // 50.4 rounds down
    CHECK(targetShares(0.506, 1) == 51);  // 50.6 rounds up
}

TEST_CASE("target shares reject nonsense input", "[decision][target]") {
    CHECK_THROWS_AS(targetShares(-0.01, 1), std::invalid_argument);
    CHECK_THROWS_AS(targetShares(1.01, 1), std::invalid_argument);
    CHECK_THROWS_AS(targetShares(0.5, 0), std::invalid_argument);
    CHECK_THROWS_AS(targetShares(0.5, -1), std::invalid_argument);
}

TEST_CASE("held 52 with a five-share band: target 57 holds, 58 buys 6", "[decision]") {
    const auto hold = decide(57, 52, 5);
    CHECK(hold.action == Action::kHold);
    CHECK(hold.quantity == 0);

    const auto buy = decide(58, 52, 5);
    CHECK(buy.action == Action::kBuy);
    CHECK(buy.quantity == 6);
}

TEST_CASE("selling mirrors buying, and the band edge holds on both sides", "[decision]") {
    CHECK(decide(47, 52, 5).action == Action::kHold);  // gap -5: exactly the band
    const auto sell = decide(46, 52, 5);               // gap -6
    CHECK(sell.action == Action::kSell);
    CHECK(sell.quantity == 6);
}

TEST_CASE("a decision remembers the numbers it was made from", "[decision]") {
    const auto d = decide(58, 52, 5);
    CHECK(d.held_shares == 52);
    CHECK(d.target_shares == 58);
    CHECK(d.band_shares == 5);
}

TEST_CASE("a zero band trades on any gap and a flat position holds at zero", "[decision]") {
    CHECK(decide(53, 52, 0).action == Action::kBuy);
    CHECK(decide(52, 52, 0).action == Action::kHold);
    CHECK(decide(0, 0, 0).action == Action::kHold);
}

TEST_CASE("a negative band is rejected", "[decision]") {
    CHECK_THROWS_AS(decide(52, 52, -1), std::invalid_argument);
}

TEST_CASE("actions have readable names", "[decision]") {
    CHECK(std::string(vanta::describe(Action::kHold)) == "hold");
    CHECK(std::string(vanta::describe(Action::kBuy)) == "buy");
    CHECK(std::string(vanta::describe(Action::kSell)) == "sell");
}
