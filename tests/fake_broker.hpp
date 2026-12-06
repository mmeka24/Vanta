#pragma once

#include <map>
#include <string>
#include <vector>

#include "vanta/broker.hpp"

// A broker for tests. It remembers every order it was sent and answers the way
// the test tells it to. No network.
class FakeBroker final : public vanta::IBroker {
  public:
    enum class OnSubmit {
        kAccept,            // takes the order and says so
        kRejectOrder,       // refuses the order
        kAuthFail,          // refuses the keys
        kTimeoutButPlaced,  // takes the order, but the reply never arrives
        kTimeoutNotPlaced,  // never sees the order, and no reply arrives
    };

    struct Order {
        vanta::OrderRequest request;
        vanta::OrderState state = vanta::OrderState::kOpen;
        std::int64_t filled = 0;
        std::int64_t avg_price_ticks = 0;
    };

    // What an order looks like the moment the broker takes it.
    OnSubmit on_submit = OnSubmit::kAccept;
    vanta::OrderState accept_state = vanta::OrderState::kOpen;
    std::int64_t accept_filled = 0;
    std::int64_t accept_avg_price_ticks = 0;

    bool lookups_fail = false;  // lookups cannot reach the broker

    std::vector<vanta::OrderRequest> submitted;
    int lookup_calls = 0;
    std::map<std::string, Order> orders;

    // Move an order along, as the market would.
    void setOrder(const std::string& client_order_id, vanta::OrderState state, std::int64_t filled,
                  std::int64_t avg_price_ticks) {
        Order& order = orders.at(client_order_id);
        order.state = state;
        order.filled = filled;
        order.avg_price_ticks = avg_price_ticks;
    }

    vanta::SubmitResult submit(const vanta::OrderRequest& request) override {
        submitted.push_back(request);
        switch (on_submit) {
            case OnSubmit::kAccept:
                store(request);
                return {vanta::BrokerError::kNone, report(orders.at(request.client_order_id)), ""};
            case OnSubmit::kRejectOrder:
                return {vanta::BrokerError::kRejected, std::nullopt, "HTTP 422: rejected"};
            case OnSubmit::kAuthFail:
                return {vanta::BrokerError::kAuth, std::nullopt,
                        "HTTP 401: the broker refused the keys"};
            case OnSubmit::kTimeoutButPlaced:
                store(request);
                return {vanta::BrokerError::kUnknownOutcome, std::nullopt, "the request timed out"};
            case OnSubmit::kTimeoutNotPlaced:
                return {vanta::BrokerError::kUnknownOutcome, std::nullopt, "the request timed out"};
        }
        return {};
    }

    vanta::LookupResult lookup(const std::string& client_order_id) override {
        ++lookup_calls;
        if (lookups_fail) {
            return {vanta::LookupOutcome::kUnavailable, std::nullopt, "no reply"};
        }
        const auto found = orders.find(client_order_id);
        if (found == orders.end()) {
            return {vanta::LookupOutcome::kNotFound, std::nullopt, "no such order"};
        }
        return {vanta::LookupOutcome::kFound, report(found->second), ""};
    }

  private:
    void store(const vanta::OrderRequest& request) {
        Order order;
        order.request = request;
        order.state = accept_state;
        order.filled = accept_filled;
        order.avg_price_ticks = accept_avg_price_ticks;
        orders[request.client_order_id] = order;
    }

    static vanta::OrderReport report(const Order& order) {
        vanta::OrderReport report;
        report.client_order_id = order.request.client_order_id;
        report.broker_order_id = "broker-" + order.request.client_order_id;
        report.state = order.state;
        report.filled_quantity = order.filled;
        report.filled_avg_price_ticks = order.avg_price_ticks;
        return report;
    }
};
