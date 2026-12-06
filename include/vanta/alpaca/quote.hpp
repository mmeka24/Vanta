#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

namespace vanta {

// Prices are whole numbers of ticks. One tick is 1/10,000 of a dollar, so
// $190.25 is 1,902,500 ticks. Quotes with finer prices are rejected, not rounded.
constexpr std::int64_t kTicksPerDollar = 10'000;

// The top of the book from one Alpaca quote message.
struct Quote {
    std::int64_t time_ns = 0;  // exchange timestamp, nanoseconds since the Unix epoch
    std::int64_t bid_ticks = 0;
    std::int64_t ask_ticks = 0;
};

enum class QuoteReject {
    kMalformed,    // not JSON, wrong shape, missing or unreadable fields, bad price or time
    kWrongSymbol,  // a quote for some other ticker
    kCrossed,      // bid above ask
};

struct QuoteParseResult {
    std::vector<Quote> quotes;          // good quotes, in message order
    std::vector<QuoteReject> rejected;  // one entry per quote that was refused
};

// Reads the quotes ("T":"q") out of one Alpaca message, which is a JSON array.
// Trades and other message types are skipped silently. A locked quote (bid equal
// to ask) is accepted; a crossed one is not.
QuoteParseResult parseQuotes(std::string_view payload, std::string_view symbol);

}  // namespace vanta
