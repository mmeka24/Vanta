#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <variant>

#include "manual_clock.hpp"
#include "vanta/hedge/delta_tracker.hpp"

using Catch::Matchers::WithinAbs;
using vanta::DeltaReading;
using vanta::DeltaTracker;
using vanta::HedgeConfig;
using vanta::Quote;
using vanta::QuoteSkipped;
using vanta::SkipReason;

namespace {

// 2026-12-05T14:30:00.5Z and the same instant 30 days later (2027-01-04),
// both checked with Python's datetime.
constexpr std::int64_t kQuoteTime = 1'796'481'000'500'000'000;
constexpr std::int64_t kThirtyDays = 30LL * 86400 * 1'000'000'000;
constexpr std::int64_t kOneDay = 86400LL * 1'000'000'000;
constexpr std::int64_t kSecond = 1'000'000'000;

HedgeConfig callExpiringIn(std::int64_t ns) {
    HedgeConfig config;
    config.strike_ticks = 1'000'000;  // $100
    config.expiration_ns = kQuoteTime + ns;
    config.volatility = 0.30;
    return config;
}

Quote quoteAt(std::int64_t time_ns, std::int64_t bid, std::int64_t ask) {
    return Quote{time_ns, bid, ask};
}

const DeltaReading* reading(const std::variant<DeltaReading, QuoteSkipped>& result) {
    return std::get_if<DeltaReading>(&result);
}

const QuoteSkipped* skipped(const std::variant<DeltaReading, QuoteSkipped>& result) {
    return std::get_if<QuoteSkipped>(&result);
}

}  // namespace

