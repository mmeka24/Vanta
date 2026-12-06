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

// Something that happened to an order, or a reason one was not sent.
enum class ExecutionKind {
    kSubmitting,  // about to send an order
    kAccepted,    // the broker has it, nothing filled yet
    kPartiallyFilled,
    kFilled,
    kCanceled,         // ended without filling completely
    kBrokerRejected,   // the broker refused it
    kRiskRejected,     // our own risk check refused it; nothing was sent
    kWaitingOnOrder,   // a decision arrived while an order was unresolved; nothing was sent
    kUnconfirmed,      // sent, but the reply never came: the order may exist
    kReconciled,       // the broker confirmed an order whose reply we had missed
    kNotPlaced,        // the broker has no such order, so it was never placed
    kReconcileFailed,  // could not ask the broker
    kTradingDisabled,  // trading just turned itself off
    kBlocked,          // a decision arrived while trading is off; nothing was sent
};

struct ExecutionNotice {
    ExecutionKind kind = ExecutionKind::kBlocked;
    std::string order_id;  // empty when no order exists
    std::string detail;
};

// Everything the hedger reports, in the order it happens.
using HedgeEvent = std::variant<DeltaReading, QuoteSkipped, QuoteRejected, DroppedTicks, LinkDown,
                                RebalanceDecision, FillEvent, ExecutionNotice>;
using HedgeSink = std::function<void(const HedgeEvent&)>;

}  // namespace vanta
