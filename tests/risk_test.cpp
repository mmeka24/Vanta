#include <catch2/catch_test_macros.hpp>

#include <string>

#include "vanta/hedge/risk.hpp"

using namespace vanta;

namespace {

RiskLimits limits() {
    RiskLimits limits;
    limits.max_order_shares = 100;
    limits.max_position_shares = 100;
    limits.max_quote_age_ns = 5'000'000'000;
    return limits;
}

// An order that passes every check: buy 52 from flat, fresh data, link up.
RiskInput goodInput() {
    RiskInput input;
    input.expected_symbol = "AAPL";
    input.order_symbol = "AAPL";
    input.side = Side::kBuy;
    input.quantity = 52;
    input.held_shares = 0;
    input.quote_age_ns = 1'000'000;
    input.link_up = true;
    input.data_gap = false;
    input.broker_state_known = true;
    return input;
}

RiskReason reasonFor(const RiskInput& input) {
    return checkOrder(limits(), input).reason;
}

}  // namespace

TEST_CASE("a normal order passes", "[risk]") {
    const RiskVerdict verdict = checkOrder(limits(), goodInput());
    CHECK(verdict.allowed());
    CHECK(verdict.reason == RiskReason::kOk);
}

TEST_CASE("each rule refuses on its own", "[risk]") {
    RiskInput input = goodInput();
    input.quantity = 0;
    CHECK(reasonFor(input) == RiskReason::kBadQuantity);

    input = goodInput();
    input.order_symbol = "MSFT";
    CHECK(reasonFor(input) == RiskReason::kWrongSymbol);

    input = goodInput();
    input.broker_state_known = false;
    CHECK(reasonFor(input) == RiskReason::kBrokerStateUnknown);

    input = goodInput();
    input.link_up = false;
    CHECK(reasonFor(input) == RiskReason::kLinkDown);

    input = goodInput();
    input.data_gap = true;
    CHECK(reasonFor(input) == RiskReason::kDataGap);

    input = goodInput();
    input.quote_age_ns = 5'000'000'001;
    CHECK(reasonFor(input) == RiskReason::kStaleData);

    input = goodInput();
    input.quantity = 101;
    CHECK(reasonFor(input) == RiskReason::kOrderTooLarge);

    input = goodInput();
    input.held_shares = 60;
    input.quantity = 41;  // 101 shares would be held
    CHECK(reasonFor(input) == RiskReason::kPositionLimit);
}

TEST_CASE("the limits are inclusive", "[risk][boundary]") {
    RiskInput input = goodInput();
    input.quantity = 100;  // exactly the largest order
    CHECK(reasonFor(input) == RiskReason::kOk);

    input = goodInput();
    input.held_shares = 60;
    input.quantity = 40;  // lands exactly on the position limit
    CHECK(reasonFor(input) == RiskReason::kOk);

    input = goodInput();
    input.quote_age_ns = 5'000'000'000;  // exactly as old as allowed
    CHECK(reasonFor(input) == RiskReason::kOk);
}

TEST_CASE("selling cannot take the position below zero", "[risk][boundary]") {
    RiskInput input = goodInput();
    input.side = Side::kSell;
    input.held_shares = 30;
    input.quantity = 30;  // sell down to exactly flat
    CHECK(reasonFor(input) == RiskReason::kOk);

    input.quantity = 31;  // would be short one share
    CHECK(reasonFor(input) == RiskReason::kPositionLimit);

    input.held_shares = 0;
    input.quantity = 1;
    CHECK(reasonFor(input) == RiskReason::kPositionLimit);
}

TEST_CASE("a quote stamped slightly in the future is not stale", "[risk][boundary]") {
    RiskInput input = goodInput();
    input.quote_age_ns = -3'000'000;  // the local clock is a little behind
    CHECK(reasonFor(input) == RiskReason::kOk);
}

TEST_CASE("when several rules fail, the first in the list is reported", "[risk]") {
    RiskInput input = goodInput();
    input.order_symbol = "MSFT";
    input.link_up = false;
    input.quantity = 500;
    CHECK(reasonFor(input) == RiskReason::kWrongSymbol);

    input = goodInput();
    input.link_up = false;
    input.data_gap = true;
    CHECK(reasonFor(input) == RiskReason::kLinkDown);
}

TEST_CASE("every reason has a readable description", "[risk]") {
    for (const RiskReason reason :
         {RiskReason::kOk, RiskReason::kBadQuantity, RiskReason::kWrongSymbol,
          RiskReason::kBrokerStateUnknown, RiskReason::kLinkDown, RiskReason::kDataGap,
          RiskReason::kStaleData, RiskReason::kOrderTooLarge, RiskReason::kPositionLimit}) {
        CHECK(std::string(describe(reason)) != "unknown");
    }
}