TEST_CASE("an at-the-money quote gives the Python reference delta", "[delta]") {
    ManualClock clock(kQuoteTime);
    DeltaTracker tracker(callExpiringIn(kThirtyDays), clock);

    // bid 99.99, ask 100.01 -> mid exactly 100.00
    const auto result = tracker.onQuote(quoteAt(kQuoteTime, 999'900, 1'000'100));
    const DeltaReading* r = reading(result);
    REQUIRE(r != nullptr);
    CHECK_THAT(r->mid_price, WithinAbs(100.0, 1e-12));
    CHECK_THAT(r->years_left, WithinAbs(30.0 / 365.0, 1e-12));
    CHECK_THAT(r->delta, WithinAbs(0.5171506932193899, 1e-12));  // tools/hedge_sim.py
    CHECK(r->age_ns == 0);
    CHECK_FALSE(r->after_dropped_ticks);
    CHECK(r->bid_ticks == 999'900);
    CHECK(r->ask_ticks == 1'000'100);
}

TEST_CASE("a one-day call with the stock at 101 gives the Python reference delta", "[delta]") {
    ManualClock clock(kQuoteTime);
    DeltaTracker tracker(callExpiringIn(kOneDay), clock);

    const auto result = tracker.onQuote(quoteAt(kQuoteTime, 1'009'900, 1'010'100));
    const DeltaReading* r = reading(result);
    REQUIRE(r != nullptr);
    CHECK_THAT(r->delta, WithinAbs(0.7394077836485002, 1e-12));  // tools/hedge_sim.py
}

TEST_CASE("the midpoint keeps a half tick", "[delta]") {
    ManualClock clock(kQuoteTime);
    DeltaTracker tracker(callExpiringIn(kThirtyDays), clock);

    const auto result = tracker.onQuote(quoteAt(kQuoteTime, 999'999, 1'000'000));
    REQUIRE(reading(result) != nullptr);
    CHECK_THAT(reading(result)->mid_price, WithinAbs(99.99995, 1e-12));
}

TEST_CASE("the age is measured against the clock", "[delta][clock]") {
    ManualClock clock(kQuoteTime + 200'000'000);  // 200 ms after the quote
    DeltaTracker tracker(callExpiringIn(kThirtyDays), clock);

    const auto result = tracker.onQuote(quoteAt(kQuoteTime, 999'900, 1'000'100));
    REQUIRE(reading(result) != nullptr);
    CHECK(reading(result)->age_ns == 200'000'000);
}

TEST_CASE("a quote older than the allowed age is stale", "[delta][stale]") {
    ManualClock clock(kQuoteTime + 5 * kSecond);
    DeltaTracker tracker(callExpiringIn(kThirtyDays), clock);

    // Exactly at the limit (5 s) is still fine.
    CHECK(reading(tracker.onQuote(quoteAt(kQuoteTime, 999'900, 1'000'100))) != nullptr);

    // One nanosecond past the limit is stale.
    clock.advance(1);
    const auto result = tracker.onQuote(quoteAt(kQuoteTime, 999'900, 1'000'100));
    REQUIRE(skipped(result) != nullptr);
    CHECK(skipped(result)->reason == SkipReason::kStaleQuote);
}

TEST_CASE("moving the clock forward turns a fresh quote stale", "[delta][stale][clock]") {
    ManualClock clock(kQuoteTime);
    DeltaTracker tracker(callExpiringIn(kThirtyDays), clock);
    CHECK(reading(tracker.onQuote(quoteAt(kQuoteTime, 999'900, 1'000'100))) != nullptr);

    clock.advance(10 * kSecond);  // no waiting in the test
    const auto result = tracker.onQuote(quoteAt(kQuoteTime, 999'900, 1'000'100));
    REQUIRE(skipped(result) != nullptr);
    CHECK(skipped(result)->reason == SkipReason::kStaleQuote);
}

TEST_CASE("an out-of-order quote is skipped and later quotes still work", "[delta][order]") {
    ManualClock clock(kQuoteTime + 2 * kSecond);
    DeltaTracker tracker(callExpiringIn(kThirtyDays), clock);

    CHECK(reading(tracker.onQuote(quoteAt(kQuoteTime + kSecond, 999'900, 1'000'100))) != nullptr);

    const auto older = tracker.onQuote(quoteAt(kQuoteTime, 999'900, 1'000'100));
    REQUIRE(skipped(older) != nullptr);
    CHECK(skipped(older)->reason == SkipReason::kOutOfOrder);
    CHECK(skipped(older)->quote_time_ns == kQuoteTime);

    // The same instant is not older, and a newer quote is fine.
    CHECK(reading(tracker.onQuote(quoteAt(kQuoteTime + kSecond, 999'900, 1'000'100))) != nullptr);
    CHECK(reading(tracker.onQuote(quoteAt(kQuoteTime + 2 * kSecond, 999'900, 1'000'100))) !=
          nullptr);
}

TEST_CASE("quotes at or after expiration never produce a delta", "[delta][expired]") {
    ManualClock clock(kQuoteTime + kThirtyDays);
    DeltaTracker tracker(callExpiringIn(kThirtyDays), clock);

    const auto at_expiry = tracker.onQuote(quoteAt(kQuoteTime + kThirtyDays, 999'900, 1'000'100));
    REQUIRE(skipped(at_expiry) != nullptr);
    CHECK(skipped(at_expiry)->reason == SkipReason::kExpired);

    clock.advance(kSecond);
    const auto after =
        tracker.onQuote(quoteAt(kQuoteTime + kThirtyDays + kSecond, 999'900, 1'000'100));
    REQUIRE(skipped(after) != nullptr);
    CHECK(skipped(after)->reason == SkipReason::kExpired);
}

TEST_CASE("dropped ticks are flagged on the next reading only", "[delta][drops]") {
    ManualClock clock(kQuoteTime + 2 * kSecond);
    DeltaTracker tracker(callExpiringIn(kThirtyDays), clock);
    CHECK_FALSE(reading(tracker.onQuote(quoteAt(kQuoteTime + kSecond, 999'900, 1'000'100)))
                    ->after_dropped_ticks);

    tracker.noteDroppedTicks();

    // A skipped quote in between does not use up the flag.
    CHECK(skipped(tracker.onQuote(quoteAt(kQuoteTime, 999'900, 1'000'100))) != nullptr);

    const auto flagged = tracker.onQuote(quoteAt(kQuoteTime + 2 * kSecond, 999'900, 1'000'100));
    REQUIRE(reading(flagged) != nullptr);
    CHECK(reading(flagged)->after_dropped_ticks);

    const auto next = tracker.onQuote(quoteAt(kQuoteTime + 2 * kSecond, 999'900, 1'000'100));
    REQUIRE(reading(next) != nullptr);
    CHECK_FALSE(reading(next)->after_dropped_ticks);
}

TEST_CASE("delta rises with the stock price", "[delta]") {
    ManualClock clock(kQuoteTime);
    DeltaTracker tracker(callExpiringIn(kThirtyDays), clock);

    double previous = -1.0;
    for (const std::int64_t mid_ticks : {900'000, 950'000, 1'000'000, 1'050'000, 1'100'000}) {
        const auto result = tracker.onQuote(quoteAt(kQuoteTime, mid_ticks - 100, mid_ticks + 100));
        REQUIRE(reading(result) != nullptr);
        CHECK(reading(result)->delta > previous);
        CHECK(reading(result)->delta >= 0.0);
        CHECK(reading(result)->delta <= 1.0);
        previous = reading(result)->delta;
    }
}
