#include "vanta/hedge/delta_tracker.hpp"

#include <utility>

#include "vanta/pricing/black_scholes.hpp"

namespace vanta {

namespace {

// Same convention as tools/hedge_sim.py: a 365-day year.
constexpr double kNanosPerYear = 365.0 * 86400.0 * 1e9;

}  // namespace

DeltaTracker::DeltaTracker(HedgeConfig config, const Clock& clock)
    : config_(config), clock_(clock) {}

std::variant<DeltaReading, QuoteSkipped> DeltaTracker::onQuote(const Quote& quote) {
    if (last_quote_time_ns_ && quote.time_ns < *last_quote_time_ns_) {
        return QuoteSkipped{SkipReason::kOutOfOrder, quote.time_ns};
    }
    last_quote_time_ns_ = quote.time_ns;

    if (quote.time_ns >= config_.expiration_ns) {
        return QuoteSkipped{SkipReason::kExpired, quote.time_ns};
    }
    const std::int64_t age_ns = clock_.nowNanos() - quote.time_ns;
    if (age_ns > config_.max_quote_age_ns) {
        return QuoteSkipped{SkipReason::kStaleQuote, quote.time_ns};
    }

    const double ticks_per_dollar = static_cast<double>(kTicksPerDollar);
    DeltaReading reading;
    reading.quote_time_ns = quote.time_ns;
    reading.age_ns = age_ns;
    reading.bid_ticks = quote.bid_ticks;
    reading.ask_ticks = quote.ask_ticks;
    reading.mid_price =
        static_cast<double>(quote.bid_ticks + quote.ask_ticks) / (2.0 * ticks_per_dollar);
    reading.years_left = static_cast<double>(config_.expiration_ns - quote.time_ns) / kNanosPerYear;
    reading.delta =
        callDelta(reading.mid_price, static_cast<double>(config_.strike_ticks) / ticks_per_dollar,
                  reading.years_left, config_.volatility);
    reading.after_dropped_ticks = std::exchange(saw_dropped_ticks_, false);
    return reading;
}

void DeltaTracker::noteDroppedTicks() {
    saw_dropped_ticks_ = true;
}

}  // namespace vanta
