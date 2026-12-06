#pragma once

#include <cstdint>
#include <functional>

#include "vanta/hedge/decision.hpp"
#include "vanta/hedge/delta_tracker.hpp"
#include "vanta/hedge/events.hpp"
#include "vanta/hedge/portfolio.hpp"

namespace vanta {

// What the executor needs to know about the world when a decision is made.
struct TradingContext {
    bool link_up = true;      // the market-data connection is up
    bool data_gap = false;    // ticks were dropped or the link broke since the last decision
    std::int64_t now_ns = 0;  // clock time
};

// Carries out the hedger's decisions. The hedger asks it how many shares are
// held, so a log-only executor (which never trades) keeps seeing the same
// position, and what the system wanted stays separate from what it did.
//
// Only the hedger thread calls these.
class Executor {
  public:
    virtual ~Executor() = default;

    virtual ExecutionMode mode() const = 0;
    virtual std::int64_t heldShares() const = 0;
    virtual std::int64_t cashTicks() const = 0;

    // Called once per incoming tick, and once more when the hedger stops. An
    // executor with orders in flight uses it to check on them.
    virtual void poll(const TradingContext&, const HedgeSink&) {}

    // Called only when the decision is a buy or a sell, never for a hold.
    virtual void onDecision(const Decision& decision, const DeltaReading& reading,
                            const TradingContext& context, const HedgeSink& sink) = 0;
};

// Logs decisions and does nothing else. The position stays flat, so every
// decision is made against zero shares held.
class LogOnlyExecutor final : public Executor {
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

    void onDecision(const Decision&, const DeltaReading&, const TradingContext&,
                    const HedgeSink&) override {}
};

// The price a simulated trade fills at, in ticks. Always stated explicitly.
using FillPrice = std::function<std::int64_t(const Decision&, const DeltaReading&)>;

// Midpoint of the quote, rounded down to a whole tick.
FillPrice fillAtMid();
// Buys fill at the ask and sells at the bid, so the spread is paid.
FillPrice fillAcrossSpread();

// For demos over several ticks: every buy or sell fills immediately, in full,
// at the price the FillPrice gives. These fills are simulated and say so.
class FakeFillExecutor final : public Executor {
  public:
    explicit FakeFillExecutor(FillPrice price) : price_(std::move(price)) {}

    ExecutionMode mode() const override {
        return ExecutionMode::kSimulated;
    }

    std::int64_t heldShares() const override {
        return portfolio_.shares();
    }

    std::int64_t cashTicks() const override {
        return portfolio_.cashTicks();
    }

    void onDecision(const Decision& decision, const DeltaReading& reading, const TradingContext&,
                    const HedgeSink& sink) override;

  private:
    FillPrice price_;
    Portfolio portfolio_;
};

}  // namespace vanta
