#include "vanta/hedge/paper_executor.hpp"

#include <cstdio>
#include <stdexcept>
#include <utility>

namespace vanta {

namespace {

std::string dollars(std::int64_t ticks) {
    char buffer[48];
    std::snprintf(buffer, sizeof buffer, "%lld.%04lld", static_cast<long long>(ticks / 10000),
                  static_cast<long long>(ticks % 10000));
    return buffer;
}

bool isLettersAndDigits(const std::string& text) {
    if (text.empty()) {
        return false;
    }
    for (const char c : text) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!ok) {
            return false;
        }
    }
    return true;
}

// Marketable limits: buy at the ask rounded up to a cent, sell at the bid
// rounded down to a cent. Orders must be in whole cents.
std::int64_t limitPrice(Side side, const DeltaReading& reading) {
    return side == Side::kBuy ? ((reading.ask_ticks + 99) / 100) * 100
                              : (reading.bid_ticks / 100) * 100;
}

}  // namespace

PaperExecutor::PaperExecutor(std::string symbol, PaperConfig config, IBroker& broker,
                             std::string run_id)
    : symbol_(std::move(symbol)), config_(config), broker_(broker), run_id_(std::move(run_id)) {
    if (symbol_.empty() || !isLettersAndDigits(run_id_)) {
        throw std::invalid_argument("the executor needs a symbol and a letters-and-digits run id");
    }
}

std::string PaperExecutor::nextClientOrderId() {
    return "vanta-" + run_id_ + "-" + std::to_string(next_sequence_++);
}

void PaperExecutor::notify(const HedgeSink& sink, ExecutionKind kind, const std::string& order_id,
                           const std::string& detail) const {
    if (sink) {
        sink(ExecutionNotice{kind, order_id, detail});
    }
}

void PaperExecutor::disable(const std::string& reason, const HedgeSink& sink) {
    if (disabled_) {
        return;
    }
    disabled_ = true;
    disabled_reason_ = reason;
    notify(sink, ExecutionKind::kTradingDisabled, outstanding_ ? outstanding_->client_order_id : "",
           reason);
}

void PaperExecutor::onDecision(const Decision& decision, const DeltaReading& reading,
                               const TradingContext& context, const HedgeSink& sink) {
    const Side side = decision.action == Action::kBuy ? Side::kBuy : Side::kSell;

    if (disabled_) {
        notify(sink, ExecutionKind::kBlocked, "", "trading is off: " + disabled_reason_);
        return;
    }
    if (outstanding_) {
        notify(sink, ExecutionKind::kWaitingOnOrder, outstanding_->client_order_id,
               outstanding_->confirmed ? "an order is still open; nothing sent"
                                       : "an earlier order's outcome is unknown; nothing sent");
        return;
    }

    RiskInput input;
    input.expected_symbol = symbol_;
    input.order_symbol = symbol_;
    input.side = side;
    input.quantity = decision.quantity;
    input.held_shares = portfolio_.shares();
    input.quote_age_ns = context.now_ns - reading.quote_time_ns;
    input.link_up = context.link_up;
    input.data_gap = context.data_gap;
    input.broker_state_known = true;  // no order is outstanding, so nothing is unknown
    const RiskVerdict verdict = checkOrder(config_.limits, input);
    if (!verdict.allowed()) {
        notify(sink, ExecutionKind::kRiskRejected, "", describe(verdict.reason));
        return;
    }

    OrderRequest request;
    request.client_order_id = nextClientOrderId();
    request.symbol = symbol_;
    request.side = side;
    request.quantity = decision.quantity;
    request.limit_price_ticks = limitPrice(side, reading);
    if (request.limit_price_ticks < 100) {
        notify(sink, ExecutionKind::kRiskRejected, "", "the quote gives no usable limit price");
        return;
    }

    // Written down before sending, so even a lost reply leaves a record to ask about.
    Outstanding order;
    order.client_order_id = request.client_order_id;
    order.side = side;
    order.quantity = request.quantity;
    order.submitted_ns = context.now_ns;
    order.last_lookup_ns = context.now_ns;
    outstanding_ = order;

    notify(sink, ExecutionKind::kSubmitting, request.client_order_id,
           std::string(side == Side::kBuy ? "buy " : "sell ") + std::to_string(request.quantity) +
               " " + symbol_ + " limit " + dollars(request.limit_price_ticks));
    handleSubmitResult(broker_.submit(request), sink);
}

void PaperExecutor::handleSubmitResult(const SubmitResult& result, const HedgeSink& sink) {
    const std::string id = outstanding_->client_order_id;
    switch (result.error) {
        case BrokerError::kNone:
            outstanding_->confirmed = true;
            applyReport(*result.report, sink);
            break;
        case BrokerError::kRejected:
            notify(sink, ExecutionKind::kBrokerRejected, id, result.detail);
            outstanding_.reset();
            break;
        case BrokerError::kAuth:
            notify(sink, ExecutionKind::kBrokerRejected, id, result.detail);
            outstanding_.reset();
            disable("the broker refused the keys", sink);
            break;
        case BrokerError::kUnknownOutcome:
            // The order may exist. Keep the record, send nothing else, and ask later.
            notify(sink, ExecutionKind::kUnconfirmed, id,
                   result.detail + "; will ask the broker before doing anything else");
            break;
    }
}

