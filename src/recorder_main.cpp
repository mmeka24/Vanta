// vanta_recorder: records Alpaca quotes and trades for one ticker to an NDJSON file.
//
// Usage: vanta_recorder [output.ndjson]     (default: data/raw.ndjson)
// Settings come from environment variables; see vanta/alpaca/config.hpp.
//
// If VANTA_STRIKE is also set, a hedger thread watches the same quotes and logs
// the delta of one hypothetical short call; see vanta/hedge/config.hpp. It places
// no orders. Without VANTA_STRIKE the program only records.

#include <atomic>
#include <csignal>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>

#include <spdlog/spdlog.h>

#include "vanta/alpaca/config.hpp"
#include "vanta/alpaca/recorder.hpp"
#include "vanta/alpaca/tick_queue.hpp"
#include "vanta/alpaca/websocket.hpp"
#include "vanta/hedge/config.hpp"
#include "vanta/hedge/hedger.hpp"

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
    vanta::TickQueue ticks(1024);
    std::unique_ptr<vanta::Hedger> hedger;
    std::thread hedger_thread;
    if (hedge_config) {
        recorder.setTickQueue(&ticks);
        hedger = std::make_unique<vanta::Hedger>(config.symbol, *hedge_config, vanta::systemClock(),
                                                 ticks, [](const vanta::HedgeEvent& event) {
                                                     spdlog::info("hedge: {}",
                                                                  vanta::formatHedgeEvent(event));
                                                 });
        hedger_thread = std::thread([&hedger] { hedger->run(); });
        spdlog::info("hedger on: short {} call, strike {:.4f}, {} contract(s), volatility {:.2f}",
                     config.symbol,
                     static_cast<double>(hedge_config->strike_ticks) /
                         static_cast<double>(vanta::kTicksPerDollar),
                     hedge_config->contracts, hedge_config->volatility);
    }

    std::signal(SIGINT, onSigint);
    spdlog::info("recording {} to {}; press Ctrl-C to stop", config.symbol, output_path.string());
    const bool ok = recorder.run(g_stop_requested);

    // Let the hedger finish whatever is queued, then stop.
    ticks.close();
    if (hedger_thread.joinable()) {
        hedger_thread.join();
    }
    return ok ? 0 : 1;
}
