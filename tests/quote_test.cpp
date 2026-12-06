#include <catch2/catch_test_macros.hpp>

#include <string>

#include "vanta/alpaca/quote.hpp"

using vanta::parseQuotes;
using vanta::QuoteReject;

namespace {

// A quote message in Alpaca's shape, with the fields the tests care about.
std::string quote(const std::string& symbol, const std::string& bid, const std::string& ask,
                  const std::string& time = "2026-12-05T14:30:00.5Z") {
    return R"({"T":"q","S":")" + symbol + R"(","bx":"V","bp":)" + bid +
           R"(,"bs":1,"ax":"V","ap":)" + ask + R"(,"as":1,"c":["R"],"z":"C","t":")" + time +
           R"("})";
}

std::string array(const std::string& a) {
    return "[" + a + "]";
}

std::string array(const std::string& a, const std::string& b) {
    return "[" + a + "," + b + "]";
}

}  // namespace

TEST_CASE("a good quote becomes whole ticks and a nanosecond time", "[quote]") {
    const auto result = parseQuotes(array(quote("AAPL", "99.99", "100.01")), "AAPL");

    REQUIRE(result.quotes.size() == 1);
    CHECK(result.rejected.empty());
    CHECK(result.quotes[0].bid_ticks == 999'900);
    CHECK(result.quotes[0].ask_ticks == 1'000'100);
    CHECK(result.quotes[0].time_ns == 1'796'481'000'500'000'000);  // checked with Python datetime
}

TEST_CASE("prices convert exactly", "[quote]") {
    CHECK(parseQuotes(array(quote("AAPL", "190.25", "190.27")), "AAPL").quotes[0].bid_ticks ==
          1'902'500);
    CHECK(parseQuotes(array(quote("AAPL", "123.4567", "123.4568")), "AAPL").quotes[0].bid_ticks ==
          1'234'567);
    CHECK(parseQuotes(array(quote("AAPL", "0.0001", "0.0002")), "AAPL").quotes[0].bid_ticks == 1);
    CHECK(parseQuotes(array(quote("AAPL", "100", "101")), "AAPL").quotes[0].ask_ticks == 1'010'000);
}

TEST_CASE("trades are skipped and several quotes keep their order", "[quote]") {
    const std::string trade = R"({"T":"t","S":"AAPL","p":100.0,"s":10,"t":"2026-12-05T14:30:00Z"})";
    const auto result =
        parseQuotes("[" + quote("AAPL", "99.99", "100.01", "2026-12-05T14:30:00Z") + "," + trade +
                        "," + quote("AAPL", "100.00", "100.02", "2026-12-05T14:30:01Z") + "]",
                    "AAPL");

    REQUIRE(result.quotes.size() == 2);
    CHECK(result.rejected.empty());
    CHECK(result.quotes[0].bid_ticks == 999'900);
    CHECK(result.quotes[1].bid_ticks == 1'000'000);
    CHECK(result.quotes[1].time_ns - result.quotes[0].time_ns == 1'000'000'000);
}

TEST_CASE("a quote for another ticker is refused", "[quote][symbol]") {
    const auto result = parseQuotes(array(quote("MSFT", "400.00", "400.02")), "AAPL");
    CHECK(result.quotes.empty());
    REQUIRE(result.rejected.size() == 1);
    CHECK(result.rejected[0] == QuoteReject::kWrongSymbol);
}

TEST_CASE("a second ticker parses when it is the configured one", "[quote][symbol]") {
    const auto result = parseQuotes(array(quote("MSFT", "400.00", "400.02")), "MSFT");
    REQUIRE(result.quotes.size() == 1);
    CHECK(result.quotes[0].bid_ticks == 4'000'000);
}

TEST_CASE("crossed quotes are refused and locked quotes are kept", "[quote][crossed]") {
    const auto crossed = parseQuotes(array(quote("AAPL", "100.02", "100.01")), "AAPL");
    CHECK(crossed.quotes.empty());
    REQUIRE(crossed.rejected.size() == 1);
    CHECK(crossed.rejected[0] == QuoteReject::kCrossed);

    const auto locked = parseQuotes(array(quote("AAPL", "100.01", "100.01")), "AAPL");
    CHECK(locked.quotes.size() == 1);
}

TEST_CASE("malformed input is refused, never guessed at", "[quote][malformed]") {
    const std::string good = quote("AAPL", "99.99", "100.01");
    const std::string inputs[] = {
        "not json",
        "",
        good,                 // an object, not an array
        R"([{"S":"AAPL"}])",  // no T
        R"([{"T":"q"}])",     // no symbol
        array(R"({"T":"q","S":"AAPL","ap":100.01,"t":"2026-12-05T14:30:00Z"})"),  // no bid
        array(R"({"T":"q","S":"AAPL","bp":"99.99","ap":100.01,"t":"2026-12-05T14:30:00Z"})"),
        array(R"({"T":"q","S":"AAPL","bp":99.99,"ap":100.01})"),  // no time
        array(quote("AAPL", "99.99", "100.01", "yesterday")),     // bad time
        array(quote("AAPL", "0", "100.01")),                      // zero price
        array(quote("AAPL", "-1", "100.01")),                     // negative price
        array(quote("AAPL", "99.99", "100.00001")),               // finer than a tick
        array(quote("AAPL", "99.99", "1e30")),                    // absurd price
        "[42]",
    };
    for (const std::string& input : inputs) {
        CAPTURE(input);
        const auto result = parseQuotes(input, "AAPL");
        CHECK(result.quotes.empty());
        REQUIRE(result.rejected.size() == 1);
        CHECK(result.rejected[0] == QuoteReject::kMalformed);
    }
}

TEST_CASE("one bad quote does not hide a good one next to it", "[quote]") {
    const auto result = parseQuotes(
        array(quote("AAPL", "100.02", "100.01"), quote("AAPL", "99.99", "100.01")), "AAPL");
    CHECK(result.quotes.size() == 1);
    CHECK(result.rejected.size() == 1);
}
