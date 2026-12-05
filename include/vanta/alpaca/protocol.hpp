#pragma once

#include <string>
#include <string_view>

#include "vanta/alpaca/config.hpp"

namespace vanta {

// Messages we send to Alpaca. The auth message contains the secret key:
// never log it or record it.
std::string makeAuthMessage(const AlpacaConfig& config);
std::string makeSubscribeMessage(const AlpacaConfig& config);

// What kind of message Alpaca sent us.
enum class AlpacaMessage {
    kAuthenticated,  // login succeeded
    kSubscribed,     // subscription confirmed
    kMarketData,     // quotes or trades for our symbol: record these
    kControl,        // anything else harmless (e.g. the initial "connected")
    kError,          // Alpaca reported an error, or data for the wrong symbol
    kMalformed,      // not the JSON shape we expect
};

struct Classified {
    AlpacaMessage kind = AlpacaMessage::kMalformed;
    std::string detail;  // set for kError and kMalformed
};

// Looks only at each message's "T" (type) and "S" (symbol) fields. It does
// not parse prices; that happens offline from the recording.
Classified classifyMessage(std::string_view text, std::string_view symbol);

}  // namespace vanta
