#pragma once

#include <cstdint>
#include <string>

#include "vanta/alpaca/tick_queue.hpp"
#include "vanta/clock.hpp"
#include "vanta/hedge/config.hpp"
#include "vanta/hedge/delta_tracker.hpp"
#include "vanta/hedge/events.hpp"
#include "vanta/hedge/executor.hpp"

namespace vanta {

// One line of text for a log.
std::string formatHedgeEvent(const HedgeEvent& event);

// Reads ticks from the queue, parses quotes for one ticker, works out the delta,
// decides whether the hedge needs to change, and hands the decision to an
// Executor. Every step is reported to the sink in the order it happens.
//
// run() blocks until the queue is closed and empty. Call it from one thread; that
// thread is the only one that touches the hedger's state and the executor. The
// sink is called on that thread.
class Hedger {
  public:
    Hedger(std::string symbol, HedgeConfig config, const Clock& clock, TickQueue& ticks,
           Executor& executor, HedgeSink sink);

    // Reads ticks until the queue is closed and empty, then finishes.
    void run();

    // run() is just these two steps. Tests call them directly so they can move the
    // clock between ticks.
    void onTick(const Tick& tick);
    void finish();

  private:
    void reportNewDrops();
    void reportLinkChanges();
    TradingContext context() const;
    void decideAndAct(const DeltaReading& reading);

    std::string symbol_;
    HedgeConfig config_;
    const Clock& clock_;
    DeltaTracker tracker_;
    TickQueue& ticks_;
    Executor& executor_;
    HedgeSink sink_;
    std::uint64_t seen_drops_ = 0;
    std::uint64_t seen_disconnects_ = 0;
    bool data_gap_ =
        false;  // set by dropped ticks or a disconnect, cleared after the next decision
};

}  // namespace vanta
