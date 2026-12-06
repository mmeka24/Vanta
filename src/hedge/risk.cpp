#include "vanta/hedge/risk.hpp"

namespace vanta {

RiskVerdict checkOrder(const RiskLimits& limits, const RiskInput& input) {
    if (input.quantity < 1) {
        return {RiskReason::kBadQuantity};
    }
    if (input.order_symbol != input.expected_symbol) {
        return {RiskReason::kWrongSymbol};
    }
    if (!input.broker_state_known) {
        return {RiskReason::kBrokerStateUnknown};
    }
    if (!input.link_up) {
        return {RiskReason::kLinkDown};
    }
    if (input.data_gap) {
        return {RiskReason::kDataGap};
    }
    if (input.quote_age_ns > limits.max_quote_age_ns) {
        return {RiskReason::kStaleData};
    }
    if (input.quantity > limits.max_order_shares) {
        return {RiskReason::kOrderTooLarge};
    }
    const std::int64_t projected = input.side == Side::kBuy ? input.held_shares + input.quantity
                                                            : input.held_shares - input.quantity;
    if (projected < 0 || projected > limits.max_position_shares) {
        return {RiskReason::kPositionLimit};
    }
    return {RiskReason::kOk};
}

const char* describe(RiskReason reason) {
    switch (reason) {
        case RiskReason::kOk:
            return "ok";
        case RiskReason::kBadQuantity:
            return "quantity must be at least 1";
        case RiskReason::kWrongSymbol:
            return "order symbol is not the configured ticker";
        case RiskReason::kBrokerStateUnknown:
            return "an earlier order's outcome is unknown";
        case RiskReason::kLinkDown:
            return "market data connection is down";
        case RiskReason::kDataGap:
            return "market data has a gap";
        case RiskReason::kStaleData:
            return "quote is too old";
        case RiskReason::kOrderTooLarge:
            return "order is larger than the maximum order size";
        case RiskReason::kPositionLimit:
            return "order would break the position limits";
    }
    return "unknown";
}

}  // namespace vanta
