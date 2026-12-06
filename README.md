# Vanta

Vanta records live quotes and trades for one stock (AAPL by default) from Alpaca,
and is being extended with an automatic delta hedger that rebalances shares against
a hypothetical short call option.
It is a learning project about market data, options Greeks and hedging mechanics,
not a trading strategy. Alpaca paper trading only.

## Status

- Working: the market-data recorder (`vanta_recorder`), the C++ Black-Scholes
  call pricer, and a hedger thread that turns live quotes into logged deltas. 76
  tests pass. The hedger passed a check on Alpaca's test stream; it has not yet
  been run on real AAPL during market hours.
- No orders are placed yet. Next: rebalance decisions (log-only), then paper
  orders, implied volatility and a P&L check. See `TASKS.md`.
- `tools/hedge_sim.py` is the Python reference simulation used to check the math.

More detail is in `ARCHITECTURE.md`.

## Build and test

Needs CMake, Ninja and vcpkg (`VCPKG_ROOT` set).

```
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

A `tsan` preset runs the same tests under ThreadSanitizer.

## Run the recorder

Set these environment variables (get paper-trading keys from your Alpaca dashboard,
and keep them out of the repo):

```
APCA_API_KEY_ID
APCA_API_SECRET_KEY
VANTA_ALPACA_DATA_URL    # e.g. wss://stream.data.alpaca.markets/v2/iex
VANTA_ALPACA_FEED        # iex
VANTA_SYMBOL             # optional, defaults to AAPL; any ticker like MSFT or BRK.B
```

Then:

```
./build/debug/vanta_recorder data/raw.ndjson
```

Quotes and trades only flow during market hours (9:30-16:00 Eastern, weekdays).
Press Ctrl-C to stop. Recorded files are ignored by git.

## Watch the hedger

Add these to also run the hedger on the same stream. It models one short call on
the configured ticker and logs the delta of each quote. It places no orders.

```
VANTA_STRIKE                  # required to turn the hedger on, e.g. 100 or 100.5
VANTA_EXPIRATION              # required, UTC, e.g. 2026-12-18T21:00:00Z
VANTA_CONTRACTS               # optional, 1 to 1000 (default 1)
VANTA_VOLATILITY              # optional, annualized (default 0.30)
VANTA_MAX_QUOTE_AGE_SECONDS   # optional, older quotes are skipped (default 5)
```

Each quote produces a log line such as
`hedge: delta quote_time_ns=... age_ms=12.0 mid=100.0000 years_left=0.082192 delta=0.517151`.
Quotes that are malformed, crossed, for another ticker, out of order, stale or
after expiration are logged with a reason and never produce a delta.

## Check it against a live stream

`tools/live_check.sh [seconds]` runs the recorder and hedger for a few seconds and
reports how many quotes were recorded, how many produced a delta, why the rest were
skipped or rejected, and whether any credential leaked into the output. It prints
`RESULT: PASS` or `RESULT: FAIL`.

By default it uses Alpaca's test stream and the fake ticker `FAKEPACA`, which sends
data at any hour. Keys come from the environment or from `~/.vanta_env` (lines like
`export APCA_API_KEY_ID=...`, kept outside the repo, `chmod 600`). The header of the
script shows how to point it at real AAPL during market hours.

## Run the Python reference

```
pip install matplotlib
python tools/hedge_sim.py
```
