#pragma once

namespace vanta {

double normalCdf(double value);

// European call with zero interest and dividends. Volatility is annualized.
// Inputs must be finite, with positive stock, strike and volatility.
// At or below the Python reference's 1e-9 year expiry cutoff, price is intrinsic,
// delta is 1 strictly above the strike and 0 otherwise, and gamma is 0.
double callPrice(double stock, double strike, double years_left, double volatility);
double callDelta(double stock, double strike, double years_left, double volatility);
double callGamma(double stock, double strike, double years_left, double volatility);

}  // namespace vanta
