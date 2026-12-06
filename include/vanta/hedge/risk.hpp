#pragma once

#include <cstdint>
#include <string>

#include "vanta/broker.hpp"

namespace vanta {

struct RiskLimits {
    std::int64_t max_order_shares = 100;     // largest single order
    std::int64_t max_position_shares = 100;  // most shares held at once
    std::int64_t max_quote_age_ns = 5'000'000'000;
};

// Why an order was refused. kOk means it was not.
enum class RiskReason {
    kOk,
    kBadQuantity,
    kWrongSymbol,
    kBrokerStateUnknown,  // an earlier order's outcome is still unknown
    kLinkDown,
    kDataGap,
    kStaleData,
    kOrderTooLarge,
    kPositionLimit,  // would take the position below zero or above the maximum
};

struct RiskInput {
    std::string expected_symbol;  // the ticker this run is configured for
    std::string order_symbol;
    Side side = Side::kBuy;
    std::int64_t quantity = 0;
    std::int64_t held_shares = 0;
    std::int64_t quote_age_ns = 0;
    bool link_up = false;
    bool data_gap = false;
    bool broker_state_known = true;
};

struct RiskVerdict {
    RiskReason reason = RiskReason::kOk;

    bool allowed() const {
        return reason == RiskReason::kOk;
    }
};

// Every order passes through here before it is sent. Checks run in the order of
// RiskReason, and the first failure is reported. Shorting is not allowed: the
// position must stay between 0 and the maximum.
RiskVerdict checkOrder(const RiskLimits& limits, const RiskInput& input);

const char* describe(RiskReason reason);

}  // namespace vanta
