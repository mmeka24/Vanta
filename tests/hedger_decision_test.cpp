#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <string>
#include <vector>

#include "manual_clock.hpp"
#include "vanta/hedge/hedger.hpp"

using namespace vanta;

namespace {

// 2026-12-05T14:30:00.5Z, and the same instant 30 days later (checked with Python).
constexpr std::int64_t kQuoteTime = 1'796'481'000'500'000'000;
constexpr std::int64_t kThirtyDays = 30LL * 86400 * 1'000'000'000;
constexpr std::int64_t kSecond = 1'000'000'000;

// Mid prices for six quotes one second apart. Targets for a 30-day $100 call at
// 30% volatility, worked out independently with tools/hedge_sim.py (it prints
// delta x 100 = 51.7, 54.0, 47.1, 58.6, 42.4, 51.7):
//   mid:     100.0  100.5   99.0  101.5   98.0  100.0
//   target:     52     54     47     59     42     52
const double kMids[] = {100.0, 100.5, 99.0, 101.5, 98.0, 100.0};

std::string payloadAt(int second, double mid) {
    char bid[32];
    char ask[32];
    std::snprintf(bid, sizeof bid, "%.2f", mid - 0.01);
    std::snprintf(ask, sizeof ask, "%.2f", mid + 0.01);
    return std::string(R"([{"T":"q","S":"AAPL","bp":)") + bid + R"(,"ap":)" + ask +
           R"(,"t":"2026-12-05T14:30:0)" + std::to_string(second) + R"(.5Z"}])";
}

HedgeConfig thirtyDayCall() {
    HedgeConfig config;
    config.strike_ticks = 1'000'000;  // $100
    config.expiration_ns = kQuoteTime + kThirtyDays;
    config.band_shares = 5;
    return config;
}

// Runs the six quotes through a hedger with the given executor and returns every event.
std::vector<HedgeEvent> runSequence(Executor& executor) {
    ManualClock clock(kQuoteTime + 5 * kSecond);  // the newest quote is 0 s old, the first 5 s
    TickQueue ticks(16);
    for (int i = 0; i < 6; ++i) {
        ticks.publish({0, payloadAt(i, kMids[i])});
    }
    ticks.close();

    std::vector<HedgeEvent> events;
    Hedger hedger("AAPL", thirtyDayCall(), clock, ticks, executor,
                  [&events](const HedgeEvent& event) { events.push_back(event); });
    hedger.run();
    return events;
}

std::vector<RebalanceDecision> decisionsIn(const std::vector<HedgeEvent>& events) {
    std::vector<RebalanceDecision> decisions;
    for (const HedgeEvent& event : events) {
        if (const auto* decision = std::get_if<RebalanceDecision>(&event)) {
            decisions.push_back(*decision);
        }
    }
    return decisions;
}

std::vector<std::string> linesIn(const std::vector<HedgeEvent>& events) {
    std::vector<std::string> lines;
    for (const HedgeEvent& event : events) {
        lines.push_back(formatHedgeEvent(event));
    }
    return lines;
}

}  // namespace

TEST_CASE("a quote sequence gives predictable buys, sells and holds", "[hedger][decisions]") {
    FakeFillExecutor executor([](const Decision&, const DeltaReading&) { return 1'000'000; });
    const auto decisions = decisionsIn(runSequence(executor));

    REQUIRE(decisions.size() == 6);

    // Hand-worked with a five-share band, starting flat:
    //   t0 target 52, held  0: gap 52  -> buy 52
    //   t1 target 54, held 52: gap  2  -> hold
    //   t2 target 47, held 52: gap -5  -> hold (exactly the band)
    //   t3 target 59, held 52: gap  7  -> buy 7
    //   t4 target 42, held 59: gap -17 -> sell 17
    //   t5 target 52, held 42: gap 10  -> buy 10
    const Action actions[] = {Action::kBuy, Action::kHold, Action::kHold,
                              Action::kBuy, Action::kSell, Action::kBuy};
    const std::int64_t quantities[] = {52, 0, 0, 7, 17, 10};
    const std::int64_t targets[] = {52, 54, 47, 59, 42, 52};
    const std::int64_t held[] = {0, 52, 52, 52, 59, 42};
    for (std::size_t i = 0; i < decisions.size(); ++i) {
        CAPTURE(i);
        CHECK(decisions[i].decision.action == actions[i]);
        CHECK(decisions[i].decision.quantity == quantities[i]);
        CHECK(decisions[i].decision.target_shares == targets[i]);
        CHECK(decisions[i].decision.held_shares == held[i]);
        CHECK(decisions[i].mode == ExecutionMode::kSimulated);
    }

    // Fills at $100.00: bought 52 + 7 + 10, sold 17 -> holding 52, cash -$5,200.
    CHECK(executor.heldShares() == 52);
    CHECK(executor.cashTicks() == -52'000'000);
}

