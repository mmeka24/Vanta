#include "vanta/alpaca/protocol.hpp"

#include <nlohmann/json.hpp>

namespace vanta {

using nlohmann::json;

std::string makeAuthMessage(const AlpacaConfig& config) {
    return json{{"action", "auth"}, {"key", config.key_id}, {"secret", config.secret_key}}.dump();
}

std::string makeSubscribeMessage(const AlpacaConfig& config) {
    return json{{"action", "subscribe"}, {"quotes", {config.symbol}}, {"trades", {config.symbol}}}
        .dump();
}

// Alpaca sends a JSON array of objects, each with a "T" field naming its type:
//   [{"T":"success","msg":"authenticated"}]
//   [{"T":"q","S":"AAPL","bp":227.41,"ap":227.43,...}, {"T":"t",...}]
Classified classifyMessage(std::string_view text, std::string_view symbol) {
    const json messages = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (messages.is_discarded()) {
        return {AlpacaMessage::kMalformed, "invalid JSON"};
    }
    if (!messages.is_array()) {
        return {AlpacaMessage::kMalformed, "expected a JSON array"};
    }

    bool market_data = false;
    bool authenticated = false;
    bool subscribed = false;

    for (const json& message : messages) {
        if (!message.is_object() || !message.contains("T") || !message["T"].is_string()) {
            return {AlpacaMessage::kMalformed, "message has no \"T\" field"};
        }
        const std::string type = message["T"];

        if (type == "q" || type == "t") {
            if (message.value("S", "") != symbol) {
                return {AlpacaMessage::kError, "market data for an unexpected symbol"};
            }
            market_data = true;
        } else if (type == "success" && message.value("msg", "") == "authenticated") {
            authenticated = true;
        } else if (type == "subscription") {
            subscribed = true;
        } else if (type == "error") {
            return {AlpacaMessage::kError, message.value("msg", "unknown Alpaca error")};
        }
    }

    if (market_data) {
        return {AlpacaMessage::kMarketData, ""};
    }
    if (authenticated) {
        return {AlpacaMessage::kAuthenticated, ""};
    }
    if (subscribed) {
        return {AlpacaMessage::kSubscribed, ""};
    }
    return {AlpacaMessage::kControl, ""};
}

}  // namespace vanta
