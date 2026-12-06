#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

#include "vanta/recording/bounded_queue.hpp"

using namespace std::chrono_literals;
using vanta::BoundedQueue;

TEST_CASE("items come out in the order they went in", "[queue]") {
    BoundedQueue<int> queue(3);
    CHECK(queue.push(1));
    CHECK(queue.push(2));
    CHECK(queue.push(3));

    CHECK(queue.pop() == 1);
    CHECK(queue.pop() == 2);
    CHECK(queue.pop() == 3);
}

TEST_CASE("tryPush returns false instead of waiting when the queue is full", "[queue][try]") {
    BoundedQueue<int> queue(2);
    CHECK(queue.tryPush(1));
    CHECK(queue.tryPush(2));
    CHECK_FALSE(queue.tryPush(3));  // full: dropped, and we did not block

    CHECK(queue.pop() == 1);
    CHECK(queue.tryPush(4));  // room again
    CHECK(queue.pop() == 2);
    CHECK(queue.pop() == 4);
}

TEST_CASE("tryPush fails once the queue is closed", "[queue][try][close]") {
    BoundedQueue<int> queue(2);
    queue.close();
    CHECK_FALSE(queue.tryPush(1));
}

TEST_CASE("zero capacity is rejected", "[queue]") {
    CHECK_THROWS_AS(BoundedQueue<int>(0), std::invalid_argument);
}

TEST_CASE("after close, push fails but queued items still come out", "[queue][close]") {
    BoundedQueue<int> queue(3);
    CHECK(queue.push(1));
    CHECK(queue.push(2));
    queue.close();

    CHECK_FALSE(queue.push(3));
    CHECK(queue.pop() == 1);
    CHECK(queue.pop() == 2);
    CHECK(queue.pop() == std::nullopt);
}

TEST_CASE("push waits while the queue is full", "[queue][threads]") {
    BoundedQueue<int> queue(1);
    CHECK(queue.push(1));

    std::atomic<bool> second_push_done{false};
    std::thread producer([&] {
        CHECK(queue.push(2));
        second_push_done = true;
    });

    std::this_thread::sleep_for(50ms);
    CHECK_FALSE(second_push_done);  // still blocked: the queue is full

    CHECK(queue.pop() == 1);  // makes room
    producer.join();
    CHECK(second_push_done);
    CHECK(queue.pop() == 2);
}

TEST_CASE("close wakes a blocked consumer and a blocked producer", "[queue][threads][close]") {
    BoundedQueue<int> empty(1);
    std::thread consumer([&] { CHECK(empty.pop() == std::nullopt); });

    BoundedQueue<int> full(1);
    CHECK(full.push(1));
    std::thread producer([&] { CHECK_FALSE(full.push(2)); });

    std::this_thread::sleep_for(50ms);
    empty.close();
    full.close();
    consumer.join();
    producer.join();
}

TEST_CASE("several producers: every item arrives exactly once", "[queue][threads]") {
    constexpr int kProducers = 4;
    constexpr int kItemsEach = 1000;
    BoundedQueue<int> queue(8);

    std::vector<std::thread> producers;
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&queue, p] {
            for (int i = 0; i < kItemsEach; ++i) {
                CHECK(queue.push(p * kItemsEach + i));
            }
        });
    }

    std::set<int> received;
    for (int i = 0; i < kProducers * kItemsEach; ++i) {
        received.insert(*queue.pop());
    }
    for (auto& producer : producers) {
        producer.join();
    }

    CHECK(received.size() == kProducers * kItemsEach);
    CHECK(queue.size() == 0);
}
