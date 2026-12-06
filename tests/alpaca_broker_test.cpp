#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <string>

#include <nlohmann/json.hpp>

#include "fake_transport.hpp"
#include "vanta/alpaca/broker.hpp"

using namespace vanta;
using nlohmann::json;

namespace {

const std::string kKeyId = "test-key-id";
const std::string kSecret = "test-secret-value";

OrderRequest buyOrder() {
    return OrderRequest{"vanta-abc-1", "AAPL", Side::kBuy, 52, 1'357'700};  // $135.77
}

std::string orderJson(const std::string& status, const std::string& filled_qty = "0",
                      const std::string& avg_price = "null",
                      const std::string& client_id = "vanta-abc-1") {
    return R"({"id":"61e69015-8549-4bfd-b9c3-01e75843f47d","client_order_id":")" + client_id +
           R"(","status":")" + status + R"(","symbol":"AAPL","qty":"52","filled_qty":")" +
           filled_qty + R"(","filled_avg_price":)" + avg_price + "}";
}

std::string header(const HttpRequest& request, const std::string& name) {
    for (const auto& [key, value] : request.headers) {
        if (key == name) {
            return value;
        }
    }
    return "<missing>";
}

}  // namespace

TEST_CASE("only the paper endpoint is accepted", "[broker][paper]") {
    CHECK(isPaperBaseUrl("https://paper-api.alpaca.markets"));
    CHECK(isPaperBaseUrl("https://paper-api.alpaca.markets/"));

    for (const char* url :
         {"https://api.alpaca.markets",                     // the live endpoint
          "http://paper-api.alpaca.markets",                // not https
          "https://paper-api.alpaca.markets.evil.example",  // lookalike host
          "https://evil.example/https://paper-api.alpaca.markets",
          "https://paper-api.alpaca.markets/v2", "https://PAPER-API.alpaca.markets",
          "https://paper-api.alpaca.markets//", " https://paper-api.alpaca.markets", ""}) {
        CAPTURE(url);
        CHECK_FALSE(isPaperBaseUrl(url));
    }
}

TEST_CASE("building a broker for the live endpoint fails and leaks no keys", "[broker][paper]") {
    FakeTransport transport;
    try {
        AlpacaBroker broker(transport, kKeyId, kSecret, "https://api.alpaca.markets");
        FAIL("expected an exception");
    } catch (const std::invalid_argument& error) {
        const std::string message = error.what();
        CHECK(message.find(kKeyId) == std::string::npos);
        CHECK(message.find(kSecret) == std::string::npos);
    }
    CHECK(transport.requests.empty());
}

TEST_CASE("a buy is sent as a day limit order with the keys in headers", "[broker][submit]") {
    FakeTransport transport;
    transport.reply(200, orderJson("accepted"));
    AlpacaBroker broker(transport, kKeyId, kSecret);

    const SubmitResult result = broker.submit(buyOrder());
    REQUIRE(transport.requests.size() == 1);
    const HttpRequest& sent = transport.requests[0];

    CHECK(sent.method == "POST");
    CHECK(sent.url == "https://paper-api.alpaca.markets/v2/orders");
    CHECK(header(sent, "APCA-API-KEY-ID") == kKeyId);
    CHECK(header(sent, "APCA-API-SECRET-KEY") == kSecret);
    CHECK(header(sent, "Content-Type") == "application/json");

    const json body = json::parse(sent.body);
    CHECK(body["symbol"] == "AAPL");
    CHECK(body["qty"] == "52");
    CHECK(body["side"] == "buy");
    CHECK(body["type"] == "limit");
    CHECK(body["time_in_force"] == "day");
    CHECK(body["limit_price"] == "135.77");
    CHECK(body["client_order_id"] == "vanta-abc-1");

    CHECK(result.error == BrokerError::kNone);
    REQUIRE(result.report);
    CHECK(result.report->state == OrderState::kOpen);
}

