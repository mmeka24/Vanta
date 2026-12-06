#include "vanta/hedge/hedger.hpp"

#include <iomanip>
#include <sstream>
#include <utility>

namespace vanta {

namespace {

const char* describe(SkipReason reason) {
    switch (reason) {
        case SkipReason::kOutOfOrder:
            return "out_of_order";
        case SkipReason::kExpired:
            return "expired";
        case SkipReason::kStaleQuote:
            return "stale";
    }
    return "unknown";
}

const char* describe(ExecutionKind kind) {
    switch (kind) {
        case ExecutionKind::kSubmitting:
            return "submitting";
        case ExecutionKind::kAccepted:
            return "accepted";
        case ExecutionKind::kPartiallyFilled:
            return "partially_filled";
        case ExecutionKind::kFilled:
            return "filled";
        case ExecutionKind::kCanceled:
            return "canceled";
        case ExecutionKind::kBrokerRejected:
            return "broker_rejected";
        case ExecutionKind::kRiskRejected:
            return "risk_rejected";
        case ExecutionKind::kWaitingOnOrder:
            return "waiting_on_order";
        case ExecutionKind::kUnconfirmed:
            return "unconfirmed";
        case ExecutionKind::kReconciled:
            return "reconciled";
        case ExecutionKind::kNotPlaced:
            return "not_placed";
        case ExecutionKind::kReconcileFailed:
            return "reconcile_failed";
        case ExecutionKind::kTradingDisabled:
            return "trading_disabled";
        case ExecutionKind::kBlocked:
            return "blocked";
    }
    return "unknown";
}

const char* describe(QuoteReject reason) {
    switch (reason) {
        case QuoteReject::kMalformed:
            return "malformed";
        case QuoteReject::kWrongSymbol:
            return "wrong_symbol";
        case QuoteReject::kCrossed:
            return "crossed";
    }
    return "unknown";
}

}  // namespace

std::string formatHedgeEvent(const HedgeEvent& event) {
    std::ostringstream out;
    out << std::fixed;
    if (const auto* reading = std::get_if<DeltaReading>(&event)) {
        out << "delta quote_time_ns=" << reading->quote_time_ns << std::setprecision(1)
            << " age_ms=" << static_cast<double>(reading->age_ns) / 1e6 << std::setprecision(4)
            << " mid=" << reading->mid_price << std::setprecision(6)
            << " years_left=" << reading->years_left << " delta=" << reading->delta;
        if (reading->after_dropped_ticks) {
            out << " after_dropped_ticks";
        }
    } else if (const auto* skipped = std::get_if<QuoteSkipped>(&event)) {
        out << "skipped quote reason=" << describe(skipped->reason)
            << " quote_time_ns=" << skipped->quote_time_ns;
    } else if (const auto* rejected = std::get_if<QuoteRejected>(&event)) {
        out << "rejected quote reason=" << describe(rejected->reason);
    } else if (const auto* dropped = std::get_if<DroppedTicks>(&event)) {
        out << "dropped ticks count=" << dropped->count << " (the data has a gap)";
    } else if (const auto* notice = std::get_if<ExecutionNotice>(&event)) {
        out << "execution " << describe(notice->kind);
        if (!notice->order_id.empty()) {
            out << " order=" << notice->order_id;
        }
        if (!notice->detail.empty()) {
            out << " " << notice->detail;
        }
    } else if (const auto* link = std::get_if<LinkDown>(&event)) {
        out << "market data connection dropped count=" << link->count << " (the data has a gap)";
    } else if (const auto* decision = std::get_if<RebalanceDecision>(&event)) {
        const Decision& d = decision->decision;
        const std::int64_t gap = d.target_shares - d.held_shares;
        const std::int64_t size = gap < 0 ? -gap : gap;
        out << "rebalance ";
        if (d.action == Action::kHold) {
            out << "hold";
        } else {
            out << (decision->mode == ExecutionMode::kPaper ? "" : "would ") << describe(d.action)
                << " " << d.quantity;
        }
        out << " quote_time_ns=" << decision->quote_time_ns << std::setprecision(6)
            << " delta=" << decision->delta << " held=" << d.held_shares
            << " target=" << d.target_shares << " band=" << d.band_shares << " reason=gap " << size
            << (d.action == Action::kHold ? " within band " : " above band ") << d.band_shares;
    } else if (const auto* filled = std::get_if<FillEvent>(&event)) {
        out << "fill " << (filled->simulated ? "simulated" : "paper");
        if (!filled->order_id.empty()) {
            out << " order=" << filled->order_id;
        }
        out << " shares=" << (filled->fill.shares > 0 ? "+" : "") << filled->fill.shares
            << " price_ticks=" << filled->fill.price_ticks
            << " shares_after=" << filled->shares_after
            << " cash_ticks_after=" << filled->cash_ticks_after;
    }
    return out.str();
}

Hedger::Hedger(std::string symbol, HedgeConfig config, const Clock& clock, TickQueue& ticks,
               Executor& executor, HedgeSink sink)
    : symbol_(std::move(symbol)),
      config_(config),
      clock_(clock),
      tracker_(config, clock),
      ticks_(ticks),
      executor_(executor),
      sink_(std::move(sink)) {}

// The drop counter lives outside the queue, so this works even while the queue
// is full. It is conservative: a drop is reported on the next reading even if
// the dropped ticks came after the one just read.
void Hedger::reportNewDrops() {
    const std::uint64_t dropped = ticks_.dropped();
    if (dropped > seen_drops_) {
        sink_(DroppedTicks{dropped - seen_drops_});
        tracker_.noteDroppedTicks();
        data_gap_ = true;
        seen_drops_ = dropped;
    }
}

void Hedger::reportLinkChanges() {
    const std::uint64_t disconnects = ticks_.disconnects();
    if (disconnects > seen_disconnects_) {
        sink_(LinkDown{disconnects - seen_disconnects_});
        data_gap_ = true;
        seen_disconnects_ = disconnects;
    }
}

TradingContext Hedger::context() const {
    TradingContext context;
    context.link_up = ticks_.linkUp();
    context.data_gap = data_gap_;
    context.now_ns = clock_.nowNanos();
    return context;
}

// The target comes from this reading's delta; "held" comes from the executor, so
// a log-only executor keeps being asked against a flat position.
void Hedger::decideAndAct(const DeltaReading& reading) {
    const std::int64_t target = targetShares(reading.delta, config_.contracts);
    const Decision decision = decide(target, executor_.heldShares(), config_.band_shares);
    sink_(RebalanceDecision{reading.quote_time_ns, reading.delta, decision, executor_.mode()});
    if (decision.action != Action::kHold) {
        executor_.onDecision(decision, reading, context(), sink_);
    }
    data_gap_ = false;
}

void Hedger::onTick(const Tick& tick) {
    reportNewDrops();
    reportLinkChanges();
    executor_.poll(context(), sink_);

    const QuoteParseResult parsed = parseQuotes(tick.payload, symbol_);
    for (const QuoteReject reason : parsed.rejected) {
        sink_(QuoteRejected{reason});
    }
    for (const Quote& quote : parsed.quotes) {
        const auto result = tracker_.onQuote(quote);
        if (const auto* reading = std::get_if<DeltaReading>(&result)) {
            sink_(HedgeEvent{*reading});
            decideAndAct(*reading);
        } else {
            sink_(HedgeEvent{std::get<QuoteSkipped>(result)});
        }
    }
}

void Hedger::finish() {
    reportNewDrops();  // anything dropped after the last tick was read
    reportLinkChanges();
    executor_.poll(context(), sink_);
}

void Hedger::run() {
    while (std::optional<Tick> tick = ticks_.pop()) {
        onTick(*tick);
    }
    finish();
}

}  // namespace vanta
