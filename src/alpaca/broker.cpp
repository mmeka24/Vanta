#include "vanta/alpaca/broker.hpp"

#include <cstdio>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

namespace vanta {

using nlohmann::json;

namespace {

bool isValidClientId(const std::string& id) {
    if (id.empty() || id.size() > 128) {
        return false;
    }
    for (const char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

// Short and printable, so a reply from the broker cannot flood or garble a log.
std::string tidy(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (out.size() >= 160) {
            break;
        }
        out += (c >= 32 && c < 127) ? c : ' ';
    }
    return out;
}

std::string serverMessage(const std::string& body) {
    const json parsed = json::parse(body, nullptr, /*allow_exceptions=*/false);
    if (parsed.is_object() && parsed.contains("message") && parsed["message"].is_string()) {
        return tidy(parsed["message"].get<std::string>());
    }
    return "";
}

OrderState mapStatus(const std::string& status) {
    if (status == "new" || status == "accepted" || status == "pending_new" ||
        status == "accepted_for_bidding" || status == "held" || status == "calculated" ||
        status == "pending_cancel" || status == "pending_replace") {
        return OrderState::kOpen;
    }
    if (status == "partially_filled") {
        return OrderState::kPartiallyFilled;
    }
    if (status == "filled") {
        return OrderState::kFilled;
    }
    if (status == "canceled" || status == "expired" || status == "done_for_day" ||
        status == "replaced") {
        return OrderState::kCanceled;
    }
    if (status == "rejected" || status == "suspended" || status == "stopped") {
        return OrderState::kRejected;
    }
    return OrderState::kUnknown;
}

// Whole shares written as a string of digits or as an integer.
std::optional<std::int64_t> readWholeNumber(const json& value) {
    if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        return number >= 0 ? std::optional<std::int64_t>(number) : std::nullopt;
    }
    if (value.is_string()) {
        const std::string text = value.get<std::string>();
        if (text.empty() || text.size() > 12) {
            return std::nullopt;
        }
        std::int64_t number = 0;
        for (const char c : text) {
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            number = number * 10 + (c - '0');
        }
        return number;
    }
    return std::nullopt;
}

}  // namespace

bool isPaperBaseUrl(std::string_view url) {
    if (!url.empty() && url.back() == '/') {
        url.remove_suffix(1);
    }
    return url == kPaperBaseUrl;
}

std::string formatLimitPrice(std::int64_t ticks) {
    char buffer[40];
    std::snprintf(buffer, sizeof buffer, "%lld.%02lld", static_cast<long long>(ticks / 10000),
                  static_cast<long long>((ticks % 10000) / 100));
    return buffer;
}

std::optional<std::int64_t> parseDecimalToTicks(std::string_view text) {
    std::size_t pos = 0;
    std::int64_t whole = 0;
    std::size_t whole_digits = 0;
    while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
        whole = whole * 10 + (text[pos] - '0');
        ++pos;
        if (++whole_digits > 9) {
            return std::nullopt;
        }
    }
    if (whole_digits == 0) {
        return std::nullopt;
    }

    std::int64_t fraction = 0;
    int fraction_digits = 0;
    bool round_up = false;
    if (pos < text.size() && text[pos] == '.') {
        ++pos;
        const std::size_t start = pos;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
            const int digit = text[pos] - '0';
            if (fraction_digits < 4) {
                fraction = fraction * 10 + digit;
                ++fraction_digits;
            } else if (fraction_digits == 4 && pos == start + 4) {
                round_up = digit >= 5;  // the 5th decimal decides the rounding
            }
            ++pos;
        }
        if (pos == start) {
            return std::nullopt;  // "5." has nothing after the dot
        }
    }
    if (pos != text.size()) {
        return std::nullopt;
    }
    for (; fraction_digits < 4; ++fraction_digits) {
        fraction *= 10;
    }
    return whole * 10000 + fraction + (round_up ? 1 : 0);
}

