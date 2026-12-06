# Vanta

Vanta records live quotes and trades for one stock (AAPL for now) from Alpaca, and
is being extended with an automatic delta hedger that rebalances shares against a
hypothetical short call option.
It is a learning project about market data, options Greeks and hedging mechanics,
not a trading strategy. Alpaca paper trading only.

## Status

- Working: the market-data recorder (`vanta_recorder`) and C++ Black-Scholes
  call pricer, with 26 passing tests.
- Next: live delta, then rebalance rules, paper orders and a P&L check. See
  `TASKS.md`.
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
VANTA_SYMBOL             # AAPL (the only symbol supported)
```

Then:

```
./build/debug/vanta_recorder data/raw.ndjson
```

Quotes and trades only flow during market hours (9:30-16:00 Eastern, weekdays).
Press Ctrl-C to stop. Recorded files are ignored by git.

## Run the Python reference

```
pip install matplotlib
python tools/hedge_sim.py
```
