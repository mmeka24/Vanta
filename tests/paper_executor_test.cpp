#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include "fake_broker.hpp"
#include "vanta/hedge/hedger.hpp"
#include "vanta/hedge/paper_executor.hpp"

using namespace vanta;

namespace {

constexpr std::int64_t kStart = 1'796'481'000'000'000'000;
constexpr std::int64_t kSecond = 1'000'000'000;

// A paper executor wired to a fake broker, with the events it reports collected.
struct Harness {
    FakeBroker broker;
    PaperExecutor executor;
    std::vector<HedgeEvent> events;
    std::int64_t now = kStart;
    bool link_up = true;
    bool data_gap = false;

    explicit Harness(PaperConfig config = {}) : executor("AAPL", config, broker, "run1") {}

    HedgeSink sink() {
        return [this](const HedgeEvent& event) { events.push_back(event); };
    }

    TradingContext context() const {
        TradingContext context;
        context.link_up = link_up;
        context.data_gap = data_gap;
        context.now_ns = now;
        return context;
    }

    DeltaReading reading(std::int64_t bid = 1'000'000, std::int64_t ask = 1'000'100,
                         std::int64_t age_ns = 1'000'000) const {
        DeltaReading reading;
        reading.quote_time_ns = now - age_ns;
        reading.bid_ticks = bid;
        reading.ask_ticks = ask;
        return reading;
    }

    void buy(std::int64_t quantity) {
        executor.onDecision(decide(quantity, 0, 0), reading(), context(), sink());
    }

    void sell(std::int64_t quantity) {
        executor.onDecision(decide(0, quantity, 0), reading(), context(), sink());
    }

    void poll() {
        executor.poll(context(), sink());
    }

    void advance(std::int64_t ns) {
        now += ns;
    }

    std::vector<ExecutionNotice> notices() const {
        std::vector<ExecutionNotice> notices;
        for (const HedgeEvent& event : events) {
            if (const auto* notice = std::get_if<ExecutionNotice>(&event)) {
                notices.push_back(*notice);
            }
        }
        return notices;
    }

    int count(ExecutionKind kind) const {
        int total = 0;
        for (const ExecutionNotice& notice : notices()) {
            total += notice.kind == kind ? 1 : 0;
        }
        return total;
    }

    std::string lastDetail(ExecutionKind kind) const {
        std::string detail;
        for (const ExecutionNotice& notice : notices()) {
            if (notice.kind == kind) {
                detail = notice.detail;
            }
        }
        return detail;
    }

    int fillEvents() const {
        int total = 0;
        for (const HedgeEvent& event : events) {
            total += std::holds_alternative<FillEvent>(event) ? 1 : 0;
        }
        return total;
    }

    const std::string& firstOrderId() const {
        return broker.submitted.at(0).client_order_id;
    }
};

}  // namespace

// ---------------------------------------------------------------- the order itself

TEST_CASE("a buy becomes a limit order at the ask and an ack changes nothing", "[paper]") {
    Harness h;
    h.buy(52);

    REQUIRE(h.broker.submitted.size() == 1);
    const OrderRequest& order = h.broker.submitted[0];
    CHECK(order.symbol == "AAPL");
    CHECK(order.side == Side::kBuy);
    CHECK(order.quantity == 52);
    CHECK(order.limit_price_ticks == 1'000'100);  // the ask
    CHECK(order.client_order_id == "vanta-run1-1");

    CHECK(h.count(ExecutionKind::kSubmitting) == 1);
    CHECK(h.count(ExecutionKind::kAccepted) == 1);
    // Accepted is not filled: nothing has changed hands.
    CHECK(h.executor.heldShares() == 0);
    CHECK(h.executor.cashTicks() == 0);
    CHECK(h.executor.hasOutstandingOrder());
    CHECK(h.fillEvents() == 0);
}

