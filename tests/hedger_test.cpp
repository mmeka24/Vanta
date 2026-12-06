#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <string>
#include <thread>
#include <vector>

#include "manual_clock.hpp"
#include "vanta/hedge/hedger.hpp"

using Catch::Matchers::WithinAbs;
using namespace vanta;

namespace {

// 2026-12-05T14:30:00.5Z, and 30 days later. Both checked with Python datetime.
constexpr std::int64_t kQuoteTime = 1'796'481'000'500'000'000;
constexpr std::int64_t kThirtyDays = 30LL * 86400 * 1'000'000'000;
constexpr std::int64_t kSecond = 1'000'000'000;

HedgeConfig thirtyDayCall() {
    HedgeConfig config;
    config.strike_ticks = 1'000'000;  // $100
    config.expiration_ns = kQuoteTime + kThirtyDays;
    return config;
}

// "2026-12-05T14:30:00.5Z" plus an offset in whole seconds (kept within one minute).
std::string timeAt(int seconds_after) {
    const int second = seconds_after;
    return "2026-12-05T14:30:" + std::string(second < 10 ? "0" : "") + std::to_string(second) +
           ".5Z";
}

std::string quote(const std::string& symbol, const std::string& bid, const std::string& ask,
                  const std::string& time) {
    return R"([{"T":"q","S":")" + symbol + R"(","bp":)" + bid + R"(,"ap":)" + ask + R"(,"t":")" +
           time + R"("}])";
}

struct Counts {
    int readings = 0;
    int skipped = 0;
    int rejected = 0;
    int drops = 0;
};

Counts count(const std::vector<HedgeEvent>& events) {
    Counts counts;
    for (const HedgeEvent& event : events) {
        counts.readings += std::holds_alternative<DeltaReading>(event) ? 1 : 0;
        counts.skipped += std::holds_alternative<QuoteSkipped>(event) ? 1 : 0;
        counts.rejected += std::holds_alternative<QuoteRejected>(event) ? 1 : 0;
        counts.drops += std::holds_alternative<DroppedTicks>(event) ? 1 : 0;
    }
    return counts;
}

// Feeds the payloads through a hedger for `symbol`, then runs it to the end.
std::vector<HedgeEvent> runHedger(const std::string& symbol,
                                  const std::vector<std::string>& payloads,
                                  std::int64_t clock_ns = kQuoteTime) {
    ManualClock clock(clock_ns);
    TickQueue ticks(payloads.size() + 1);
    for (const std::string& payload : payloads) {
        ticks.publish({0, payload});
    }
    ticks.close();

    std::vector<HedgeEvent> events;
    LogOnlyExecutor executor;
    Hedger hedger(symbol, thirtyDayCall(), clock, ticks, executor,
                  [&events](const HedgeEvent& event) { events.push_back(event); });
    hedger.run();
    return events;
}

}  // namespace

TEST_CASE("a good quote produces the reference delta", "[hedger]") {
    const auto events = runHedger("AAPL", {quote("AAPL", "99.99", "100.01", timeAt(0))});

    REQUIRE(events.size() == 2);  // the reading, then the decision made from it
    const auto* reading = std::get_if<DeltaReading>(&events[0]);
    REQUIRE(reading != nullptr);
    CHECK_THAT(reading->delta, WithinAbs(0.5171506932193899, 1e-12));  // tools/hedge_sim.py
}

TEST_CASE("a second ticker works end to end", "[hedger][symbol]") {
    const auto events = runHedger("MSFT", {quote("MSFT", "99.99", "100.01", timeAt(0)),
                                           quote("AAPL", "99.99", "100.01", timeAt(1))});

    REQUIRE(events.size() == 3);  // reading, decision, then the AAPL quote refused
    CHECK(std::holds_alternative<DeltaReading>(events[0]));
    const auto* rejected = std::get_if<QuoteRejected>(&events[2]);
    REQUIRE(rejected != nullptr);
    CHECK(rejected->reason == QuoteReject::kWrongSymbol);
}

TEST_CASE("bad quotes never produce a delta", "[hedger][rejects]") {
    const auto events =
        runHedger("AAPL", {
                              "not json at all",
                              quote("AAPL", "100.02", "100.01", timeAt(0)),  // crossed
                              quote("MSFT", "99.99", "100.01", timeAt(0)),   // wrong symbol
                              quote("AAPL", "99.99", "100.01", "garbage"),   // bad time
                          });

    const Counts counts = count(events);
    CHECK(counts.readings == 0);
    CHECK(counts.skipped == 0);
    CHECK(counts.rejected == 4);
}

