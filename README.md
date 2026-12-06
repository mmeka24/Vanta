# Vanta

Vanta records live quotes and trades for one stock (AAPL by default) from Alpaca,
and is being extended with an automatic delta hedger that rebalances shares against
a hypothetical short call option.
It is a learning project about market data, options Greeks and hedging mechanics,
not a trading strategy. Alpaca paper trading only.

## Status

- Working: the market-data recorder (`vanta_recorder`), the C++ Black-Scholes
  call pricer, and a hedger thread that turns live quotes into deltas and
  rebalance decisions. 150 tests pass. The hedger passed a check on Alpaca's test
  stream; it has not yet been run on real AAPL during market hours.
- Paper orders are built and tested against a fake broker, and are off unless you
  ask. The order code has never talked to real Alpaca: the first real paper order
  is still to do. Next: implied volatility and a P&L check. See `TASKS.md`.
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
the configured ticker and logs the delta and the hedge decision for each quote. By
default it places no orders (see "Send paper orders" below).

```
VANTA_STRIKE                  # required to turn the hedger on, e.g. 100 or 100.5
VANTA_EXPIRATION              # required, UTC, e.g. 2026-12-18T21:00:00Z
VANTA_CONTRACTS               # optional, 1 to 1000 (default 1)
VANTA_VOLATILITY              # optional, annualized (default 0.30)
VANTA_MAX_QUOTE_AGE_SECONDS   # optional, older quotes are skipped (default 5)
```

Each quote produces a delta line and a decision line, such as
`hedge: delta quote_time_ns=... age_ms=12.0 mid=100.0000 years_left=0.082192 delta=0.517151`
and
`hedge: rebalance would buy 52 ... held=0 target=52 band=5 reason=gap 52 above band 5`.
Quotes that are malformed, crossed, for another ticker, out of order, stale or
after expiration are logged with a reason and never produce a delta.

With orders off, the position stays at zero, so the decision line says `would buy`
whenever the target is more than the band above zero. That is expected.

Optional: `VANTA_BAND_SHARES` (default 5), the width of the no-trade band.

## Send paper orders

Off by default. To send each decision as a limit order to your Alpaca **paper**
account, also set:

```
VANTA_ORDERS_ENABLED=true     # exactly true; anything else is an error
VANTA_MAX_ORDER_SHARES        # optional, default 100 per contract
VANTA_MAX_POSITION_SHARES     # optional, default 100 per contract
```

The program logs a warning that orders are enabled. The trading endpoint is fixed to
`https://paper-api.alpaca.markets`; any other `VANTA_ALPACA_TRADING_URL` stops it at
startup. Every order passes a risk check first, only one order is open at a time,
and an order whose outcome is unknown is looked up by its client id before anything
else is sent. Orders are day limit orders at the ask or bid, so one placed after
hours waits for the open. See `TASKS.md` (Chunk 4) for the known limits, and use paper
keys only.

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
