#include "vanta/pricing/black_scholes.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace vanta {
namespace {

constexpr double kExpiryCutoff = 1e-9;

void validateInputs(double stock, double strike, double years_left, double volatility) {
    if (!std::isfinite(stock) || stock <= 0.0 || !std::isfinite(strike) || strike <= 0.0 ||
        !std::isfinite(years_left) || !std::isfinite(volatility) || volatility <= 0.0) {
        throw std::invalid_argument(
            "Black-Scholes inputs must be finite and stock, strike and volatility must be "
            "positive");
    }
}

double firstNormalInput(double stock, double strike, double volatility_over_life) {
    const double log_moneyness = std::log(stock) - std::log(strike);
    return log_moneyness / volatility_over_life + 0.5 * volatility_over_life;
}

}  // namespace

double normalCdf(double value) {
    return 0.5 * std::erfc(-value / std::numbers::sqrt2);
}

double callPrice(double stock, double strike, double years_left, double volatility) {
    validateInputs(stock, strike, years_left, volatility);
    if (years_left <= kExpiryCutoff) {
        return std::max(stock - strike, 0.0);
    }
    const double volatility_over_life = volatility * std::sqrt(years_left);
    const double d1 = firstNormalInput(stock, strike, volatility_over_life);
    const double d2 = d1 - volatility_over_life;
    return stock * normalCdf(d1) - strike * normalCdf(d2);
}

double callDelta(double stock, double strike, double years_left, double volatility) {
    validateInputs(stock, strike, years_left, volatility);
    if (years_left <= kExpiryCutoff) {
        return stock > strike ? 1.0 : 0.0;
    }
    const double volatility_over_life = volatility * std::sqrt(years_left);
    return normalCdf(firstNormalInput(stock, strike, volatility_over_life));
}

double callGamma(double stock, double strike, double years_left, double volatility) {
    validateInputs(stock, strike, years_left, volatility);
    if (years_left <= kExpiryCutoff) {
        return 0.0;
    }
    const double volatility_over_life = volatility * std::sqrt(years_left);
    const double d1 = firstNormalInput(stock, strike, volatility_over_life);
    const double normal_pdf = std::exp(-0.5 * d1 * d1) / std::sqrt(2.0 * std::numbers::pi);
    return normal_pdf / volatility_over_life / stock;
}

}  // namespace vanta
