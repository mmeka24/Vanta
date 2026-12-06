#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "vanta/alpaca/http.hpp"
#include "vanta/broker.hpp"

namespace vanta {

// The only trading endpoint Vanta will talk to. Real-money trading is never enabled.
constexpr const char* kPaperBaseUrl = "https://paper-api.alpaca.markets";

// True only for exactly the paper endpoint (a single trailing slash is allowed).
// Everything else, including the live endpoint and lookalike hosts, is refused.
bool isPaperBaseUrl(std::string_view url);

// Places and looks up orders on the Alpaca paper account.
//
//   submit  POST /v2/orders as a day limit order
//   lookup  GET  /v2/orders:by_client_order_id
//
// How replies are read:
//   200 with an order        -> a report
//   401 or 403               -> kAuth (also covers "insufficient buying power", on purpose:
//                               when in doubt trading stops)
//   400, 404, 422            -> kRejected: the order was not taken
//   timeout, 408, 429, 5xx,
//   no reply, or a 200 we
//   cannot read              -> kUnknownOutcome: the order may or may not exist
class AlpacaBroker final : public IBroker {
  public:
    // Throws std::invalid_argument unless base_url is the paper endpoint. The
    // message never contains the keys.
    AlpacaBroker(IHttpTransport& transport, std::string key_id, std::string secret_key,
                 std::string base_url = kPaperBaseUrl);

    SubmitResult submit(const OrderRequest& request) override;
    LookupResult lookup(const std::string& client_order_id) override;

  private:
    HttpRequest makeRequest(std::string method, std::string path) const;

    IHttpTransport& transport_;
    std::string key_id_;
    std::string secret_key_;
    std::string base_url_;
};

// Pieces exposed so they can be tested on their own.

// "135.77" for 1,357,700 ticks. Only whole-cent prices can be written.
std::string formatLimitPrice(std::int64_t ticks);

// Reads a decimal such as "135.8123" into ticks, rounding half up at the 4th decimal.
std::optional<std::int64_t> parseDecimalToTicks(std::string_view text);

// Reads one Alpaca order object. nullopt if it is not one.
std::optional<OrderReport> parseOrderJson(std::string_view body);

}  // namespace vanta
