#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "vanta/broker.hpp"
#include "vanta/hedge/executor.hpp"
#include "vanta/hedge/portfolio.hpp"
#include "vanta/hedge/risk.hpp"

namespace vanta {

struct PaperConfig {
    RiskLimits limits;
    std::int64_t poll_interval_ns = 1'000'000'000;    // at most one broker lookup a second
    std::int64_t order_timeout_ns = 120'000'000'000;  // an order unresolved this long stops trading
};

// Turns the hedger's decisions into orders on a paper account, one at a time.
//
// Rules it keeps:
//   - Every order passes checkOrder() first.
//   - Only one order is outstanding. A decision that arrives meanwhile is logged
//     and dropped, so orders never stack up on the same target.
//   - The client order id is made before sending. If the reply never arrives, the
//     order may or may not exist, so the executor asks the broker for it by id and
//     does nothing else until it knows. It never retries blindly.
//   - Fills are applied from the broker's cumulative totals, so hearing the same
//     news twice cannot add shares twice. A submit acknowledgment changes nothing.
//   - Anything it cannot trust (an unrecognised status, fill numbers that go
//     backwards, an order left unresolved too long, refused keys) turns trading
//     off for the rest of the run. Fills for an order already in flight are still
//     recorded so the position stays right.
//
// Only the hedger thread calls this. The broker must outlive it.
class PaperExecutor final : public Executor {
  public:
    // Throws std::invalid_argument if the symbol is empty or the run id is not
    // made of letters and digits.
    PaperExecutor(std::string symbol, PaperConfig config, IBroker& broker, std::string run_id);

    ExecutionMode mode() const override {
        return ExecutionMode::kPaper;
    }

    std::int64_t heldShares() const override {
        return portfolio_.shares();
    }

    std::int64_t cashTicks() const override {
        return portfolio_.cashTicks();
    }

    void poll(const TradingContext& context, const HedgeSink& sink) override;
    void onDecision(const Decision& decision, const DeltaReading& reading,
                    const TradingContext& context, const HedgeSink& sink) override;

    bool tradingDisabled() const {
        return disabled_;
    }

    const std::string& disabledReason() const {
        return disabled_reason_;
    }

    bool hasOutstandingOrder() const {
        return outstanding_.has_value();
    }

  private:
    struct Outstanding {
        std::string client_order_id;
        Side side = Side::kBuy;
        std::int64_t quantity = 0;
        std::int64_t applied_quantity = 0;        // shares already added to the position
        std::int64_t applied_notional_ticks = 0;  // what those shares cost or brought in
        std::int64_t submitted_ns = 0;
        std::int64_t last_lookup_ns = 0;
        bool confirmed = false;  // the broker has told us it has this order
        bool announced = false;  // the "accepted" line has been logged
    };

    void handleSubmitResult(const SubmitResult& result, const HedgeSink& sink);
    void applyReport(const OrderReport& report, const HedgeSink& sink);
    void disable(const std::string& reason, const HedgeSink& sink);
    void notify(const HedgeSink& sink, ExecutionKind kind, const std::string& order_id,
                const std::string& detail) const;
    std::string nextClientOrderId();

    std::string symbol_;
    PaperConfig config_;
    IBroker& broker_;
    std::string run_id_;
    std::uint64_t next_sequence_ = 1;
    Portfolio portfolio_;
    std::optional<Outstanding> outstanding_;
    bool disabled_ = false;
    std::string disabled_reason_;
};

// Orders are off unless asked for. With orders disabled this returns a log-only
// executor and never touches the broker (which may then be null). With orders
// enabled a broker is required.
std::unique_ptr<Executor> makeExecutor(bool orders_enabled, const std::string& symbol,
                                       const PaperConfig& config, IBroker* broker,
                                       const std::string& run_id);

}  // namespace vanta
