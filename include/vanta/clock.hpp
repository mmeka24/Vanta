#pragma once

#include <chrono>
#include <cstdint>

namespace vanta {

// Where "now" comes from. Code that checks quote age or expiration asks a Clock
// instead of the system clock, so tests can move time without waiting.
class Clock {
  public:
    virtual ~Clock() = default;

    // Nanoseconds since the Unix epoch (UTC).
    virtual std::int64_t nowNanos() const = 0;
};

class SystemClock final : public Clock {
  public:
    std::int64_t nowNanos() const override {
        const auto since_epoch = std::chrono::system_clock::now().time_since_epoch();
        return std::chrono::duration_cast<std::chrono::nanoseconds>(since_epoch).count();
    }
};

inline const Clock& systemClock() {
    static const SystemClock clock;
    return clock;
}

}  // namespace vanta
