#pragma once

#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <optional>
#include <queue>
#include <stdexcept>
#include <utility>

namespace vanta {

// A fixed-size, thread-safe FIFO queue.
//
// push() blocks while the queue is full, so a slow consumer slows the producer
// down instead of letting memory grow without limit.
//
// After close():
//   - push() returns false and drops the item.
//   - pop() keeps returning the items already in the queue, then returns
//     std::nullopt once it is empty. Nothing accepted is lost on shutdown.
template <class T>
class BoundedQueue {
  public:
    explicit BoundedQueue(std::size_t capacity) : capacity_(capacity) {
        if (capacity == 0) {
            throw std::invalid_argument("queue capacity must be greater than zero");
        }
    }

    BoundedQueue(const BoundedQueue&) = delete;
    BoundedQueue& operator=(const BoundedQueue&) = delete;

    bool push(T item) {
        std::unique_lock lock(mutex_);
        not_full_.wait(lock, [this] { return closed_ || items_.size() < capacity_; });
        if (closed_) {
            return false;
        }
        items_.push(std::move(item));
        lock.unlock();
        not_empty_.notify_one();
        return true;
    }

    // Like push(), but never waits. Returns false, and drops the item, if the
    // queue is full or closed. For consumers that must never slow a producer.
    bool tryPush(T item) {
        std::unique_lock lock(mutex_);
        if (closed_ || items_.size() >= capacity_) {
            return false;
        }
        items_.push(std::move(item));
        lock.unlock();
        not_empty_.notify_one();
        return true;
    }

    std::optional<T> pop() {
        std::unique_lock lock(mutex_);
        not_empty_.wait(lock, [this] { return closed_ || !items_.empty(); });
        if (items_.empty()) {
            return std::nullopt;  // closed and fully drained
        }
        T item = std::move(items_.front());
        items_.pop();
        lock.unlock();
        not_full_.notify_one();
        return item;
    }

    void close() {
        {
            std::lock_guard lock(mutex_);
            closed_ = true;
        }
        not_empty_.notify_all();
        not_full_.notify_all();
    }

    std::size_t size() const {
        std::lock_guard lock(mutex_);
        return items_.size();
    }

  private:
    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable not_empty_;
    std::condition_variable not_full_;
    std::queue<T> items_;
    bool closed_ = false;
};

}  // namespace vanta
