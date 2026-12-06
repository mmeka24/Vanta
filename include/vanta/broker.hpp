#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace vanta {

enum class Side { kBuy, kSell };

// A limit order for whole shares. The client order id is ours: we make it up
// before sending, so we can always ask the broker about the order afterwards.
struct OrderRequest {
    std::string client_order_id;
    std::string symbol;
    Side side = Side::kBuy;
    std::int64_t quantity = 0;
    std::int64_t limit_price_ticks = 0;  // 1/10,000 dollar, whole cents
};

enum class OrderState {
    kOpen,  // accepted, nothing filled yet
    kPartiallyFilled,
    kFilled,
    kCanceled,  // canceled or expired; some shares may have filled first
    kRejected,
    kUnknown,  // a status we do not recognise
};

inline bool isFinished(OrderState state) {
    return state == OrderState::kFilled || state == OrderState::kCanceled ||
           state == OrderState::kRejected;
}

// What the broker says about an order. Fill numbers are cumulative: the total
// filled so far, not the latest piece. That makes a repeated report harmless.
struct OrderReport {
    std::string client_order_id;
    std::string broker_order_id;
    OrderState state = OrderState::kUnknown;
    std::int64_t filled_quantity = 0;
    std::int64_t filled_avg_price_ticks = 0;
};

enum class BrokerError {
    kNone,
    kRejected,        // the broker definitely did not take the order
    kAuth,            // the keys were refused
    kUnknownOutcome,  // timeout, server error or garbled reply: the order may exist
};

struct SubmitResult {
    BrokerError error = BrokerError::kNone;
    std::optional<OrderReport> report;  // set when error is kNone
    std::string detail;                 // short, safe to log: never holds credentials
};

enum class LookupOutcome {
    kFound,
    kNotFound,     // the broker has no order with that client id
    kUnavailable,  // could not find out
};

struct LookupResult {
    LookupOutcome outcome = LookupOutcome::kUnavailable;
    std::optional<OrderReport> report;  // set when outcome is kFound
    std::string detail;
};

// The two things the executor needs from a broker. Real code uses AlpacaBroker;
// tests use a scripted fake. Neither call may throw.
class IBroker {
  public:
    virtual ~IBroker() = default;

    virtual SubmitResult submit(const OrderRequest& request) = 0;
    virtual LookupResult lookup(const std::string& client_order_id) = 0;
};

}  // namespace vanta
