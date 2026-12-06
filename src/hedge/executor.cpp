#include "vanta/hedge/executor.hpp"

#include <utility>

namespace vanta {

FillPrice fillAtMid() {
    return [](const Decision&, const DeltaReading& reading) {
        return (reading.bid_ticks + reading.ask_ticks) / 2;
    };
}

FillPrice fillAcrossSpread() {
    return [](const Decision& decision, const DeltaReading& reading) {
        return decision.action == Action::kBuy ? reading.ask_ticks : reading.bid_ticks;
    };
}

void FakeFillExecutor::onDecision(const Decision& decision, const DeltaReading& reading,
                                  const TradingContext&, const HedgeSink& sink) {
    const std::int64_t signed_shares =
        decision.action == Action::kBuy ? decision.quantity : -decision.quantity;
    const Fill fill{signed_shares, price_(decision, reading)};
    portfolio_.apply(fill);
    if (sink) {
        sink(FillEvent{/*simulated=*/true, "", fill, portfolio_.shares(), portfolio_.cashTicks()});
    }
}

}  // namespace vanta
