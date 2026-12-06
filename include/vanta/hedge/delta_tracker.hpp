#pragma once

#include <cstdint>
#include <optional>
#include <variant>

#include "vanta/alpaca/quote.hpp"
#include "vanta/clock.hpp"
#include "vanta/hedge/config.hpp"

namespace vanta {

// What the hedger learned from one usable quote.
struct DeltaReading {
    std::int64_t quote_time_ns = 0;
    std::int64_t age_ns = 0;  // clock time minus quote time, when the quote was read
    std::int64_t bid_ticks = 0;
    std::int64_t ask_ticks = 0;
    double mid_price = 0.0;            // dollars
    double years_left = 0.0;           // until the modeled call expires
    double delta = 0.0;                // per share, from 0 to 1
    bool after_dropped_ticks = false;  // ticks were dropped since the last reading
};

enum class SkipReason {
    kOutOfOrder,  // older than a quote already seen
    kExpired,     // the modeled call has already expired
    kStaleQuote,  // older than the allowed quote age
};

// A quote that was seen but must not drive a hedge decision.
struct QuoteSkipped {
    SkipReason reason = SkipReason::kOutOfOrder;
    std::int64_t quote_time_ns = 0;
};

// Turns quotes into deltas for one modeled short call. Single-threaded: only
// the hedger thread should call it.
//
// Conversion boundary: quote prices and the strike are whole ticks (integers).
// They become doubles only here, to feed the pricer, and only the delta comes back.
class DeltaTracker {
  public:
    DeltaTracker(HedgeConfig config, const Clock& clock);

    std::variant<DeltaReading, QuoteSkipped> onQuote(const Quote& quote);

    // Tell the tracker the tick queue dropped ticks. The next reading carries
    // after_dropped_ticks = true so the log shows there was a gap.
    void noteDroppedTicks();

  private:
    HedgeConfig config_;
    const Clock& clock_;
    std::optional<std::int64_t> last_quote_time_ns_;
    bool saw_dropped_ticks_ = false;
};

}  // namespace vanta
