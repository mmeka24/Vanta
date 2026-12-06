// The whole chain, with only the network replaced:
//   TickQueue -> Hedger -> PaperExecutor -> AlpacaBroker -> (a pretend Alpaca)

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "fake_alpaca_rest.hpp"
#include "manual_clock.hpp"
#include "vanta/hedge/hedger.hpp"
#include "vanta/hedge/trading.hpp"

using namespace vanta;

namespace {

// 2026-12-05T14:30:00.5Z, and the same instant 30 days later (checked with Python).
constexpr std::int64_t kQuoteTime = 1'796'481'000'500'000'000;
constexpr std::int64_t kSecond = 1'000'000'000;

const std::string kKeyId = "test-key-id";
const std::string kSecret = "test-secret-value";

// A quote whose time is `second` seconds after the first one.
std::string quoteAt(int second, double mid) {
    char bid[32];
    char ask[32];
    std::snprintf(bid, sizeof bid, "%.2f", mid - 0.01);
    std::snprintf(ask, sizeof ask, "%.2f", mid + 0.01);
    char when[32];
    std::snprintf(when, sizeof when, "%02d", second);
    return std::string(R"([{"T":"q","S":"AAPL","bp":)") + bid + R"(,"ap":)" + ask +
           R"(,"t":"2026-12-05T14:30:)" + when + R"(.5Z"}])";
}

// Everything wired together. The clock and the pretend Alpaca are the test's to move.
struct Rig {
    std::shared_ptr<RestState> rest = std::make_shared<RestState>();
    ManualClock clock{kQuoteTime};
    TickQueue ticks{64};
    TradingStack stack;
    std::unique_ptr<Hedger> hedger;
    std::vector<HedgeEvent> events;

    explicit Rig(bool orders_enabled) {
        HedgeConfig hedge;
        hedge.strike_ticks = 1'000'000;  // $100
        hedge.expiration_ns = kQuoteTime + 30LL * 86400 * kSecond;
        hedge.band_shares = 5;
        hedge.orders_enabled = orders_enabled;
        const AlpacaConfig alpaca{"wss://example.test", kKeyId, kSecret, "test", "AAPL"};

        stack = makeTradingStack(hedge, alpaca, "run1", std::make_unique<FakeAlpacaRest>(rest));
        hedger =
            std::make_unique<Hedger>("AAPL", hedge, clock, ticks, *stack.executor,
                                     [this](const HedgeEvent& event) { events.push_back(event); });
        ticks.markLinkUp();
    }

    // A tick `second` seconds in, with the clock moved to match.
    void tick(int second, double mid) {
        clock.set(kQuoteTime + second * kSecond);
        hedger->onTick(Tick{0, quoteAt(second, mid)});
    }

    std::vector<std::string> lines() const {
        std::vector<std::string> lines;
        for (const HedgeEvent& event : events) {
            lines.push_back(formatHedgeEvent(event));
        }
        return lines;
    }