std::optional<OrderReport> parseOrderJson(std::string_view body) {
    const json order = json::parse(body, nullptr, /*allow_exceptions=*/false);
    if (!order.is_object() || !order.contains("id") || !order["id"].is_string() ||
        !order.contains("client_order_id") || !order["client_order_id"].is_string() ||
        !order.contains("status") || !order["status"].is_string()) {
        return std::nullopt;
    }

    OrderReport report;
    report.broker_order_id = order["id"].get<std::string>();
    report.client_order_id = order["client_order_id"].get<std::string>();
    report.state = mapStatus(order["status"].get<std::string>());

    // Fill numbers we cannot read mean we cannot trust the report.
    bool readable = true;
    if (order.contains("filled_qty") && !order["filled_qty"].is_null()) {
        const auto filled = readWholeNumber(order["filled_qty"]);
        if (filled) {
            report.filled_quantity = *filled;
        } else {
            readable = false;
        }
    }
    if (order.contains("filled_avg_price") && !order["filled_avg_price"].is_null()) {
        const json& price = order["filled_avg_price"];
        const std::optional<std::int64_t> ticks =
            price.is_string()   ? parseDecimalToTicks(price.get<std::string>())
            : price.is_number() ? parseDecimalToTicks(price.dump())
                                : std::nullopt;
        if (ticks) {
            report.filled_avg_price_ticks = *ticks;
        } else {
            readable = false;
        }
    }
    if (!readable) {
        report.state = OrderState::kUnknown;
    }
    return report;
}

AlpacaBroker::AlpacaBroker(IHttpTransport& transport, std::string key_id, std::string secret_key,
                           std::string base_url)
    : transport_(transport), key_id_(std::move(key_id)), secret_key_(std::move(secret_key)) {
    if (!isPaperBaseUrl(base_url)) {
        throw std::invalid_argument("the trading endpoint must be the Alpaca paper endpoint");
    }
    base_url_ = kPaperBaseUrl;
}

HttpRequest AlpacaBroker::makeRequest(std::string method, std::string path) const {
    HttpRequest request;
    request.method = std::move(method);
    request.url = base_url_ + path;
    request.headers = {{"APCA-API-KEY-ID", key_id_},
                       {"APCA-API-SECRET-KEY", secret_key_},
                       {"Content-Type", "application/json"},
                       {"Accept", "application/json"}};
    return request;
}

SubmitResult AlpacaBroker::submit(const OrderRequest& order) {
    if (!isValidClientId(order.client_order_id) || order.symbol.empty() || order.quantity < 1 ||
        order.limit_price_ticks < 100 || order.limit_price_ticks % 100 != 0) {
        return {BrokerError::kRejected, std::nullopt, "invalid order request; nothing was sent"};
    }

    const json body = {{"symbol", order.symbol},
                       {"qty", std::to_string(order.quantity)},
                       {"side", order.side == Side::kBuy ? "buy" : "sell"},
                       {"type", "limit"},
                       {"time_in_force", "day"},
                       {"limit_price", formatLimitPrice(order.limit_price_ticks)},
                       {"client_order_id", order.client_order_id}};
    HttpRequest request = makeRequest("POST", "/v2/orders");
    request.body = body.dump();

    const HttpResponse response = transport_.send(request);
    if (response.status == 0) {
        return {BrokerError::kUnknownOutcome, std::nullopt,
                response.timed_out ? "the request timed out" : "no reply: " + tidy(response.error)};
    }
    if (response.status >= 200 && response.status < 300) {
        auto report = parseOrderJson(response.body);
        if (report && report->client_order_id == order.client_order_id) {
            return {BrokerError::kNone, std::move(report), ""};
        }
        return {BrokerError::kUnknownOutcome, std::nullopt, "HTTP 2xx with an unreadable order"};
    }

    const std::string status = "HTTP " + std::to_string(response.status);
    if (response.status == 401 || response.status == 403) {
        return {BrokerError::kAuth, std::nullopt, status + ": the broker refused the keys"};
    }
    if (response.status == 400 || response.status == 404 || response.status == 422) {
        return {BrokerError::kRejected, std::nullopt, status + ": " + serverMessage(response.body)};
    }
    return {BrokerError::kUnknownOutcome, std::nullopt, status};
}

LookupResult AlpacaBroker::lookup(const std::string& client_order_id) {
    if (!isValidClientId(client_order_id)) {
        return {LookupOutcome::kUnavailable, std::nullopt, "invalid client order id"};
    }
    const HttpResponse response = transport_.send(
        makeRequest("GET", "/v2/orders:by_client_order_id?client_order_id=" + client_order_id));

    if (response.status == 0) {
        return {LookupOutcome::kUnavailable, std::nullopt,
                response.timed_out ? "the request timed out" : "no reply: " + tidy(response.error)};
    }
    if (response.status == 404) {
        return {LookupOutcome::kNotFound, std::nullopt, "the broker has no such order"};
    }
    if (response.status >= 200 && response.status < 300) {
        auto report = parseOrderJson(response.body);
        if (report && report->client_order_id == client_order_id) {
            return {LookupOutcome::kFound, std::move(report), ""};
        }
        return {LookupOutcome::kUnavailable, std::nullopt, "HTTP 2xx with an unreadable order"};
    }
    return {LookupOutcome::kUnavailable, std::nullopt, "HTTP " + std::to_string(response.status)};
}

}  // namespace vanta