TEST_CASE("an out-of-order quote is skipped and the next good one works", "[hedger][order]") {
    const auto events = runHedger(
        "AAPL",
        {quote("AAPL", "99.99", "100.01", timeAt(2)), quote("AAPL", "99.99", "100.01", timeAt(1)),
         quote("AAPL", "99.99", "100.01", timeAt(3))},
        kQuoteTime + 3 * kSecond);

    REQUIRE(events.size() == 5);  // reading, decision, skipped, reading, decision
    CHECK(std::holds_alternative<DeltaReading>(events[0]));
    const auto* skipped = std::get_if<QuoteSkipped>(&events[2]);
    REQUIRE(skipped != nullptr);
    CHECK(skipped->reason == SkipReason::kOutOfOrder);
    CHECK(std::holds_alternative<DeltaReading>(events[3]));
}

TEST_CASE("a stale quote is skipped", "[hedger][stale]") {
    const auto events =
        runHedger("AAPL", {quote("AAPL", "99.99", "100.01", timeAt(0))}, kQuoteTime + 10 * kSecond);

    REQUIRE(events.size() == 1);
    const auto* skipped = std::get_if<QuoteSkipped>(&events[0]);
    REQUIRE(skipped != nullptr);
    CHECK(skipped->reason == SkipReason::kStaleQuote);
}

TEST_CASE("trades and other messages produce nothing", "[hedger]") {
    const auto events = runHedger(
        "AAPL", {R"([{"T":"t","S":"AAPL","p":100.0,"s":10,"t":"2026-12-05T14:30:00.5Z"}])",
                 R"([{"T":"vanta_status","status":"gap"}])"});
    CHECK(events.empty());
}

TEST_CASE("dropped ticks are reported even though the queue was full", "[hedger][drops]") {
    ManualClock clock(kQuoteTime);
    TickQueue ticks(1);
    ticks.publish({0, quote("AAPL", "99.99", "100.01", timeAt(0))});  // fits
    ticks.publish({0, "lost"});                                       // dropped
    ticks.publish({0, "lost"});                                       // dropped
    REQUIRE(ticks.dropped() == 2);                                    // readable while full
    ticks.close();

    std::vector<HedgeEvent> events;
    LogOnlyExecutor executor;
    Hedger hedger("AAPL", thirtyDayCall(), clock, ticks, executor,
                  [&events](const HedgeEvent& event) { events.push_back(event); });
    hedger.run();

    REQUIRE(events.size() == 3);  // the drop notice, the reading, the decision
    const auto* dropped = std::get_if<DroppedTicks>(&events[0]);
    REQUIRE(dropped != nullptr);
    CHECK(dropped->count == 2);
    const auto* reading = std::get_if<DeltaReading>(&events[1]);
    REQUIRE(reading != nullptr);
    CHECK(reading->after_dropped_ticks);
}

TEST_CASE("a hedger thread keeps up with a producer", "[hedger][threads]") {
    ManualClock clock(kQuoteTime + kSecond);
    TickQueue ticks(1024);
    std::vector<HedgeEvent> events;
    LogOnlyExecutor executor;
    Hedger hedger("AAPL", thirtyDayCall(), clock, ticks, executor,
                  [&events](const HedgeEvent& event) { events.push_back(event); });

    std::thread hedger_thread([&hedger] { hedger.run(); });
    constexpr int kQuotes = 200;
    for (int i = 0; i < kQuotes; ++i) {
        // Valid, fresh quotes one millisecond apart: 14:30:00.500Z, .501Z, ...
        const std::string millis = std::to_string(500 + i);
        ticks.publish({0, quote("AAPL", "99.99", "100.01", "2026-12-05T14:30:00." + millis + "Z")});
    }
    ticks.close();
    hedger_thread.join();

    CHECK(ticks.dropped() == 0);
    CHECK(count(events).readings == kQuotes);
}

