"""Reference prototype for the Vanta delta hedger.

We sell one call, hedge it with shares, and see what P&L is left over after
30 days. Run it many times on fake (GBM) stock paths to get a histogram.

The C++ pricer in src/pricing/ is tested against the functions in this file.
Interest rate is 0 and there are no dividends.

    pip install matplotlib
    python tools/hedge_sim.py
"""

import math
import random

import matplotlib.pyplot as plt

# ---------- settings ----------
START_PRICE = 100.0
STRIKE = 100.0
DAYS = 30
STEPS_PER_DAY = 24      # how often we rebalance
PRICED_VOL = 0.30       # the vol we use to price and hedge
REAL_VOL = 0.30         # the vol the fake world actually has
NUM_PATHS = 1000
SEED = 1                # same seed -> same results every run


# ---------- black-scholes (interest rate = 0) ----------
def normal_cdf(x):
    return 0.5 * (1 + math.erf(x / math.sqrt(2)))


def normal_pdf(x):
    return math.exp(-0.5 * x * x) / math.sqrt(2 * math.pi)


def get_d1(stock, strike, years_left, vol):
    return (math.log(stock / strike) + 0.5 * vol * vol * years_left) / (vol * math.sqrt(years_left))


def call_price(stock, strike, years_left, vol):
    if years_left <= 1e-9:
        return max(stock - strike, 0)
    d1 = get_d1(stock, strike, years_left, vol)
    d2 = d1 - vol * math.sqrt(years_left)
    return stock * normal_cdf(d1) - strike * normal_cdf(d2)


def call_delta(stock, strike, years_left, vol):
    if years_left <= 1e-9:
        return 1.0 if stock > strike else 0.0
    return normal_cdf(get_d1(stock, strike, years_left, vol))


def call_gamma(stock, strike, years_left, vol):
    # how fast delta changes when the stock moves (needed for the P&L check)
    if years_left <= 1e-9:
        return 0.0
    d1 = get_d1(stock, strike, years_left, vol)
    return normal_pdf(d1) / (stock * vol * math.sqrt(years_left))


def main():
    random.seed(SEED)

    steps = DAYS * STEPS_PER_DAY
    maturity = DAYS / 365
    dt = maturity / steps

    premium = call_price(START_PRICE, STRIKE, maturity, PRICED_VOL)
    initial_delta = normal_cdf(get_d1(START_PRICE, STRIKE, maturity, PRICED_VOL))

    # These are the same for every simulated stock move.
    drift = -0.5 * REAL_VOL**2 * dt
    shock_scale = REAL_VOL * math.sqrt(dt)

    def run_one_path():
        stock = START_PRICE
        shares = initial_delta
        hedge_pnl = 0.0

        for steps_left in range(steps - 1, -1, -1):
            next_stock = stock * math.exp(drift + shock_scale * random.gauss(0, 1))

            # The shares we already owned earn this move.
            hedge_pnl += shares * (next_stock - stock)
            stock = next_stock

            # Set the hedge for the next move, if there is one.
            if steps_left > 0:
                years_left = steps_left * dt
                shares = normal_cdf(get_d1(stock, STRIKE, years_left, PRICED_VOL))

        payoff = max(stock - STRIKE, 0.0)
        return premium + hedge_pnl - payoff

    results = [run_one_path() for _ in range(NUM_PATHS)]
    average = sum(results) / len(results)
    spread = math.sqrt(sum((pnl - average) ** 2 for pnl in results) / len(results))

    print(f"premium     : {premium:.2f}")
    print(f"average P&L : {average:.3f}")
    print(f"std of P&L  : {spread:.3f}")

    plt.hist(results, bins=50)
    plt.xlabel("P&L per share ($)")
    plt.ylabel("Number of paths")
    plt.title("Delta-hedged short call")
    plt.savefig("pnl_histogram.png")
    plt.show()


if __name__ == "__main__":
    main()
