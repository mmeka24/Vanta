#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "fake_transport.hpp"
#include "vanta/hedge/paper_executor.hpp"
#include "vanta/hedge/trading.hpp"

using namespace vanta;
using nlohmann::json;

namespace {

constexpr std::int64_t kNow = 1'796'481'000'000'000'000;

const std::string kKeyId = "test-key-id";
const std::string kSecret = "test-secret-value";

AlpacaConfig alpacaConfig() {
    return AlpacaConfig{"wss://example.test", kKeyId, kSecret, "test", "AAPL"};
}

HedgeConfig hedgeConfig(bool orders_enabled) {
    HedgeConfig config;
    config.strike_ticks = 1'000'000;
    config.expiration_ns = kNow + 30LL * 86400 * 1'000'000'000;
    config.orders_enabled = orders_enabled;
    return config;
}

std::string acceptedOrder(const std::string& client_id) {
    return R"({"id":"abc-123","client_order_id":")" + client_id +
           R"(","status":"accepted","filled_qty":"0","filled_avg_price":null})";
}

DeltaReading reading(std::int64_t age_ns = 1'000'000) {
    DeltaReading reading;
    reading.quote_time_ns = kNow - age_ns;
    reading.bid_ticks = 1'000'000;
    reading.ask_ticks = 1'000'100;
    return reading;
}

TradingContext context() {
    return TradingContext{true, false, kNow};
}

}  // namespace

TEST_CASE("with orders off no transport or broker is built and nothing is sent", "[trading]") {
    std::vector<HttpRequest> sent;  // the stack drops an unused transport, so keep our own log
    auto fake = std::make_unique<FakeTransport>();
    fake->shared_log = &sent;

    TradingStack stack =
        makeTradingStack(hedgeConfig(false), alpacaConfig(), "run1", std::move(fake));

    CHECK(stack.transport == nullptr);
    CHECK(stack.broker == nullptr);
    REQUIRE(stack.executor != nullptr);
    CHECK(stack.executor->mode() == ExecutionMode::kLogOnly);

    stack.executor->onDecision(decide(52, 0, 5), reading(), context(), {});
    stack.executor->poll(context(), {});
    CHECK(sent.empty());
}

TEST_CASE("with orders on the executor sends a real paper order through the broker", "[trading]") {
    auto fake = std::make_unique<FakeTransport>();
    FakeTransport* transport = fake.get();
    transport->reply(200, acceptedOrder("vanta-run1-1"));

    TradingStack stack =
        makeTradingStack(hedgeConfig(true), alpacaConfig(), "run1", std::move(fake));

    REQUIRE(stack.broker != nullptr);
    CHECK(stack.executor->mode() == ExecutionMode::kPaper);

    stack.executor->onDecision(decide(52, 0, 5), reading(), context(), {});

    REQUIRE(transport->requests.size() == 1);
    const HttpRequest& sent = transport->requests[0];
    CHECK(sent.url == "https://paper-api.alpaca.markets/v2/orders");
    const json body = json::parse(sent.body);
    CHECK(body["symbol"] == "AAPL");
    CHECK(body["qty"] == "52");
    CHECK(body["side"] == "buy");
    CHECK(body["client_order_id"] == "vanta-run1-1");

    // The keys in the headers are the ones from the Alpaca config.
    bool key_sent = false;
    bool secret_sent = false;
    for (const auto& [name, value] : sent.headers) {
        key_sent = key_sent || (name == "APCA-API-KEY-ID" && value == kKeyId);
        secret_sent = secret_sent || (name == "APCA-API-SECRET-KEY" && value == kSecret);
    }
    CHECK(key_sent);
    CHECK(secret_sent);
}

TEST_CASE("the configured limits reach the executor", "[trading]") {
    HedgeConfig hedge = hedgeConfig(true);
    hedge.max_order_shares = 40;
    hedge.max_quote_age_ns = 2'000'000'000;

    auto fake = std::make_unique<FakeTransport>();
    FakeTransport* transport = fake.get();
    transport->reply(200, acceptedOrder("vanta-run1-1"));
    TradingStack stack = makeTradingStack(hedge, alpacaConfig(), "run1", std::move(fake));

    stack.executor->onDecision(decide(52, 0, 5), reading(), context(), {});  // over 40 shares
    CHECK(transport->requests.empty());

    stack.executor->onDecision(decide(40, 0, 5), reading(3'000'000'000), context(), {});  // 3 s old
    CHECK(transport->requests.empty());

    stack.executor->onDecision(decide(40, 0, 5), reading(), context(), {});  // fine
    CHECK(transport->requests.size() == 1);
}

TEST_CASE("a trading endpoint other than paper is refused and no keys leak", "[trading][paper]") {
    HedgeConfig hedge = hedgeConfig(true);
    hedge.trading_url = "https://api.alpaca.markets";

    std::vector<HttpRequest> sent;
    auto fake = std::make_unique<FakeTransport>();
    fake->shared_log = &sent;
    try {
        makeTradingStack(hedge, alpacaConfig(), "run1", std::move(fake));
        FAIL("expected an exception");
    } catch (const std::invalid_argument& error) {
        const std::string message = error.what();
        CHECK(message.find(kKeyId) == std::string::npos);
        CHECK(message.find(kSecret) == std::string::npos);
    }
    CHECK(sent.empty());
}

TEST_CASE("a bad run id is refused when orders are on", "[trading]") {
    CHECK_THROWS_AS(makeTradingStack(hedgeConfig(true), alpacaConfig(), "run-1",
                                     std::make_unique<FakeTransport>()),
                    std::invalid_argument);
}