TEST_CASE("events format as one readable line each", "[hedger][format]") {
    DeltaReading reading;
    reading.quote_time_ns = 123;
    reading.age_ns = 2'500'000;
    reading.mid_price = 100.0;
    reading.years_left = 0.5;
    reading.delta = 0.25;
    CHECK(formatHedgeEvent(reading) ==
          "delta quote_time_ns=123 age_ms=2.5 mid=100.0000 years_left=0.500000 delta=0.250000");

    reading.after_dropped_ticks = true;
    CHECK(formatHedgeEvent(reading).find("after_dropped_ticks") != std::string::npos);

    CHECK(formatHedgeEvent(QuoteSkipped{SkipReason::kStaleQuote, 7}) ==
          "skipped quote reason=stale quote_time_ns=7");
    CHECK(formatHedgeEvent(QuoteRejected{QuoteReject::kCrossed}) ==
          "rejected quote reason=crossed");
    CHECK(formatHedgeEvent(DroppedTicks{3}) == "dropped ticks count=3 (the data has a gap)");
}

namespace {

// Remembers what the hedger told it, and never trades.
class SpyExecutor final : public Executor {
  public:
    ExecutionMode mode() const override {
        return ExecutionMode::kLogOnly;
    }

    std::int64_t heldShares() const override {
        return 0;
    }

    std::int64_t cashTicks() const override {
        return 0;
    }

    void poll(const TradingContext& context, const HedgeSink&) override {
        polls.push_back(context);
    }

    void onDecision(const Decision&, const DeltaReading&, const TradingContext& context,
                    const HedgeSink&) override {
        decisions.push_back(context);
    }

    std::vector<TradingContext> polls;
    std::vector<TradingContext> decisions;
};

}  // namespace

TEST_CASE("a connection drop is reported and flags only the next decision", "[hedger][link]") {
    ManualClock clock(kQuoteTime);
    TickQueue ticks(8);
    ticks.markLinkUp();
    ticks.markLinkDown();  // dropped once...
    ticks.markLinkUp();    // ...and healed before the hedger looked
    ticks.publish({0, quote("AAPL", "99.99", "100.01", timeAt(0))});
    ticks.publish({0, quote("AAPL", "99.99", "100.01", timeAt(0))});
    ticks.close();

    SpyExecutor spy;
    std::vector<HedgeEvent> events;
    Hedger hedger("AAPL", thirtyDayCall(), clock, ticks, spy,
                  [&events](const HedgeEvent& event) { events.push_back(event); });
    hedger.run();

    REQUIRE_FALSE(events.empty());
    const auto* down = std::get_if<LinkDown>(&events[0]);
    REQUIRE(down != nullptr);
    CHECK(down->count == 1);

    REQUIRE(spy.decisions.size() == 2);
    CHECK(spy.decisions[0].link_up);
    CHECK(spy.decisions[0].data_gap);
    CHECK_FALSE(spy.decisions[1].data_gap);  // the gap is flagged once

    CHECK(spy.polls.size() == 3);  // once per tick, and once when the hedger stops
}

TEST_CASE("the executor is told when the link is down right now", "[hedger][link]") {
    ManualClock clock(kQuoteTime);
    TickQueue ticks(8);
    ticks.markLinkUp();
    ticks.markLinkDown();
    ticks.publish({0, quote("AAPL", "99.99", "100.01", timeAt(0))});
    ticks.close();

    SpyExecutor spy;
    Hedger hedger("AAPL", thirtyDayCall(), clock, ticks, spy, [](const HedgeEvent&) {});
    hedger.run();

    REQUIRE(spy.decisions.size() == 1);
    CHECK_FALSE(spy.decisions[0].link_up);
}

TEST_CASE("dropped ticks flag the next decision as a gap", "[hedger][drops]") {
    ManualClock clock(kQuoteTime);
    TickQueue ticks(1);
    ticks.markLinkUp();
    ticks.publish({0, quote("AAPL", "99.99", "100.01", timeAt(0))});
    ticks.publish({0, "lost"});  // dropped
    ticks.close();

    SpyExecutor spy;
    Hedger hedger("AAPL", thirtyDayCall(), clock, ticks, spy, [](const HedgeEvent&) {});
    hedger.run();

    REQUIRE(spy.decisions.size() == 1);
    CHECK(spy.decisions[0].data_gap);
}

TEST_CASE("the link-down line says what happened", "[hedger][format]") {
    CHECK(formatHedgeEvent(LinkDown{2}) ==
          "market data connection dropped count=2 (the data has a gap)");
}
