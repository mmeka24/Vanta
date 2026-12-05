// vanta_recorder: records Alpaca AAPL quotes and trades to an NDJSON file.
//
// Usage: vanta_recorder [output.ndjson]     (default: data/raw.ndjson)
// Settings come from environment variables; see vanta/alpaca/config.hpp.

#include <atomic>
#include <csignal>
#include <filesystem>
#include <iostream>
#include <stdexcept>

#include <spdlog/spdlog.h>

#include "vanta/alpaca/config.hpp"
#include "vanta/alpaca/recorder.hpp"
#include "vanta/alpaca/websocket.hpp"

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

    vanta::AlpacaConfig config;
    try {
        config = vanta::loadAlpacaConfigFromEnvironment();
    } catch (const std::runtime_error& error) {
        spdlog::error("configuration error: {}", error.what());
        return 2;
    }

    vanta::AlpacaRecorder recorder(config, output_path, vanta::makeIxWebSocket);
    if (!recorder.isReady()) {
        spdlog::error("cannot open output file: {}", output_path.string());
        return 1;
    }

    std::signal(SIGINT, onSigint);
    spdlog::info("recording {} to {}; press Ctrl-C to stop", config.symbol, output_path.string());
    return recorder.run(g_stop_requested) ? 0 : 1;
}
