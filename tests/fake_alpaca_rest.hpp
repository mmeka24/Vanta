#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "vanta/alpaca/http.hpp"

// What the pretend Alpaca remembers. Shared, so a test can look at it and change
// it after the transport has been handed to the code under test.
struct RestState {
    struct Order {
        std::string client_order_id;
        std::string symbol;
        std::string side;
        std::string qty;
        std::string limit_price;
        std::string status = "accepted";
        std::string filled_qty = "0";
        std::string filled_avg_price;  // empty means null
    };

    std::map<std::string, Order> orders;
    std::vector<vanta::HttpRequest> requests;
    int posts = 0;
    int gets = 0;

    // Things that go wrong, each for the next order only.
    bool lose_reply_next_post = false;  // Alpaca takes the order, the reply never arrives
    bool drop_next_post = false;        // Alpaca never sees the order, no reply arrives
    int next_post_status = 0;           // e.g. 401 or 422 instead of a normal answer

    // Move an order along, as the market would.
    void setOrder(const std::string& client_order_id, const std::string& status,
                  const std::string& filled_qty, const std::string& avg_price) {
        Order& order = orders.at(client_order_id);
        order.status = status;
        order.filled_qty = filled_qty;
        order.filled_avg_price = avg_price;
    }
};

// A pretend Alpaca paper REST API: POST /v2/orders and
// GET /v2/orders:by_client_order_id, with replies shaped like Alpaca's.
class FakeAlpacaRest final : public vanta::IHttpTransport {
  public:
    explicit FakeAlpacaRest(std::shared_ptr<RestState> state) : state_(std::move(state)) {}

    vanta::HttpResponse send(const vanta::HttpRequest& request) override {
        state_->requests.push_back(request);
        if (request.method == "POST") {
            return post(request);
        }
        return get(request);
    }

  private:
    static vanta::HttpResponse timeout() {
        return vanta::HttpResponse{0, "", true, "timed out"};
    }

    static std::string orderJson(const RestState::Order& order) {
        nlohmann::json json = {{"id", "b0b6dd9d-8b9b-48a9-ba46-b9d54906e415"},
                               {"client_order_id", order.client_order_id},
                               {"created_at", "2026-12-05T14:30:01.1Z"},
                               {"symbol", order.symbol},
                               {"asset_class", "us_equity"},
                               {"qty", order.qty},
                               {"filled_qty", order.filled_qty},
                               {"type", "limit"},
                               {"side", order.side},
                               {"time_in_force", "day"},
                               {"limit_price", order.limit_price},
                               {"status", order.status}};
        json_set_price(json, order.filled_avg_price);
        return json.dump();
    }

    static void json_set_price(nlohmann::json& json, const std::string& price) {
        json["filled_avg_price"] = price.empty() ? nlohmann::json(nullptr) : nlohmann::json(price);
    }

    vanta::HttpResponse post(const vanta::HttpRequest& request) {
        ++state_->posts;
        if (state_->next_post_status != 0) {
            const int status = state_->next_post_status;
            state_->next_post_status = 0;
            return vanta::HttpResponse{status, R"({"message":"refused"})", false, ""};
        }
        if (state_->drop_next_post) {
            state_->drop_next_post = false;
            return timeout();
        }

        const nlohmann::json body = nlohmann::json::parse(request.body);
        RestState::Order order;
        order.client_order_id = body["client_order_id"];
        order.symbol = body["symbol"];
        order.side = body["side"];
        order.qty = body["qty"];
        order.limit_price = body["limit_price"];
        state_->orders[order.client_order_id] = order;

        if (state_->lose_reply_next_post) {
            state_->lose_reply_next_post = false;
            return timeout();
        }
        return vanta::HttpResponse{200, orderJson(order), false, ""};
    }

    vanta::HttpResponse get(const vanta::HttpRequest& request) {
        ++state_->gets;
        const std::string marker = "client_order_id=";
        const std::string id = request.url.substr(request.url.find(marker) + marker.size());
        const auto found = state_->orders.find(id);
        if (found == state_->orders.end()) {
            return vanta::HttpResponse{404, R"({"code":40410000,"message":"order not found"})",
                                       false, ""};
        }
        return vanta::HttpResponse{200, orderJson(found->second), false, ""};
    }

    std::shared_ptr<RestState> state_;
};
