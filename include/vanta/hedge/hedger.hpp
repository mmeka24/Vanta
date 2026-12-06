#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <variant>

#include "vanta/alpaca/quote.hpp"
#include "vanta/alpaca/tick_queue.hpp"
#include "vanta/clock.hpp"
#include "vanta/hedge/config.hpp"
#include "vanta/hedge/delta_tracker.hpp"

namespace vanta {

// The parser refused a quote (malformed, crossed, or for another ticker).
struct QuoteRejected {
    QuoteReject reason = QuoteReject::kMalformed;
};

// The tick queue dropped this many ticks since the hedger last looked.
struct DroppedTicks {
    std::uint64_t count = 0;
};

// Everything the hedger reports, in the order it happens.
using HedgeEvent = std::variant<DeltaReading, QuoteSkipped, QuoteRejected, DroppedTicks>;
using HedgeSink = std::function<void(const HedgeEvent&)>;

// One line of text for a log.
std::string formatHedgeEvent(const HedgeEvent& event);

// Reads ticks from the queue, parses quotes for one ticker, and reports a delta
// (or the reason there is none) for each. It places no orders: for now it only
// watches and logs.
//
// run() blocks until the queue is closed and empty. Call it from one thread; that
// thread is the only one that touches the hedger's state. The sink is called on
// that thread.
class Hedger {
  public:
    Hedger(std::string symbol, HedgeConfig config, const Clock& clock, TickQueue& ticks,
           HedgeSink sink);

    void run();

  private:
    void reportNewDrops();

    std::string symbol_;
    DeltaTracker tracker_;
    TickQueue& ticks_;
    HedgeSink sink_;
    std::uint64_t seen_drops_ = 0;
};

}  // namespace vanta