TEST_CASE("limit prices are whole cents, rounded toward a fill", "[paper]") {
    Harness h;
    h.executor.onDecision(decide(10, 0, 0), h.reading(999'950, 1'000'040), h.context(), h.sink());
    CHECK(h.broker.submitted.at(0).limit_price_ticks == 1'000'100);  // ask 100.0040 rounds up
    h.broker.setOrder(h.firstOrderId(), OrderState::kCanceled, 0, 0);
    h.advance(kSecond);
    h.poll();  // clears the first order

    // Build up shares to sell with an immediate fill.
    h.broker.accept_state = OrderState::kFilled;
    h.broker.accept_filled = 10;
    h.broker.accept_avg_price_ticks = 1'000'000;
    h.buy(10);
    h.executor.onDecision(decide(0, 10, 0), h.reading(999'950, 1'000'040), h.context(), h.sink());
    CHECK(h.broker.submitted.back().side == Side::kSell);
    CHECK(h.broker.submitted.back().limit_price_ticks == 999'900);  // bid 99.9950 rounds down
}

// ------------------------------------------------------------------- fills

TEST_CASE("a fill updates shares and cash", "[paper][fill]") {
    Harness h;
    h.broker.accept_state = OrderState::kFilled;
    h.broker.accept_filled = 52;
    h.broker.accept_avg_price_ticks = 1'000'100;
    h.buy(52);

    CHECK(h.executor.heldShares() == 52);
    CHECK(h.executor.cashTicks() == -52'005'200);  // 52 x $100.01
    CHECK_FALSE(h.executor.hasOutstandingOrder());
    CHECK(h.count(ExecutionKind::kFilled) == 1);
    REQUIRE(h.fillEvents() == 1);

    const auto* fill = std::get_if<FillEvent>(&h.events[1]);  // events: submitting, fill, filled
    REQUIRE(fill != nullptr);
    CHECK_FALSE(fill->simulated);
    CHECK(fill->fill.shares == 52);
    CHECK(fill->fill.price_ticks == 1'000'100);
    CHECK(fill->shares_after == 52);
}

TEST_CASE("a partial fill is applied, then the rest arrives", "[paper][fill]") {
    Harness h;
    h.broker.accept_state = OrderState::kPartiallyFilled;
    h.broker.accept_filled = 20;
    h.broker.accept_avg_price_ticks = 1'000'000;
    h.buy(52);

    CHECK(h.executor.heldShares() == 20);
    CHECK(h.executor.cashTicks() == -20'000'000);
    CHECK(h.executor.hasOutstandingOrder());  // still waiting for the other 32
    CHECK(h.count(ExecutionKind::kPartiallyFilled) == 1);

    // The broker now reports 52 filled with an average of $100.0050.
    h.broker.setOrder(h.firstOrderId(), OrderState::kFilled, 52, 1'000'050);
    h.advance(kSecond);
    h.poll();

    CHECK(h.executor.heldShares() == 52);
    // 52 x 1,000,050 = 52,002,600 in all; cash is exact, not a sum of rounded pieces.
    CHECK(h.executor.cashTicks() == -52'002'600);
    CHECK_FALSE(h.executor.hasOutstandingOrder());
    CHECK(h.fillEvents() == 2);
}

TEST_CASE("hearing the same fill twice does not add shares twice", "[paper][fill][duplicate]") {
    Harness h;
    h.broker.accept_state = OrderState::kPartiallyFilled;
    h.broker.accept_filled = 20;
    h.broker.accept_avg_price_ticks = 1'000'000;
    h.buy(52);

    for (int i = 0; i < 3; ++i) {  // the broker keeps reporting the same 20
        h.advance(kSecond);
        h.poll();
    }
    CHECK(h.executor.heldShares() == 20);
    CHECK(h.executor.cashTicks() == -20'000'000);
    CHECK(h.fillEvents() == 1);

    h.broker.setOrder(h.firstOrderId(), OrderState::kPartiallyFilled, 25, 1'000'000);
    h.advance(kSecond);
    h.poll();
    CHECK(h.executor.heldShares() == 25);  // only the 5 new shares were added
    CHECK(h.executor.cashTicks() == -25'000'000);
}

TEST_CASE("an order cancelled after a partial fill keeps the partial", "[paper][fill]") {
    Harness h;
    h.broker.accept_state = OrderState::kPartiallyFilled;
    h.broker.accept_filled = 20;
    h.broker.accept_avg_price_ticks = 1'000'000;
    h.buy(52);

    h.broker.setOrder(h.firstOrderId(), OrderState::kCanceled, 20, 1'000'000);
    h.advance(kSecond);
    h.poll();

    CHECK(h.executor.heldShares() == 20);
    CHECK_FALSE(h.executor.hasOutstandingOrder());
    CHECK(h.lastDetail(ExecutionKind::kCanceled) == "ended with 20 of 52 filled");
}

TEST_CASE("client order ids are unique", "[paper]") {
    Harness h;
    for (int i = 1; i <= 3; ++i) {
        h.broker.accept_state = OrderState::kFilled;
        h.broker.accept_filled = 10;
        h.broker.accept_avg_price_ticks = 1'000'000;
        h.buy(10);
    }
    REQUIRE(h.broker.submitted.size() == 3);
    CHECK(h.broker.submitted[0].client_order_id == "vanta-run1-1");
    CHECK(h.broker.submitted[1].client_order_id == "vanta-run1-2");
    CHECK(h.broker.submitted[2].client_order_id == "vanta-run1-3");
}

// ------------------------------------------------------------ one order at a time

TEST_CASE("a second decision does not stack an order on an open one", "[paper][stack]") {
    Harness h;
    h.buy(52);
    h.buy(52);
    h.sell(10);

    CHECK(h.broker.submitted.size() == 1);
    CHECK(h.count(ExecutionKind::kWaitingOnOrder) == 2);
}

// --------------------------------------------------------------- risk rejections

TEST_CASE("risk rejections are logged and send nothing", "[paper][risk]") {
    Harness h;

    // Stale quote.
    h.executor.onDecision(decide(52, 0, 0), h.reading(1'000'000, 1'000'100, 6 * kSecond),
                          h.context(), h.sink());
    CHECK(h.lastDetail(ExecutionKind::kRiskRejected) == describe(RiskReason::kStaleData));

    // Connection down.
    h.link_up = false;
    h.buy(52);
    CHECK(h.lastDetail(ExecutionKind::kRiskRejected) == describe(RiskReason::kLinkDown));
    h.link_up = true;

    // A gap in the data.
    h.data_gap = true;
    h.buy(52);
    CHECK(h.lastDetail(ExecutionKind::kRiskRejected) == describe(RiskReason::kDataGap));
    h.data_gap = false;

    // Bigger than the largest order.
    h.buy(150);
    CHECK(h.lastDetail(ExecutionKind::kRiskRejected) == describe(RiskReason::kOrderTooLarge));

    // Selling shares we do not have.
    h.sell(10);
    CHECK(h.lastDetail(ExecutionKind::kRiskRejected) == describe(RiskReason::kPositionLimit));

    CHECK(h.count(ExecutionKind::kRiskRejected) == 5);
    CHECK(h.broker.submitted.empty());
}

TEST_CASE("the position limit stops a buy that would go over", "[paper][risk]") {
    Harness h;
    h.broker.accept_state = OrderState::kFilled;
    h.broker.accept_filled = 60;
    h.broker.accept_avg_price_ticks = 1'000'000;
    h.buy(60);
    REQUIRE(h.executor.heldShares() == 60);

    h.buy(50);  // 110 shares would break the 100-share limit
    CHECK(h.lastDetail(ExecutionKind::kRiskRejected) == describe(RiskReason::kPositionLimit));
    CHECK(h.broker.submitted.size() == 1);
}

TEST_CASE("a disconnect blocks trading and a healthy link restores it", "[paper][risk][link]") {
    Harness h;
    h.link_up = false;
    h.buy(52);
    CHECK(h.broker.submitted.empty());

    h.link_up = true;
    h.buy(52);
    CHECK(h.broker.submitted.size() == 1);
}

// ------------------------------------------------------- uncertain order outcomes

TEST_CASE("a timeout after the broker took the order is reconciled, not retried",
          "[paper][timeout]") {
    Harness h;
    h.broker.on_submit = FakeBroker::OnSubmit::kTimeoutButPlaced;
    h.buy(52);

    CHECK(h.count(ExecutionKind::kUnconfirmed) == 1);
    CHECK(h.executor.hasOutstandingOrder());
    CHECK(h.executor.heldShares() == 0);

    // A new decision must not send another order while the first is unknown.
    h.buy(52);
    CHECK(h.broker.submitted.size() == 1);
    CHECK(h.count(ExecutionKind::kWaitingOnOrder) == 1);

    // Asking too soon does nothing; the broker is asked at most once a second.
    h.poll();
    CHECK(h.broker.lookup_calls == 0);

    h.advance(kSecond);
    h.poll();
    CHECK(h.broker.lookup_calls == 1);
    CHECK(h.count(ExecutionKind::kReconciled) == 1);
    CHECK(h.executor.hasOutstandingOrder());  // known now, and still open

    // It then fills at the broker, and the next look picks that up.
    h.broker.setOrder(h.firstOrderId(), OrderState::kFilled, 52, 1'000'100);
    h.advance(kSecond);
    h.poll();
    CHECK(h.executor.heldShares() == 52);
    CHECK_FALSE(h.executor.hasOutstandingOrder());
    CHECK(h.broker.submitted.size() == 1);  // never sent twice
}

TEST_CASE("a timeout where the order never arrived is cleared and may be tried again",
          "[paper][timeout]") {
    Harness h;
    h.broker.on_submit = FakeBroker::OnSubmit::kTimeoutNotPlaced;
    h.buy(52);
    CHECK(h.executor.hasOutstandingOrder());

    h.advance(kSecond);
    h.poll();
    CHECK(h.count(ExecutionKind::kNotPlaced) == 1);
    CHECK_FALSE(h.executor.hasOutstandingOrder());

    h.broker.on_submit = FakeBroker::OnSubmit::kAccept;
    h.buy(52);
    REQUIRE(h.broker.submitted.size() == 2);
    CHECK(h.broker.submitted[0].client_order_id != h.broker.submitted[1].client_order_id);
}

TEST_CASE("while the broker cannot be asked, nothing is sent, and eventually trading stops",
          "[paper][timeout]") {
    Harness h;
    h.broker.on_submit = FakeBroker::OnSubmit::kTimeoutButPlaced;
    h.broker.lookups_fail = true;
    h.buy(52);

    h.advance(kSecond);
    h.poll();
    CHECK(h.count(ExecutionKind::kReconcileFailed) == 1);
    h.buy(52);
    CHECK(h.broker.submitted.size() == 1);
    CHECK_FALSE(h.executor.tradingDisabled());

    h.advance(130 * kSecond);  // past the two-minute limit
    h.poll();
    CHECK(h.executor.tradingDisabled());
    CHECK(h.count(ExecutionKind::kTradingDisabled) == 1);

    h.buy(52);
    CHECK(h.count(ExecutionKind::kBlocked) == 1);
    CHECK(h.broker.submitted.size() == 1);
}

// -------------------------------------------------------- refusals and bad reports

TEST_CASE("an order the broker rejects is cleared and the next one can go", "[paper][broker]") {
    Harness h;
    h.broker.on_submit = FakeBroker::OnSubmit::kRejectOrder;
    h.buy(52);

    CHECK(h.count(ExecutionKind::kBrokerRejected) == 1);
    CHECK_FALSE(h.executor.hasOutstandingOrder());
    CHECK(h.executor.heldShares() == 0);
    CHECK_FALSE(h.executor.tradingDisabled());

    h.broker.on_submit = FakeBroker::OnSubmit::kAccept;
    h.buy(52);
    CHECK(h.broker.submitted.size() == 2);
}

TEST_CASE("refused keys turn trading off", "[paper][broker]") {
    Harness h;
    h.broker.on_submit = FakeBroker::OnSubmit::kAuthFail;
    h.buy(52);

    CHECK(h.executor.tradingDisabled());
    CHECK(h.executor.disabledReason().find("keys") != std::string::npos);

    h.buy(52);
    CHECK(h.broker.submitted.size() == 1);
    CHECK(h.count(ExecutionKind::kBlocked) == 1);
}

TEST_CASE("a report we cannot trust turns trading off", "[paper][broker]") {
    SECTION("an unrecognised status") {
        Harness h;
        h.broker.accept_state = OrderState::kUnknown;
        h.buy(52);
        CHECK(h.executor.tradingDisabled());
        CHECK(h.executor.heldShares() == 0);
    }
    SECTION("more shares filled than were ordered") {
        Harness h;
        h.broker.accept_state = OrderState::kPartiallyFilled;
        h.broker.accept_filled = 60;
        h.broker.accept_avg_price_ticks = 1'000'000;
        h.buy(52);
        CHECK(h.executor.tradingDisabled());
        CHECK(h.executor.heldShares() == 0);  // the bad numbers were not applied
    }
    SECTION("filled shares with no price") {
        Harness h;
        h.broker.accept_state = OrderState::kFilled;
        h.broker.accept_filled = 52;
        h.broker.accept_avg_price_ticks = 0;
        h.buy(52);
        CHECK(h.executor.tradingDisabled());
        CHECK(h.executor.heldShares() == 0);
    }
    SECTION("a filled status that does not match the quantity") {
        Harness h;
        h.broker.accept_state = OrderState::kFilled;
        h.broker.accept_filled = 40;
        h.broker.accept_avg_price_ticks = 1'000'000;
        h.buy(52);
        CHECK(h.executor.tradingDisabled());
    }
    SECTION("a fill total that goes backwards") {
        Harness h;
        h.broker.accept_state = OrderState::kPartiallyFilled;
        h.broker.accept_filled = 20;
        h.broker.accept_avg_price_ticks = 1'000'000;
        h.buy(52);
        h.broker.setOrder(h.firstOrderId(), OrderState::kPartiallyFilled, 10, 1'000'000);
        h.advance(kSecond);
        h.poll();
        CHECK(h.executor.tradingDisabled());
        CHECK(h.executor.heldShares() == 20);  // what was counted stays counted
    }
    SECTION("an accepted order that disappears") {
        Harness h;
        h.buy(52);
        h.broker.orders.clear();
        h.advance(kSecond);
        h.poll();
        CHECK(h.executor.tradingDisabled());
    }
}

TEST_CASE("fills for an order in flight are still recorded after trading turns off",
          "[paper][broker]") {
    Harness h;
    h.broker.accept_state = OrderState::kPartiallyFilled;
    h.broker.accept_filled = 20;
    h.broker.accept_avg_price_ticks = 1'000'000;
    h.buy(52);

    h.broker.lookups_fail = true;
    h.advance(130 * kSecond);
    h.poll();  // too long unresolved: trading off
    REQUIRE(h.executor.tradingDisabled());

    h.broker.lookups_fail = false;
    h.broker.setOrder(h.firstOrderId(), OrderState::kFilled, 52, 1'000'000);
    h.advance(kSecond);
    h.poll();
    CHECK(h.executor.heldShares() == 52);  // the position stays right
}

// ------------------------------------------------------------------ switch and setup

TEST_CASE("with orders disabled nothing reaches the broker", "[paper][disabled]") {
    FakeBroker broker;
    const auto executor = makeExecutor(false, "AAPL", PaperConfig{}, &broker, "run1");

    DeltaReading reading;
    reading.bid_ticks = 1'000'000;
    reading.ask_ticks = 1'000'100;
    executor->onDecision(decide(52, 0, 5), reading, TradingContext{true, false, kStart}, {});

    CHECK(executor->mode() == ExecutionMode::kLogOnly);
    CHECK(broker.submitted.empty());
    CHECK(broker.lookup_calls == 0);
}

TEST_CASE("enabling orders needs a broker, and then it is a paper executor", "[paper][disabled]") {
    CHECK_THROWS_AS(makeExecutor(true, "AAPL", PaperConfig{}, nullptr, "run1"),
                    std::invalid_argument);

    FakeBroker broker;
    CHECK(makeExecutor(true, "AAPL", PaperConfig{}, &broker, "run1")->mode() ==
          ExecutionMode::kPaper);
}

TEST_CASE("the executor refuses a bad symbol or run id", "[paper]") {
    FakeBroker broker;
    CHECK_THROWS_AS(PaperExecutor("", PaperConfig{}, broker, "run1"), std::invalid_argument);
    CHECK_THROWS_AS(PaperExecutor("AAPL", PaperConfig{}, broker, ""), std::invalid_argument);
    CHECK_THROWS_AS(PaperExecutor("AAPL", PaperConfig{}, broker, "run 1"), std::invalid_argument);
    CHECK_THROWS_AS(PaperExecutor("AAPL", PaperConfig{}, broker, "run-1"), std::invalid_argument);
}

TEST_CASE("order events format as one readable line", "[paper][format]") {
    CHECK(formatHedgeEvent(ExecutionNotice{ExecutionKind::kSubmitting, "vanta-run1-1",
                                           "buy 52 AAPL limit 100.0100"}) ==
          "execution submitting order=vanta-run1-1 buy 52 AAPL limit 100.0100");
    CHECK(formatHedgeEvent(ExecutionNotice{ExecutionKind::kBlocked, "", "trading is off: x"}) ==
          "execution blocked trading is off: x");
    CHECK(formatHedgeEvent(ExecutionNotice{ExecutionKind::kReconciled, "id", ""}) ==
          "execution reconciled order=id");
}
