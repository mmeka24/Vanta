#include "vanta/hedge/decision.hpp"

#include <cmath>
#include <stdexcept>

namespace vanta {

std::int64_t targetShares(double delta, int contracts) {
    if (!std::isfinite(delta) || delta < 0.0 || delta > 1.0) {
        throw std::invalid_argument("delta must be between 0 and 1");
    }
    if (contracts < 1) {
        throw std::invalid_argument("contracts must be at least 1");
    }
    return std::llround(delta * static_cast<double>(kSharesPerContract) *
                        static_cast<double>(contracts));
}

Decision decide(std::int64_t target_shares, std::int64_t held_shares, std::int64_t band_shares) {
    if (band_shares < 0) {
        throw std::invalid_argument("the band cannot be negative");
    }
    Decision decision;
    decision.held_shares = held_shares;
    decision.target_shares = target_shares;
    decision.band_shares = band_shares;

    const std::int64_t gap = target_shares - held_shares;
    if (gap > band_shares) {
        decision.action = Action::kBuy;
        decision.quantity = gap;
    } else if (-gap > band_shares) {
        decision.action = Action::kSell;
        decision.quantity = -gap;
    }
    return decision;
}

const char* describe(Action action) {
    switch (action) {
        case Action::kHold:
            return "hold";
        case Action::kBuy:
            return "buy";
        case Action::kSell:
            return "sell";
    }
    return "unknown";
}

}  // namespace vanta
