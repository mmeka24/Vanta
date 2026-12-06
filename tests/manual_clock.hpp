#pragma once

#include <atomic>
#include <cstdint>

#include "vanta/clock.hpp"

// A clock the test moves by hand.
class ManualClock final : public vanta::Clock {
  public:
    explicit ManualClock(std::int64_t start_ns = 0) : now_(start_ns) {}

    std::int64_t nowNanos() const override {
        return now_.load();
    }

    void set(std::int64_t ns) {
        now_ = ns;
    }

    void advance(std::int64_t ns) {
        now_ += ns;
    }

  private:
    std::atomic<std::int64_t> now_;
};

// A clock that moves forward by a fixed step every time it is read. Two runs
// that read it in the same order see the same times.
class SteppingClock final : public vanta::Clock {
  public:
    explicit SteppingClock(std::int64_t step_ns) : step_(step_ns) {}

    std::int64_t nowNanos() const override {
        return next_.fetch_add(step_);
    }

  private:
    std::int64_t step_;
    mutable std::atomic<std::int64_t> next_{0};
};
