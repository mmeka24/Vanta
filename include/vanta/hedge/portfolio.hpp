#pragma once

#include <cstdint>

namespace vanta {

// One trade. Shares are signed: positive buys, negative sells. Prices are ticks
// (1/10,000 dollar).
struct Fill {
    std::int64_t shares = 0;
    std::int64_t price_ticks = 0;
};

// What we hold: shares and cash, both whole numbers. Starts flat with no cash.
class Portfolio {
  public:
    std::int64_t shares() const {
        return shares_;
    }

    std::int64_t cashTicks() const {
        return cash_ticks_;
    }

    // A trade whose total cost (or proceeds) is already known: buying spends
    // gross_ticks, selling receives gross_ticks. gross_ticks is never negative.
    void applyTrade(std::int64_t signed_shares, std::int64_t gross_ticks) {
        shares_ += signed_shares;
        cash_ticks_ += signed_shares > 0 ? -gross_ticks : gross_ticks;
    }

    void apply(const Fill& fill) {
        const std::int64_t quantity = fill.shares < 0 ? -fill.shares : fill.shares;
        applyTrade(fill.shares, quantity * fill.price_ticks);
    }

  private:
    std::int64_t shares_ = 0;
    std::int64_t cash_ticks_ = 0;
};

}  // namespace vanta
