#include <catch2/catch_test_macros.hpp>

#include <string>

#include <nlohmann/json.hpp>

#include "vanta/alpaca/protocol.hpp"

using nlohmann::json;
using vanta::AlpacaMessage;
using vanta::classifyMessage;

namespace {

const vanta::AlpacaConfig kConfig{"wss://stream.example.test", "my-key", "my-secret", "test",
                                  "AAPL"};

}  // namespace

TEST_CASE("auth message carries the keys; subscribe message does not", "[alpaca][protocol]") {
    const json auth = json::parse(vanta::makeAuthMessage(kConfig));
    CHECK(auth == json{{"action", "auth"}, {"key", "my-key"}, {"secret", "my-secret"}});

    const std::string subscribe = vanta::makeSubscribeMessage(kConfig);
    CHECK(json::parse(subscribe) ==
          json{{"action", "subscribe"}, {"quotes", {"AAPL"}}, {"trades", {"AAPL"}}});
    CHECK(subscribe.find("my-secret") == std::string::npos);
}

TEST_CASE("messages are classified by their T field", "[alpaca][protocol]") {
    CHECK(classifyMessage(R"([{"T":"success","msg":"connected"}])", "AAPL").kind ==
          AlpacaMessage::kControl);
    CHECK(classifyMessage(R"([{"T":"success","msg":"authenticated"}])", "AAPL").kind ==
          AlpacaMessage::kAuthenticated);
    CHECK(classifyMessage(R"([{"T":"subscription","quotes":["AAPL"]}])", "AAPL").kind ==
          AlpacaMessage::kSubscribed);
    CHECK(classifyMessage(R"([{"T":"q","S":"AAPL"}])", "AAPL").kind == AlpacaMessage::kMarketData);
    CHECK(classifyMessage(R"([{"T":"t","S":"AAPL"},{"T":"q","S":"AAPL"}])", "AAPL").kind ==
          AlpacaMessage::kMarketData);
}

TEST_CASE("errors, wrong symbols, and bad JSON are rejected", "[alpaca][protocol]") {
    const auto error = classifyMessage(R"([{"T":"error","code":402,"msg":"auth failed"}])", "AAPL");
    CHECK(error.kind == AlpacaMessage::kError);
    CHECK(error.detail == "auth failed");

    CHECK(classifyMessage(R"([{"T":"q","S":"MSFT"}])", "AAPL").kind == AlpacaMessage::kError);
    CHECK(classifyMessage(R"([{"T":"q","S":"MSFT"}])", "MSFT").kind == AlpacaMessage::kMarketData);
    CHECK(classifyMessage("not json", "AAPL").kind == AlpacaMessage::kMalformed);
    CHECK(classifyMessage(R"({"T":"q","S":"AAPL"})", "AAPL").kind == AlpacaMessage::kMalformed);
    CHECK(classifyMessage(R"([{"S":"AAPL"}])", "AAPL").kind == AlpacaMessage::kMalformed);
}
