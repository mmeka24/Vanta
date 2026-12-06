#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <thread>

#include "vanta/alpaca/tick_queue.hpp"

using namespace std::chrono_literals;
using vanta::Tick;
using vanta::TickQueue;

TEST_CASE("ticks come out in order and nothing is dropped when there is room", "[tick_queue]") {
    TickQueue queue(4);
    queue.publish({1, "a"});
    queue.publish({2, "b"});

    const auto first = queue.pop();
    const auto second = queue.pop();
    REQUIRE(first);
    REQUIRE(second);
    CHECK(first->arrival_ns == 1);
    CHECK(first->payload == "a");
    CHECK(second->payload == "b");
    CHECK(queue.dropped() == 0);
}

TEST_CASE("a full queue drops ticks, counts them, and never blocks", "[tick_queue]") {
    TickQueue queue(1);

    // If publish() waited for room, this thread would hang on the second call.
    std::atomic<bool> finished{false};
    std::thread producer([&] {
        queue.publish({1, "kept"});
        queue.publish({2, "dropped"});
        queue.publish({3, "dropped"});
        finished = true;
    });
    for (int i = 0; i < 100 && !finished; ++i) {
        std::this_thread::sleep_for(50ms);
    }
    REQUIRE(finished);
    producer.join();

    // The counter is readable even though the queue is full.
    CHECK(queue.dropped() == 2);
    const auto kept = queue.pop();
    REQUIRE(kept);
    CHECK(kept->payload == "kept");
}

TEST_CASE("after close the consumer drains what is left, then stops", "[tick_queue][close]") {
    TickQueue queue(2);
    queue.publish({1, "a"});
    queue.close();

    CHECK(queue.pop());
    CHECK_FALSE(queue.pop());

    queue.publish({2, "late"});  // closed: counted as a drop
    CHECK(queue.dropped() == 1);
}
