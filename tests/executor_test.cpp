#include <catch2/catch_test_macros.hpp>

#include <vector>

#include "vanta/hedge/decision.hpp"
#include "vanta/hedge/executor.hpp"
#include "vanta/hedge/portfolio.hpp"

using namespace vanta;

namespace {

DeltaReading readingWith(std::int64_t bid, std::int64_t ask) {
    DeltaReading reading;
    reading.bid_ticks = bid;
    reading.ask_ticks = ask;
    return reading;
}

}  // namespace

TEST_CASE("a portfolio starts flat and tracks shares and cash", "[portfolio]") {
    Portfolio portfolio;
    CHECK(portfolio.shares() == 0);
    CHECK(portfolio.cashTicks() == 0);

    portfolio.apply({10, 1'000'000});  // buy 10 at $100.00 spends $1,000
    CHECK(portfolio.shares() == 10);
    CHECK(portfolio.cashTicks() == -10'000'000);

    portfolio.apply({-4, 1'010'000});  // sell 4 at $101.00 brings in $404
    CHECK(portfolio.shares() == 6);
    CHECK(portfolio.cashTicks() == -5'960'000);
}

TEST_CASE("a trade with a known total moves cash by exactly that total", "[portfolio]") {
    Portfolio portfolio;
    portfolio.applyTrade(3, 4'000'001);  // total cost not divisible by the share count
    CHECK(portfolio.shares() == 3);
    CHECK(portfolio.cashTicks() == -4'000'001);
    portfolio.applyTrade(-3, 4'000'001);
    CHECK(portfolio.shares() == 0);
    CHECK(portfolio.cashTicks() == 0);
}

TEST_CASE("the log-only executor never changes the position", "[executor]") {
    LogOnlyExecutor executor;
    int events = 0;
    const HedgeSink sink = [&events](const HedgeEvent&) { ++events; };

    executor.onDecision(decide(52, 0, 5), readingWith(999'900, 1'000'100), {}, sink);
    executor.onDecision(decide(0, 52, 5), readingWith(999'900, 1'000'100), {}, sink);

    CHECK(executor.mode() == ExecutionMode::kLogOnly);
    CHECK(executor.heldShares() == 0);
    CHECK(executor.cashTicks() == 0);
    CHECK(events == 0);
}

TEST_CASE("the fake fill executor fills in full at the stated price", "[executor][fake]") {
    FakeFillExecutor executor([](const Decision&, const DeltaReading&) { return 1'000'000; });
    std::vector<FillEvent> fills;
    const HedgeSink sink = [&fills](const HedgeEvent& event) {
        if (const auto* fill = std::get_if<FillEvent>(&event)) {
            fills.push_back(*fill);
        }
    };

    executor.onDecision(decide(52, 0, 5), readingWith(999'900, 1'000'100), {}, sink);
    CHECK(executor.mode() == ExecutionMode::kSimulated);
    CHECK(executor.heldShares() == 52);
    CHECK(executor.cashTicks() == -52'000'000);

    executor.onDecision(decide(40, 52, 5), readingWith(999'900, 1'000'100), {}, sink);
    CHECK(executor.heldShares() == 40);
    CHECK(executor.cashTicks() == -40'000'000);

    REQUIRE(fills.size() == 2);
    CHECK(fills[0].simulated);
    CHECK(fills[0].fill.shares == 52);
    CHECK(fills[0].shares_after == 52);
    CHECK(fills[1].fill.shares == -12);
    CHECK(fills[1].cash_ticks_after == -40'000'000);
}

TEST_CASE("fill prices come from the quote, and say how", "[executor][fake]") {
    const DeltaReading odd = readingWith(999'999, 1'000'000);
    const Decision buy = decide(60, 0, 5);
    const Decision sell = decide(0, 60, 5);

    CHECK(fillAtMid()(buy, readingWith(999'900, 1'000'100)) == 1'000'000);
    CHECK(fillAtMid()(buy, odd) == 999'999);  // 999,999.5 rounds down

    CHECK(fillAcrossSpread()(buy, odd) == 1'000'000);  // buys pay the ask
    CHECK(fillAcrossSpread()(sell, odd) == 999'999);   // sells get the bid
}
