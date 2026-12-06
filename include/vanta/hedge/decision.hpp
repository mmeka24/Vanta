#pragma once

#include <cstdint>

namespace vanta {

constexpr int kSharesPerContract = 100;

// Whole shares that offset `contracts` short calls with this delta:
// round(delta x 100 x contracts). Halves round up (0.505 -> 51 shares).
// Throws std::invalid_argument for a delta outside 0..1 or fewer than 1 contract.
std::int64_t targetShares(double delta, int contracts);

enum class Action { kHold, kBuy, kSell };

// What to do about the gap between the shares we want and the shares we hold.
struct Decision {
    Action action = Action::kHold;
    std::int64_t quantity = 0;  // shares to trade; 0 for a hold
    std::int64_t held_shares = 0;
    std::int64_t target_shares = 0;
    std::int64_t band_shares = 0;
};

// trade quantity = target - held. A gap no bigger than the band is a hold, so a
// gap exactly equal to the band still holds. Throws std::invalid_argument for a
// negative band.
Decision decide(std::int64_t target_shares, std::int64_t held_shares, std::int64_t band_shares);

const char* describe(Action action);

}  // namespace vanta
