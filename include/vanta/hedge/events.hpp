#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <variant>

#include "vanta/alpaca/quote.hpp"
#include "vanta/hedge/decision.hpp"
#include "vanta/hedge/delta_tracker.hpp"
#include "vanta/hedge/portfolio.hpp"

namespace vanta {

// The parser refused a quote (malformed, crossed, or for another ticker).
struct QuoteRejected {
    QuoteReject reason = QuoteReject::kMalformed;
};

// The tick queue dropped this many ticks since the hedger last looked.
struct DroppedTicks {
    std::uint64_t count = 0;
};

// The market-data connection dropped this many times since the hedger last looked.
struct LinkDown {
    std::uint64_t count = 0;
};

// How the hedger acts on its decisions.
enum class ExecutionMode {
    kLogOnly,    // decisions are logged and nothing else happens
    kSimulated,  // decisions are filled by a fake fill model
    kPaper,      // decisions become orders on the Alpaca paper account
};

// What the hedger decided for one reading. Logged for every reading, holds included.
struct RebalanceDecision {
    std::int64_t quote_time_ns = 0;
    double delta = 0.0;
    Decision decision;
    ExecutionMode mode = ExecutionMode::kLogOnly;
};

// Shares and cash changed. `simulated` is true for the fake fill model.
struct FillEvent {
    bool simulated = true;
    std::string order_id;  // empty for simulated fills
    Fill fill;
    std::int64_t shares_after = 0;
    std::int64_t cash_ticks_after = 0;
};

// Everything the hedger reports, in the order it happens.
using HedgeEvent = std::variant<DeltaReading, QuoteSkipped, QuoteRejected, DroppedTicks, LinkDown,
                                RebalanceDecision, FillEvent>;
using HedgeSink = std::function<void(const HedgeEvent&)>;

}  // namespace vanta
