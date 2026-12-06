#include "vanta/hedge/trading.hpp"

#include <utility>

#include "vanta/hedge/paper_executor.hpp"

namespace vanta {

TradingStack makeTradingStack(const HedgeConfig& hedge, const AlpacaConfig& alpaca,
                              const std::string& run_id,
                              std::unique_ptr<IHttpTransport> transport) {
    PaperConfig paper;
    paper.limits.max_order_shares = hedge.max_order_shares;
    paper.limits.max_position_shares = hedge.max_position_shares;
    paper.limits.max_quote_age_ns = hedge.max_quote_age_ns;

    TradingStack stack;
    if (hedge.orders_enabled) {
        stack.transport = transport ? std::move(transport) : makeIxHttpTransport();
        stack.broker = std::make_unique<AlpacaBroker>(*stack.transport, alpaca.key_id,
                                                      alpaca.secret_key, hedge.trading_url);
    }
    stack.executor =
        makeExecutor(hedge.orders_enabled, alpaca.symbol, paper, stack.broker.get(), run_id);
    return stack;
}

}  // namespace vanta