TEST_CASE("a sell says sell and limit prices keep their cents", "[broker][submit]") {
    FakeTransport transport;
    transport.reply(200, orderJson("accepted"));
    AlpacaBroker broker(transport, kKeyId, kSecret);

    OrderRequest sell = buyOrder();
    sell.side = Side::kSell;
    sell.limit_price_ticks = 1'000'100;  // $100.01
    broker.submit(sell);
    const json body = json::parse(transport.requests[0].body);
    CHECK(body["side"] == "sell");
    CHECK(body["limit_price"] == "100.01");

    CHECK(formatLimitPrice(1'000'000) == "100.00");
    CHECK(formatLimitPrice(1'357'700) == "135.77");
    CHECK(formatLimitPrice(5'000) == "0.50");
}

TEST_CASE("an invalid order is refused without sending anything", "[broker][submit]") {
    FakeTransport transport;
    AlpacaBroker broker(transport, kKeyId, kSecret);

    OrderRequest bad_id = buyOrder();
    bad_id.client_order_id = "has a space";
    OrderRequest no_shares = buyOrder();
    no_shares.quantity = 0;
    OrderRequest sub_cent = buyOrder();
    sub_cent.limit_price_ticks = 1'357'750;  // $135.775 is not a whole cent
    OrderRequest no_price = buyOrder();
    no_price.limit_price_ticks = 0;
    OrderRequest no_symbol = buyOrder();
    no_symbol.symbol = "";

    for (const OrderRequest& order : {bad_id, no_shares, sub_cent, no_price, no_symbol}) {
        const SubmitResult result = broker.submit(order);
        CHECK(result.error == BrokerError::kRejected);
        CHECK_FALSE(result.report);
    }
    CHECK(transport.requests.empty());
}

TEST_CASE("order statuses map to states and fill numbers are read exactly", "[broker][parse]") {
    const std::pair<const char*, OrderState> statuses[] = {
        {"new", OrderState::kOpen},
        {"accepted", OrderState::kOpen},
        {"pending_new", OrderState::kOpen},
        {"partially_filled", OrderState::kPartiallyFilled},
        {"filled", OrderState::kFilled},
        {"canceled", OrderState::kCanceled},
        {"expired", OrderState::kCanceled},
        {"rejected", OrderState::kRejected},
        {"frobnicated", OrderState::kUnknown},
    };
    for (const auto& [status, state] : statuses) {
        CAPTURE(status);
        const auto report = parseOrderJson(orderJson(status));
        REQUIRE(report);
        CHECK(report->state == state);
    }

    const auto partial = parseOrderJson(orderJson("partially_filled", "20", R"("135.7")"));
    REQUIRE(partial);
    CHECK(partial->filled_quantity == 20);
    CHECK(partial->filled_avg_price_ticks == 1'357'000);

    const auto filled = parseOrderJson(orderJson("filled", "52", R"("135.7712")"));
    REQUIRE(filled);
    CHECK(filled->filled_avg_price_ticks == 1'357'712);
    CHECK(filled->broker_order_id == "61e69015-8549-4bfd-b9c3-01e75843f47d");
}

TEST_CASE("decimals round half up at the fourth place", "[broker][parse]") {
    CHECK(parseDecimalToTicks("100") == 1'000'000);
    CHECK(parseDecimalToTicks("135.77") == 1'357'700);
    CHECK(parseDecimalToTicks("135.7712") == 1'357'712);
    CHECK(parseDecimalToTicks("135.77124") == 1'357'712);  // 5th decimal 4: down
    CHECK(parseDecimalToTicks("135.77125") == 1'357'713);  // 5th decimal 5: up
    CHECK_FALSE(parseDecimalToTicks(""));
    CHECK_FALSE(parseDecimalToTicks("-1"));
    CHECK_FALSE(parseDecimalToTicks("1e3"));
    CHECK_FALSE(parseDecimalToTicks("5."));
    CHECK_FALSE(parseDecimalToTicks("abc"));
}

TEST_CASE("an order report we cannot fully read is marked unknown", "[broker][parse]") {
    CHECK(parseOrderJson(orderJson("filled", "lots", R"("135.7")"))->state == OrderState::kUnknown);
    CHECK(parseOrderJson(orderJson("filled", "52", R"("cheap")"))->state == OrderState::kUnknown);
    CHECK(parseOrderJson(orderJson("filled", "52"))->filled_avg_price_ticks == 0);  // null price

    CHECK_FALSE(parseOrderJson("not json"));
    CHECK_FALSE(parseOrderJson("[]"));
    CHECK_FALSE(parseOrderJson(R"({"id":"x","status":"filled"})"));  // no client order id
}

TEST_CASE("replies to a submit map to the right outcome", "[broker][submit][errors]") {
    struct Case {
        int status;
        std::string body;
        BrokerError expected;
    };

    const Case cases[] = {
        {401, R"({"message":"unauthorized"})", BrokerError::kAuth},
        {403, R"({"message":"forbidden"})", BrokerError::kAuth},
        {400, R"({"message":"bad request"})", BrokerError::kRejected},
        {404, R"({"message":"not found"})", BrokerError::kRejected},
        {422, R"({"message":"qty must be > 0"})", BrokerError::kRejected},
        {408, "", BrokerError::kUnknownOutcome},
        {429, R"({"message":"rate limited"})", BrokerError::kUnknownOutcome},
        {500, "oops", BrokerError::kUnknownOutcome},
        {503, "", BrokerError::kUnknownOutcome},
        {200, "this is not an order", BrokerError::kUnknownOutcome},
        {200, orderJson("accepted", "0", "null", "some-other-id"), BrokerError::kUnknownOutcome},
    };
    for (const Case& c : cases) {
        CAPTURE(c.status, c.body);
        FakeTransport transport;
        transport.reply(c.status, c.body);
        AlpacaBroker broker(transport, kKeyId, kSecret);

        const SubmitResult result = broker.submit(buyOrder());
        CHECK(result.error == c.expected);
        CHECK_FALSE(result.report);
        // A message we show comes from the broker's reply, never from our headers.
        CHECK(result.detail.find(kSecret) == std::string::npos);
        CHECK(result.detail.find(kKeyId) == std::string::npos);
    }
}

TEST_CASE("a timeout or a dead connection leaves the outcome unknown", "[broker][submit][errors]") {
    FakeTransport transport;
    AlpacaBroker broker(transport, kKeyId, kSecret);

    transport.replyTimeout();
    CHECK(broker.submit(buyOrder()).error == BrokerError::kUnknownOutcome);

    transport.replyNoConnection();
    const SubmitResult result = broker.submit(buyOrder());
    CHECK(result.error == BrokerError::kUnknownOutcome);
    CHECK(result.detail.find(kSecret) == std::string::npos);
}

TEST_CASE("lookup asks for the order by its client id", "[broker][lookup]") {
    FakeTransport transport;
    transport.reply(200, orderJson("partially_filled", "20", R"("135.7")"));
    AlpacaBroker broker(transport, kKeyId, kSecret);

    const LookupResult result = broker.lookup("vanta-abc-1");
    REQUIRE(transport.requests.size() == 1);
    CHECK(transport.requests[0].method == "GET");
    CHECK(transport.requests[0].url ==
          "https://paper-api.alpaca.markets/v2/"
          "orders:by_client_order_id?client_order_id=vanta-abc-1");
    CHECK(header(transport.requests[0], "APCA-API-KEY-ID") == kKeyId);

    CHECK(result.outcome == LookupOutcome::kFound);
    REQUIRE(result.report);
    CHECK(result.report->filled_quantity == 20);
}

TEST_CASE("lookup tells a missing order from a failed lookup", "[broker][lookup]") {
    FakeTransport transport;
    AlpacaBroker broker(transport, kKeyId, kSecret);

    transport.reply(404, R"({"message":"order not found"})");
    CHECK(broker.lookup("vanta-abc-1").outcome == LookupOutcome::kNotFound);

    for (const int status : {401, 403, 429, 500, 503}) {
        CAPTURE(status);
        transport.reply(status);
        CHECK(broker.lookup("vanta-abc-1").outcome == LookupOutcome::kUnavailable);
    }

    transport.replyTimeout();
    CHECK(broker.lookup("vanta-abc-1").outcome == LookupOutcome::kUnavailable);

    transport.reply(200, "garbage");
    CHECK(broker.lookup("vanta-abc-1").outcome == LookupOutcome::kUnavailable);

    // The id in the reply must be the one we asked about.
    transport.reply(200, orderJson("filled", "52", R"("135.7")", "someone-elses-order"));
    CHECK(broker.lookup("vanta-abc-1").outcome == LookupOutcome::kUnavailable);

    // A bad id is never sent.
    const std::size_t sent = transport.requests.size();
    CHECK(broker.lookup("bad id&x=1").outcome == LookupOutcome::kUnavailable);
    CHECK(transport.requests.size() == sent);
}