TEST_CASE("the exact band edge holds", "[hedger][decisions]") {
    FakeFillExecutor executor([](const Decision&, const DeltaReading&) { return 1'000'000; });
    const auto decisions = decisionsIn(runSequence(executor));

    REQUIRE(decisions.size() == 6);
    // t2: target 47 against 52 held is a gap of -5, exactly the band.
    CHECK(decisions[2].decision.target_shares - decisions[2].decision.held_shares == -5);
    CHECK(decisions[2].decision.action == Action::kHold);
}

TEST_CASE("a log-only run never changes the position, so every gap is against zero",
          "[hedger][decisions][logonly]") {
    LogOnlyExecutor executor;
    const auto events = runSequence(executor);
    const auto decisions = decisionsIn(events);

    REQUIRE(decisions.size() == 6);
    const std::int64_t targets[] = {52, 54, 47, 59, 42, 52};
    for (std::size_t i = 0; i < decisions.size(); ++i) {
        CAPTURE(i);
        CHECK(decisions[i].decision.held_shares == 0);
        CHECK(decisions[i].decision.action == Action::kBuy);  // 42 to 59 shares all exceed the band
        CHECK(decisions[i].decision.quantity == targets[i]);
        CHECK(decisions[i].mode == ExecutionMode::kLogOnly);
    }

    CHECK(executor.heldShares() == 0);
    CHECK(executor.cashTicks() == 0);
    for (const HedgeEvent& event : events) {
        CHECK_FALSE(std::holds_alternative<FillEvent>(event));  // nothing was ever filled
    }
}

TEST_CASE("replaying the same quotes gives the same decisions", "[hedger][decisions][replay]") {
    FakeFillExecutor first_executor([](const Decision&, const DeltaReading&) { return 1'000'000; });
    FakeFillExecutor second_executor(
        [](const Decision&, const DeltaReading&) { return 1'000'000; });

    const auto first = linesIn(runSequence(first_executor));
    const auto second = linesIn(runSequence(second_executor));

    REQUIRE_FALSE(first.empty());
    CHECK(first == second);
}

TEST_CASE("decision and fill lines carry the numbers behind them", "[hedger][format]") {
    const RebalanceDecision hold{7, 0.51, decide(57, 52, 5), ExecutionMode::kLogOnly};
    CHECK(formatHedgeEvent(hold) ==
          "rebalance hold quote_time_ns=7 delta=0.510000 held=52 target=57 band=5 "
          "reason=gap 5 within band 5");

    const RebalanceDecision buy{7, 0.51, decide(58, 52, 5), ExecutionMode::kLogOnly};
    CHECK(formatHedgeEvent(buy) ==
          "rebalance would buy 6 quote_time_ns=7 delta=0.510000 held=52 target=58 band=5 "
          "reason=gap 6 above band 5");

    const RebalanceDecision sell{7, 0.51, decide(40, 52, 5), ExecutionMode::kLogOnly};
    CHECK(formatHedgeEvent(sell).find("would sell 12") != std::string::npos);

    // With real orders enabled the decision is no longer a "would".
    const RebalanceDecision paper{7, 0.51, decide(58, 52, 5), ExecutionMode::kPaper};
    CHECK(formatHedgeEvent(paper).rfind("rebalance buy 6 ", 0) == 0);

    CHECK(formatHedgeEvent(FillEvent{true, "", Fill{52, 1'000'000}, 52, -52'000'000}) ==
          "fill simulated shares=+52 price_ticks=1000000 shares_after=52 "
          "cash_ticks_after=-52000000");
    CHECK(formatHedgeEvent(FillEvent{false, "abc", Fill{-17, 1'000'000}, 35, -35'000'000}) ==
          "fill paper order=abc shares=-17 price_ticks=1000000 shares_after=35 "
          "cash_ticks_after=-35000000");
}
