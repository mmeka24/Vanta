#pragma once

#include <memory>
#include <string>

#include "vanta/alpaca/broker.hpp"
#include "vanta/alpaca/config.hpp"
#include "vanta/alpaca/http.hpp"
#include "vanta/hedge/config.hpp"
#include "vanta/hedge/executor.hpp"

namespace vanta {

// What the hedger needs in order to act on its decisions. Members are destroyed
// in reverse order, so the executor goes first, then the broker it uses, then the
// transport the broker uses.
struct TradingStack {
    std::unique_ptr<IHttpTransport> transport;  // null unless orders are enabled
    std::unique_ptr<AlpacaBroker> broker;       // null unless orders are enabled
    std::unique_ptr<Executor> executor;
};

// Orders off (the default): a log-only executor, and no transport or broker is
// ever built. Orders on: an AlpacaBroker on the paper endpoint and a PaperExecutor
// using the configured limits. `transport` null means the real HTTP client; tests
// pass a fake. Throws std::invalid_argument if the trading URL is not the paper
// endpoint or the run id is not letters and digits; the message never has the keys.
TradingStack makeTradingStack(const HedgeConfig& hedge, const AlpacaConfig& alpaca,
                              const std::string& run_id,
                              std::unique_ptr<IHttpTransport> transport = nullptr);

}  // namespace vanta