void PaperExecutor::applyReport(const OrderReport& report, const HedgeSink& sink) {
    Outstanding& order = *outstanding_;
    const std::string id = order.client_order_id;

    if (report.client_order_id != id) {
        disable("the broker answered about a different order", sink);
        return;
    }
    if (report.state == OrderState::kUnknown) {
        disable("the broker reported a status we do not recognise", sink);
        return;
    }
    if (report.filled_quantity < order.applied_quantity ||
        report.filled_quantity > order.quantity) {
        disable("the broker's fill numbers do not add up", sink);
        return;
    }
    if (report.filled_quantity > 0 && report.filled_avg_price_ticks <= 0) {
        disable("the broker reports filled shares without a price", sink);
        return;
    }
    if (report.state == OrderState::kFilled && report.filled_quantity != order.quantity) {
        disable("the broker says filled but the quantity does not match", sink);
        return;
    }

    // Only the shares not yet counted are added, so a repeated report adds nothing.
    const std::int64_t new_shares = report.filled_quantity - order.applied_quantity;
    if (new_shares > 0) {
        const std::int64_t total_notional = report.filled_quantity * report.filled_avg_price_ticks;
        std::int64_t new_notional = total_notional - order.applied_notional_ticks;
        if (new_notional < 0) {
            new_notional = 0;  // rounding in the broker's average; never a negative cost
        }
        const std::int64_t signed_shares = order.side == Side::kBuy ? new_shares : -new_shares;
        portfolio_.applyTrade(signed_shares, new_notional);
        order.applied_quantity = report.filled_quantity;
        order.applied_notional_ticks += new_notional;
        if (sink) {
            sink(FillEvent{/*simulated=*/false, id, Fill{signed_shares, new_notional / new_shares},
                           portfolio_.shares(), portfolio_.cashTicks()});
        }
    }

    const std::string progress = std::to_string(report.filled_quantity) + " of " +
                                 std::to_string(order.quantity) + " filled";
    switch (report.state) {
        case OrderState::kOpen:
            if (!order.announced) {
                order.announced = true;
                notify(sink, ExecutionKind::kAccepted, id,
                       "broker order " + report.broker_order_id);
            }
            break;
        case OrderState::kPartiallyFilled:
            if (new_shares > 0) {
                notify(sink, ExecutionKind::kPartiallyFilled, id, progress);
            }
            break;
        case OrderState::kFilled:
            notify(sink, ExecutionKind::kFilled, id, progress);
            outstanding_.reset();
            break;
        case OrderState::kCanceled:
            notify(sink, ExecutionKind::kCanceled, id, "ended with " + progress);
            outstanding_.reset();
            break;
        case OrderState::kRejected:
            notify(sink, ExecutionKind::kBrokerRejected, id, "the broker rejected the order");
            outstanding_.reset();
            break;
        case OrderState::kUnknown:
            break;  // handled above
    }
}

void PaperExecutor::poll(const TradingContext& context, const HedgeSink& sink) {
    if (!outstanding_) {
        return;
    }
    Outstanding& order = *outstanding_;

    if (!disabled_ && context.now_ns - order.submitted_ns > config_.order_timeout_ns) {
        disable("order " + order.client_order_id +
                    " is still unresolved after the allowed time; check the paper account by hand",
                sink);
    }
    if (context.now_ns - order.last_lookup_ns < config_.poll_interval_ns) {
        return;
    }
    order.last_lookup_ns = context.now_ns;

    const std::string id = order.client_order_id;
    const LookupResult found = broker_.lookup(id);
    switch (found.outcome) {
        case LookupOutcome::kFound: {
            if (!order.confirmed) {
                order.confirmed = true;
                notify(sink, ExecutionKind::kReconciled, id, "the broker has the order");
            }
            applyReport(*found.report, sink);
            break;
        }
        case LookupOutcome::kNotFound:
            if (!order.confirmed) {
                notify(sink, ExecutionKind::kNotPlaced, id,
                       "the broker has no such order, so it was never placed");
                outstanding_.reset();
            } else {
                disable("the broker lost an order it had accepted", sink);
            }
            break;
        case LookupOutcome::kUnavailable:
            notify(sink, ExecutionKind::kReconcileFailed, id, found.detail);
            break;
    }
}

std::unique_ptr<Executor> makeExecutor(bool orders_enabled, const std::string& symbol,
                                       const PaperConfig& config, IBroker* broker,
                                       const std::string& run_id) {
    if (!orders_enabled) {
        return std::make_unique<LogOnlyExecutor>();
    }
    if (broker == nullptr) {
        throw std::invalid_argument("orders are enabled but there is no broker");
    }
    return std::make_unique<PaperExecutor>(symbol, config, *broker, run_id);
}

}  // namespace vanta
