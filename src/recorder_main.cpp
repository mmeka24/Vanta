// vanta_recorder: records Alpaca quotes and trades for one ticker to an NDJSON file.
//
// Usage: vanta_recorder [output.ndjson]     (default: data/raw.ndjson)
// Settings come from environment variables; see vanta/alpaca/config.hpp.
//
// If VANTA_STRIKE is also set, a hedger thread watches the same quotes and logs
// the delta of one hypothetical short call and the hedge decision it implies; see
// vanta/hedge/config.hpp. It only logs, unless VANTA_ORDERS_ENABLED=true, which sends
// the decisions as limit orders to the Alpaca paper account. Without VANTA_STRIKE the program only
// records.

#include <atomic>
#include <csignal>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <variant>

#include <spdlog/spdlog.h>

#include "vanta/alpaca/broker.hpp"
#include "vanta/alpaca/config.hpp"
#include "vanta/alpaca/http.hpp"
#include "vanta/alpaca/recorder.hpp"
#include "vanta/alpaca/tick_queue.hpp"
#include "vanta/alpaca/websocket.hpp"
#include "vanta/hedge/config.hpp"
#include "vanta/hedge/hedger.hpp"
#include "vanta/hedge/paper_executor.hpp"

namespace {

std::atomic<bool> g_stop_requested{false};

extern "C" void onSigint(int) {
    g_stop_requested = true;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc > 2) {
        std::cerr << "usage: vanta_recorder [output.ndjson]\n";
        return 2;
    }
    const std::filesystem::path output_path = argc == 2 ? argv[1] : "data/raw.ndjson";

    const vanta::EnvironmentLookup environment = vanta::processEnvironment();

    vanta::AlpacaConfig config;
    std::optional<vanta::HedgeConfig> hedge_config;
    try {
        config = vanta::loadAlpacaConfig(environment);
        if (vanta::hedgeRequested(environment)) {
            hedge_config = vanta::loadHedgeConfig(environment);
        }
    } catch (const std::runtime_error& error) {
        spdlog::error("configuration error: {}", error.what());
        return 2;
    }

    vanta::AlpacaRecorder recorder(config, output_path, vanta::makeIxWebSocket);
    if (!recorder.isReady()) {
        spdlog::error("cannot open output file: {}", output_path.string());
        return 1;
    }

    // The hedger gets its own copy of every tick. Its queue never blocks the recorder.
    // Declared in this order so the hedger is destroyed before what it uses.
    vanta::TickQueue ticks(1024);
    std::unique_ptr<vanta::IHttpTransport> transport;
    std::unique_ptr<vanta::AlpacaBroker> broker;
    std::unique_ptr<vanta::Executor> executor;
    std::unique_ptr<vanta::Hedger> hedger;
    std::thread hedger_thread;
    if (hedge_config) {
        vanta::PaperConfig paper;
        paper.limits.max_order_shares = hedge_config->max_order_shares;
        paper.limits.max_position_shares = hedge_config->max_position_shares;
        paper.limits.max_quote_age_ns = hedge_config->max_quote_age_ns;

        if (hedge_config->orders_enabled) {
            transport = vanta::makeIxHttpTransport();
            try {
                broker = std::make_unique<vanta::AlpacaBroker>(
                    *transport, config.key_id, config.secret_key, hedge_config->trading_url);
            } catch (const std::invalid_argument& error) {
                spdlog::error("configuration error: {}", error.what());
                return 2;
            }
        }
        // The run id keeps client order ids unique from one run to the next.
        executor =
            vanta::makeExecutor(hedge_config->orders_enabled, config.symbol, paper, broker.get(),
                                std::to_string(vanta::systemClock().nowNanos()));

        recorder.setTickQueue(&ticks);
        hedger = std::make_unique<vanta::Hedger>(
            config.symbol, *hedge_config, vanta::systemClock(), ticks, *executor,
            [](const vanta::HedgeEvent& event) {
                const auto* notice = std::get_if<vanta::ExecutionNotice>(&event);
                if (notice != nullptr && notice->kind == vanta::ExecutionKind::kTradingDisabled) {
                    spdlog::error("hedge: {}", vanta::formatHedgeEvent(event));
                } else {
                    spdlog::info("hedge: {}", vanta::formatHedgeEvent(event));
                }
            });
        hedger_thread = std::thread([&hedger] { hedger->run(); });
        spdlog::info("hedger on: short {} call, strike {:.4f}, {} contract(s), volatility {:.2f}",
                     config.symbol,
                     static_cast<double>(hedge_config->strike_ticks) /
                         static_cast<double>(vanta::kTicksPerDollar),
                     hedge_config->contracts, hedge_config->volatility);
        if (hedge_config->orders_enabled) {
            spdlog::warn(
                "ORDERS ENABLED: hedge decisions will be sent as limit orders to the Alpaca "
                "PAPER account (max order {} shares, max position {} shares)",
                hedge_config->max_order_shares, hedge_config->max_position_shares);
        } else {
            spdlog::info(
                "orders are off: decisions are only logged (VANTA_ORDERS_ENABLED=true sends "
                "paper orders)");
        }
    }

    std::signal(SIGINT, onSigint);
    spdlog::info("recording {} to {}; press Ctrl-C to stop", config.symbol, output_path.string());
    const bool ok = recorder.run(g_stop_requested);

    // Let the hedger finish whatever is queued, then stop.
    ticks.close();
    if (hedger_thread.joinable()) {
        hedger_thread.join();
    }
    const auto* paper_executor = dynamic_cast<const vanta::PaperExecutor*>(executor.get());
    if (paper_executor != nullptr && paper_executor->hasOutstandingOrder()) {
        spdlog::warn("an order was still unresolved at exit; check the Alpaca paper account");
    }
    return ok ? 0 : 1;
}
