#include "vanta/alpaca/recorder.hpp"

#include <algorithm>
#include <stdexcept>
#include <thread>

#include <spdlog/spdlog.h>
#include <nlohmann/json.hpp>

#include "vanta/alpaca/protocol.hpp"

namespace vanta {

using namespace std::chrono_literals;

namespace {

// Sleeps in small steps so Ctrl-C is noticed quickly.
void sleepUnlessStopped(std::chrono::milliseconds delay, const std::atomic<bool>& stop_requested) {
    const auto deadline = std::chrono::steady_clock::now() + delay;
    while (!stop_requested && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::min(delay, std::chrono::milliseconds(100)));
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// ReconnectBackoff
// ---------------------------------------------------------------------------

ReconnectBackoff::ReconnectBackoff(std::chrono::milliseconds initial,
                                   std::chrono::milliseconds maximum)
    : initial_(initial), maximum_(maximum), current_(initial) {
    if (initial <= 0ms || maximum < initial) {
        throw std::invalid_argument("backoff needs 0 < initial <= maximum");
    }
}

std::chrono::milliseconds ReconnectBackoff::next() {
    const auto delay = current_;
    current_ = std::min(current_ * 2, maximum_);
    return delay;
}

void ReconnectBackoff::reset() {
    current_ = initial_;
}

// ---------------------------------------------------------------------------
// AlpacaRecorder
// ---------------------------------------------------------------------------

AlpacaRecorder::AlpacaRecorder(AlpacaConfig config, const std::filesystem::path& output_path,
                               WebSocketFactory socket_factory, RecorderOptions options)
    : config_(std::move(config)),
      socket_factory_(std::move(socket_factory)),
      options_(options),
      queue_(options.queue_capacity),
      file_(output_path) {
    if (!socket_factory_) {
        throw std::invalid_argument("a WebSocket factory is required");
    }
}

bool AlpacaRecorder::isReady() const {
    return file_.isOpen();
}

void AlpacaRecorder::setTickQueue(TickQueue* ticks) {
    ticks_ = ticks;
}

bool AlpacaRecorder::run(const std::atomic<bool>& stop_requested) {
    if (!file_.isOpen()) {
        spdlog::error("could not open the output file");
        return false;
    }

    std::thread writer([this] { writeLoop(); });
    ReconnectBackoff backoff(options_.initial_reconnect_delay, options_.maximum_reconnect_delay);

    for (int attempt = 0; !stop_requested && !failed(); ++attempt) {
        if (attempt > 0) {
            spdlog::info("reconnecting to Alpaca");
            enqueueStatus("reconnecting", "starting_new_connection");
        }

        const bool was_authenticated = recordOneConnection(stop_requested);
        if (stop_requested || failed()) {
            break;
        }

        // A connection that got as far as logging in counts as healthy, so the
        // next failure starts the backoff from the beginning again.
        if (was_authenticated) {
            backoff.reset();
        }
        enqueueStatus("gap", "market_data_disconnected");

        const auto delay = backoff.next();
        spdlog::warn("disconnected; reconnecting in {} ms", delay.count());
        sleepUnlessStopped(delay, stop_requested);
    }

    // Closing the queue lets the writer finish whatever is still queued, then exit.
    queue_.close();
    writer.join();
    file_.close();
    spdlog::info("recorder stopped");
    return !failed();
}

// Runs on the writer thread. Sequence numbers are assigned here, in the order
// messages leave the queue, which is the order they arrived.
void AlpacaRecorder::writeLoop() {
    std::uint64_t sequence = 1;
    while (std::optional<Incoming> item = queue_.pop()) {
        const RawFrame frame{sequence++, item->arrival_ns, std::move(item->payload)};
        if (!file_.record(frame)) {
            spdlog::error("writing to the output file failed; stopping");
            fail();
            queue_.close();
            return;
        }
    }
}

// Opens one connection and blocks until it ends. Returns whether it logged in.
bool AlpacaRecorder::recordOneConnection(const std::atomic<bool>& stop_requested) {
    std::unique_ptr<IWebSocket> socket = socket_factory_();
    if (!socket) {
        spdlog::error("WebSocket factory returned no socket");
        fail();
        return false;
    }

    {
        std::lock_guard lock(mutex_);
        connection_over_ = false;
        authenticated_ = false;
    }

    IWebSocket& socket_ref = *socket;
    socket->setHandler(
        [this, &socket_ref](const WebSocketEvent& event) { onSocketEvent(socket_ref, event); });
    socket->start(config_.feed_url);

    {
        // Ctrl-C only sets an atomic flag (a signal handler cannot safely notify
        // a condition variable), so wake up every 100 ms to check it.
        std::unique_lock lock(mutex_);
        while (!connection_over_ && !failed_ && !stop_requested) {
            changed_.wait_for(lock, 100ms);
        }
    }

    socket->stop();  // after this, no more callbacks arrive
    if (ticks_ != nullptr) {
        ticks_->markLinkDown();
    }

    std::lock_guard lock(mutex_);
    return authenticated_;
}

// Runs on the socket thread.
void AlpacaRecorder::onSocketEvent(IWebSocket& socket, const WebSocketEvent& event) {
    switch (event.type) {
        case WebSocketEvent::Type::kOpen:
            spdlog::info("connected to Alpaca; logging in");
            if (!socket.sendText(makeAuthMessage(config_))) {
                spdlog::error("could not send the login message");
                endConnection();
            }
            break;
        case WebSocketEvent::Type::kMessage:
            onMessage(socket, event.text);
            break;
        case WebSocketEvent::Type::kError:
            spdlog::error("socket error: {}", event.text);
            endConnection();
            break;
        case WebSocketEvent::Type::kClosed:
            spdlog::warn("socket closed: {}", event.text);
            endConnection();
            break;
    }
}

// Login and subscription replies are handled here and never recorded; only
// market data reaches the file.
void AlpacaRecorder::onMessage(IWebSocket& socket, std::string_view text) {
    const Classified message = classifyMessage(text, config_.symbol);

    switch (message.kind) {
        case AlpacaMessage::kAuthenticated: {
            std::lock_guard lock(mutex_);
            authenticated_ = true;
        }
            spdlog::info("logged in; subscribing to {}", config_.symbol);
            if (!socket.sendText(makeSubscribeMessage(config_))) {
                spdlog::error("could not send the subscribe message");
                endConnection();
            }
            break;
        case AlpacaMessage::kSubscribed:
            spdlog::info("subscribed to {} quotes and trades", config_.symbol);
            if (ticks_ != nullptr) {
                ticks_->markLinkUp();
            }
            break;
        case AlpacaMessage::kMarketData: {
            // One arrival time, shared by the recording and the hedger's copy.
            const std::int64_t arrival_ns = clock().nowNanos();
            enqueue(std::string(text), arrival_ns);
            // The recorder is always served first, and the hedger's copy never
            // waits: a slow hedger loses ticks, the recording does not.
            if (ticks_ != nullptr) {
                ticks_->publish({arrival_ns, std::string(text)});
            }
            break;
        }
        case AlpacaMessage::kControl:
            break;
        case AlpacaMessage::kError:
        case AlpacaMessage::kMalformed:
            spdlog::error("Alpaca protocol problem: {}", message.detail);
            endConnection();
            break;
    }
}

void AlpacaRecorder::enqueue(std::string payload, std::int64_t arrival_ns) {
    // push() only fails once the queue is closed, which means the writer died.
    if (!queue_.push({arrival_ns, std::move(payload)})) {
        fail();
    }
}

// Status lines are recorded like market data so a replay sees exactly where
// the connection dropped.
void AlpacaRecorder::enqueueStatus(std::string_view status, std::string_view reason) {
    const nlohmann::ordered_json line = {
        {"T", "vanta_status"}, {"status", status}, {"reason", reason}};
    enqueue(line.dump(), clock().nowNanos());
}

void AlpacaRecorder::endConnection() {
    {
        std::lock_guard lock(mutex_);
        connection_over_ = true;
    }
    changed_.notify_all();
}

void AlpacaRecorder::fail() {
    {
        std::lock_guard lock(mutex_);
        failed_ = true;
    }
    changed_.notify_all();
}

bool AlpacaRecorder::failed() {
    std::lock_guard lock(mutex_);
    return failed_;
}

}  // namespace vanta
