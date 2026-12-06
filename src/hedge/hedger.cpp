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
    }
    return out.str();
}

Hedger::Hedger(std::string symbol, HedgeConfig config, const Clock& clock, TickQueue& ticks,
               HedgeSink sink)
    : symbol_(std::move(symbol)), tracker_(config, clock), ticks_(ticks), sink_(std::move(sink)) {}

// The drop counter lives outside the queue, so this works even while the queue
// is full. It is conservative: a drop is reported on the next reading even if
// the dropped ticks came after the one just read.
void Hedger::reportNewDrops() {
    const std::uint64_t dropped = ticks_.dropped();
    if (dropped > seen_drops_) {
        sink_(DroppedTicks{dropped - seen_drops_});
        tracker_.noteDroppedTicks();
        seen_drops_ = dropped;
    }
}

void Hedger::run() {
    while (std::optional<Tick> tick = ticks_.pop()) {
        reportNewDrops();

        const QuoteParseResult parsed = parseQuotes(tick->payload, symbol_);
        for (const QuoteReject reason : parsed.rejected) {
            sink_(QuoteRejected{reason});
        }
        for (const Quote& quote : parsed.quotes) {
            std::visit([this](const auto& result) { sink_(HedgeEvent{result}); },
                       tracker_.onQuote(quote));
        }
    }
    reportNewDrops();  // anything dropped after the last tick was read
}

}  // namespace vanta