    bool logged(const std::string& text) const {
        for (const std::string& line : lines()) {
            if (line.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    // Neither the key nor the secret may ever show up in what is logged.
    void checkNoSecretsLogged() const {
        for (const std::string& line : lines()) {
            CHECK(line.find(kSecret) == std::string::npos);
            CHECK(line.find(kKeyId) == std::string::npos);
        }
    }
};

}  // namespace

TEST_CASE("quote to order to fill to position, through every layer", "[integration]") {
    Rig rig(true);

    // A quote at the money: delta 0.517, so the target is 52 shares.
    rig.tick(0, 100.0);
    REQUIRE(rig.rest->posts == 1);
    const nlohmann::json body = nlohmann::json::parse(rig.rest->requests[0].body);
    CHECK(body["side"] == "buy");
    CHECK(body["qty"] == "52");
    CHECK(body["limit_price"] == "100.01");  // the ask
    CHECK(body["client_order_id"] == "vanta-run1-1");
    CHECK(rig.logged("rebalance buy 52"));  // an order, not a "would"
    CHECK(rig.logged("execution submitting"));
    CHECK(rig.logged("execution accepted"));
    CHECK(rig.stack.executor->heldShares() == 0);  // accepted is not filled

    // A second later the order is still open. The hedger still wants the same
    // shares, but it does not stack a second order on top.
    rig.tick(1, 100.0);
    CHECK(rig.rest->posts == 1);
    CHECK(rig.logged("execution waiting_on_order"));
    CHECK(rig.stack.executor->heldShares() == 0);

    // The order fills at the broker; the next look picks it up.
    rig.rest->setOrder("vanta-run1-1", "filled", "52", "100.0100");
    rig.tick(2, 100.0);
    CHECK(rig.stack.executor->heldShares() == 52);
    CHECK(rig.stack.executor->cashTicks() == -52'005'200);  // 52 x $100.01
    CHECK(rig.logged("fill paper order=vanta-run1-1 shares=+52"));
    CHECK(rig.logged("execution filled"));
    CHECK(rig.logged("rebalance hold"));  // now at the target
    CHECK(rig.rest->posts == 1);

    // The stock jumps: delta rises, the target moves to 59, and a second order goes out.
    rig.tick(3, 101.5);
    CHECK(rig.rest->posts == 2);
    CHECK(nlohmann::json::parse(rig.rest->requests.back().body)["qty"] == "7");
    CHECK(nlohmann::json::parse(rig.rest->requests.back().body)["client_order_id"] ==
          "vanta-run1-2");

    rig.checkNoSecretsLogged();
}

TEST_CASE("a lost reply after the broker took the order is found again, not resent",
          "[integration][timeout]") {
    Rig rig(true);
    rig.rest->lose_reply_next_post = true;

    rig.tick(0, 100.0);
    REQUIRE(rig.rest->posts == 1);
    CHECK(rig.logged("execution unconfirmed"));
    CHECK(rig.stack.executor->heldShares() == 0);

    // The very next tick must not send again.
    rig.tick(1, 100.0);
    CHECK(rig.rest->posts == 1);
    CHECK(rig.logged("execution reconciled"));
    CHECK(rig.rest->gets >= 1);

    rig.rest->setOrder("vanta-run1-1", "filled", "52", "100.0100");
    rig.tick(2, 100.0);
    CHECK(rig.stack.executor->heldShares() == 52);
    CHECK(rig.rest->posts == 1);  // sent exactly once, ever
    rig.checkNoSecretsLogged();
}

TEST_CASE("a lost order is not assumed to exist, and a new one is sent", "[integration][timeout]") {
    Rig rig(true);
    rig.rest->drop_next_post = true;

    rig.tick(0, 100.0);
    CHECK(rig.rest->posts == 1);
    CHECK(rig.logged("execution unconfirmed"));

    // The broker has no such order, so it is cleared and the same tick decides again.
    rig.tick(1, 100.0);
    CHECK(rig.logged("execution not_placed"));
    CHECK(rig.rest->posts == 2);
    CHECK(rig.rest->requests.back().body.find("vanta-run1-2") != std::string::npos);
    rig.checkNoSecretsLogged();
}

TEST_CASE("refused keys stop all trading", "[integration][auth]") {
    Rig rig(true);
    rig.rest->next_post_status = 401;

    rig.tick(0, 100.0);
    CHECK(rig.logged("execution trading_disabled"));
    CHECK(rig.rest->posts == 1);

    rig.tick(1, 100.0);
    rig.tick(2, 101.5);
    CHECK(rig.rest->posts == 1);  // nothing more is ever sent
    CHECK(rig.logged("execution blocked"));
    rig.checkNoSecretsLogged();
}

TEST_CASE("an order the broker rejects does not stop later orders", "[integration][broker]") {
    Rig rig(true);
    rig.rest->next_post_status = 422;

    rig.tick(0, 100.0);
    CHECK(rig.logged("execution broker_rejected"));

    rig.tick(1, 100.0);
    CHECK(rig.rest->posts == 2);  // tried again with a fresh order
    rig.checkNoSecretsLogged();
}

TEST_CASE("a dropped connection blocks orders all the way from the tick queue",
          "[integration][link]") {
    Rig rig(true);

    rig.ticks.markLinkDown();  // the market-data connection is down
    rig.tick(0, 100.0);
    CHECK(rig.logged("market data connection dropped"));
    CHECK(rig.logged("execution risk_rejected"));
    CHECK(rig.rest->posts == 0);

    // Back up. That first decision used up the gap flag, so the next one is clean.
    rig.ticks.markLinkUp();
    rig.tick(1, 100.0);
    CHECK(rig.rest->posts == 1);
    rig.checkNoSecretsLogged();
}

TEST_CASE("a drop that healed before the hedger looked still blocks one decision",
          "[integration][link]") {
    Rig rig(true);

    rig.ticks.markLinkDown();
    rig.ticks.markLinkUp();  // down and up again between two ticks
    rig.tick(0, 100.0);

    CHECK(rig.logged("market data connection dropped"));
    CHECK(rig.logged("market data has a gap"));
    CHECK(rig.rest->posts == 0);

    rig.tick(1, 100.0);
    CHECK(rig.rest->posts == 1);
}

TEST_CASE("dropped ticks block the next order the same way", "[integration][link]") {
    Rig rig(true);
    for (int i = 0; i < 70; ++i) {  // the queue holds 64, so the rest are dropped
        rig.ticks.publish(Tick{0, "filler"});
    }
    REQUIRE(rig.ticks.dropped() > 0);

    rig.tick(0, 100.0);
    CHECK(rig.logged("dropped ticks"));
    CHECK(rig.logged("market data has a gap"));
    CHECK(rig.rest->posts == 0);
}

TEST_CASE("with orders off the whole run never touches the broker", "[integration][disabled]") {
    Rig rig(false);

    for (int second = 0; second < 6; ++second) {
        rig.tick(second, 100.0 + second);
    }
    rig.hedger->finish();

    CHECK(rig.stack.transport == nullptr);
    CHECK(rig.rest->posts == 0);
    CHECK(rig.rest->gets == 0);
    CHECK(rig.rest->requests.empty());
    CHECK(rig.logged("rebalance would buy"));  // decisions are still made and logged
    CHECK_FALSE(rig.logged("execution"));
}

TEST_CASE("a stale quote never becomes an order", "[integration][stale]") {
    Rig rig(true);

    rig.clock.set(kQuoteTime + 10 * kSecond);  // ten seconds after the quote
    rig.hedger->onTick(Tick{0, quoteAt(0, 100.0)});

    CHECK(rig.logged("skipped quote reason=stale"));
    CHECK(rig.rest->posts == 0);
}

TEST_CASE("every kind of event has a readable log line", "[integration][format]") {
    std::vector<HedgeEvent> events = {
        DeltaReading{},
        QuoteSkipped{SkipReason::kOutOfOrder, 1},
        QuoteSkipped{SkipReason::kExpired, 1},
        QuoteSkipped{SkipReason::kStaleQuote, 1},
        QuoteRejected{QuoteReject::kMalformed},
        QuoteRejected{QuoteReject::kWrongSymbol},
        QuoteRejected{QuoteReject::kCrossed},
        DroppedTicks{1},
        LinkDown{1},
        RebalanceDecision{},
        FillEvent{},
    };
    for (const ExecutionKind kind :
         {ExecutionKind::kSubmitting, ExecutionKind::kAccepted, ExecutionKind::kPartiallyFilled,
          ExecutionKind::kFilled, ExecutionKind::kCanceled, ExecutionKind::kBrokerRejected,
          ExecutionKind::kRiskRejected, ExecutionKind::kWaitingOnOrder, ExecutionKind::kUnconfirmed,
          ExecutionKind::kReconciled, ExecutionKind::kNotPlaced, ExecutionKind::kReconcileFailed,
          ExecutionKind::kTradingDisabled, ExecutionKind::kBlocked}) {
        events.emplace_back(ExecutionNotice{kind, "id", "detail"});
    }

    for (const HedgeEvent& event : events) {
        const std::string line = formatHedgeEvent(event);
        CAPTURE(line);
        CHECK_FALSE(line.empty());
        CHECK(line.find("unknown") == std::string::npos);
    }
}
