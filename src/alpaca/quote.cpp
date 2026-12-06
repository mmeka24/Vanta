#include "vanta/alpaca/quote.hpp"

#include <cmath>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "vanta/utc_time.hpp"

namespace vanta {

using nlohmann::json;

namespace {

constexpr double kMaxPriceTicks = 1e12;  // far above any real price; avoids overflow

// JSON hands us the price as a double. Turn it into whole ticks and refuse
// anything that is not an exact whole number of ticks (more than 4 decimals).
std::optional<std::int64_t> toTicks(double dollars) {
    const double scaled = dollars * static_cast<double>(kTicksPerDollar);
    if (!std::isfinite(scaled)) {
        return std::nullopt;
    }
    const double rounded = std::round(scaled);
    if (rounded < 1.0 || rounded > kMaxPriceTicks || std::abs(scaled - rounded) > 1e-6) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(rounded);
}

// Returns a quote, or the reason it was refused.
struct OneQuote {
    std::optional<Quote> quote;
    QuoteReject reject = QuoteReject::kMalformed;
};

OneQuote readQuote(const json& message, std::string_view symbol) {
    if (!message.contains("S") || !message["S"].is_string()) {
        return {std::nullopt, QuoteReject::kMalformed};
    }
    if (message["S"].get<std::string>() != symbol) {
        return {std::nullopt, QuoteReject::kWrongSymbol};
    }
    if (!message.contains("bp") || !message["bp"].is_number() || !message.contains("ap") ||
        !message["ap"].is_number() || !message.contains("t") || !message["t"].is_string()) {
        return {std::nullopt, QuoteReject::kMalformed};
    }

    const auto bid = toTicks(message["bp"].get<double>());
    const auto ask = toTicks(message["ap"].get<double>());
    const auto time = parseUtcTimestamp(message["t"].get<std::string>());
    if (!bid || !ask || !time) {
        return {std::nullopt, QuoteReject::kMalformed};
    }
    if (*bid > *ask) {
        return {std::nullopt, QuoteReject::kCrossed};
    }
    return {Quote{*time, *bid, *ask}, QuoteReject::kMalformed};
}

}  // namespace

QuoteParseResult parseQuotes(std::string_view payload, std::string_view symbol) {
    QuoteParseResult result;

    const json messages = json::parse(payload, nullptr, /*allow_exceptions=*/false);
    if (messages.is_discarded() || !messages.is_array()) {
        result.rejected.push_back(QuoteReject::kMalformed);
        return result;
    }

    for (const json& message : messages) {
        if (!message.is_object() || !message.contains("T") || !message["T"].is_string()) {
            result.rejected.push_back(QuoteReject::kMalformed);
            continue;
        }
        if (message["T"].get<std::string>() != "q") {
            continue;  // trades and anything else are not quotes
        }

        const OneQuote one = readQuote(message, symbol);
        if (one.quote) {
            result.quotes.push_back(*one.quote);
        } else {
            result.rejected.push_back(one.reject);
        }
    }
    return result;
}

}  // namespace vanta
