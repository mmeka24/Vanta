#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

#include "vanta/alpaca/config.hpp"
#include "vanta/alpaca/tick_queue.hpp"
#include "vanta/alpaca/websocket.hpp"
#include "vanta/clock.hpp"
#include "vanta/recording/bounded_queue.hpp"
#include "vanta/recording/raw_recorder.hpp"

namespace vanta {

// Wait time between reconnect attempts: initial, 2x, 4x, ... capped at maximum.
class ReconnectBackoff {
  public:
    ReconnectBackoff(std::chrono::milliseconds initial, std::chrono::milliseconds maximum);

    std::chrono::milliseconds next();
    void reset();

  private:
    std::chrono::milliseconds initial_;
    std::chrono::milliseconds maximum_;
    std::chrono::milliseconds current_;
};

struct RecorderOptions {
    std::size_t queue_capacity = 1024;
    std::chrono::milliseconds initial_reconnect_delay{1000};
    std::chrono::milliseconds maximum_reconnect_delay{30000};
    // Where arrival times come from. Null means the system clock. Tests pass a
    // stepping clock so two runs write byte-identical files.
    const Clock* clock = nullptr;
};

// Connects to Alpaca's market-data stream and appends every quote and trade
// message to a raw NDJSON file. It never trades and never parses prices.
//
// Threads:
//   - socket thread: receives messages and pushes market data onto the queue
//   - writer thread: pops from the queue and writes lines to the file
//   - caller's thread (run): connects, waits, and reconnects with backoff
//
// When a connection drops, a {"T":"vanta_status","status":"gap"} line is
// recorded, followed by a "reconnecting" line, so gaps in the data are visible.
class AlpacaRecorder {
  public:
    AlpacaRecorder(AlpacaConfig config, const std::filesystem::path& output_path,
                   WebSocketFactory socket_factory, RecorderOptions options = {});

    AlpacaRecorder(const AlpacaRecorder&) = delete;
    AlpacaRecorder& operator=(const AlpacaRecorder&) = delete;

    // False if the output file could not be opened.
    bool isReady() const;

    // Optional second consumer. Every market-data message is also published to
    // this queue, without ever waiting on it. Call before run(); the queue must
    // outlive run().
    void setTickQueue(TickQueue* ticks);

    // Records until stop_requested becomes true. Returns false on a fatal error
    // (for example, the file could not be written).
    bool run(const std::atomic<bool>& stop_requested);

  private:
    struct Incoming {
        std::int64_t arrival_ns;
        std::string payload;
    };

    void writeLoop();
    bool recordOneConnection(const std::atomic<bool>& stop_requested);
    void onSocketEvent(IWebSocket& socket, const WebSocketEvent& event);
    void onMessage(IWebSocket& socket, std::string_view text);

    const Clock& clock() const {
        return options_.clock != nullptr ? *options_.clock : systemClock();
    }

    void enqueue(std::string payload, std::int64_t arrival_ns);
    void enqueueStatus(std::string_view status, std::string_view reason);

    void endConnection();
    void fail();
    bool failed();

    AlpacaConfig config_;
    WebSocketFactory socket_factory_;
    RecorderOptions options_;
    BoundedQueue<Incoming> queue_;
    RawRecorder file_;            // used only by the writer thread while run() is active
    TickQueue* ticks_ = nullptr;  // set before run(); read by the socket thread

    // Shared between the socket thread and run().
    std::mutex mutex_;
    std::condition_variable changed_;
    bool connection_over_ = false;
    bool authenticated_ = false;
    bool failed_ = false;
};

}  // namespace vanta
