#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "vanta/recording/bounded_queue.hpp"

namespace vanta {

// One market-data message exactly as it came off the socket, with the time
// the recorder received it.
struct Tick {
    std::int64_t arrival_ns = 0;
    std::string payload;
};

// The hedger's own copy of the market-data stream.
//
// The recorder publishes every tick here as well as writing it to its file.
// publish() never waits: if the hedger has fallen behind and the queue is full,
// the tick is dropped and counted, so recording is never slowed down.
//
// The drop counter is a separate atomic on purpose. When the queue is full it
// cannot carry a "you missed something" message, but the hedger can always read
// the counter and notice that its data has a gap.
class TickQueue {
  public:
    explicit TickQueue(std::size_t capacity) : queue_(capacity) {}

    // Called by the producer. Counts a drop if the tick was not accepted
    // (full queue, or a queue that has already been closed).
    void publish(Tick tick) {
        if (!queue_.tryPush(std::move(tick))) {
            dropped_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // Called by the hedger. Blocks until a tick arrives; returns nullopt once
    // the queue is closed and empty.
    std::optional<Tick> pop() {
        return queue_.pop();
    }

    void close() {
        queue_.close();
    }

    std::uint64_t dropped() const {
        return dropped_.load(std::memory_order_relaxed);
    }

    // The recorder tells the hedger whether the market-data connection is up. A
    // disconnect also bumps a counter, so a drop that has already healed (down,
    // then up again before the hedger looked) is still noticed.
    void markLinkUp() {
        link_up_.store(true);
    }

    void markLinkDown() {
        if (link_up_.exchange(false)) {
            disconnects_.fetch_add(1);
        }
    }

    bool linkUp() const {
        return link_up_.load();
    }

    std::uint64_t disconnects() const {
        return disconnects_.load();
    }

  private:
    BoundedQueue<Tick> queue_;
    std::atomic<std::uint64_t> dropped_{0};
    std::atomic<bool> link_up_{false};
    std::atomic<std::uint64_t> disconnects_{0};
};

}  // namespace vanta
