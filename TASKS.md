# Vanta Build Plan

This file is the source of truth. Complete one chunk at a time.

## What Vanta is

Vanta records live AAPL quotes and trades from Alpaca into an append-only file.
On top of that recorder it runs an automatic delta hedger: given a short call
position, it computes the Black-Scholes delta from live prices, holds a matching
number of shares, and rebalances when the gap passes a band. Rebalances are
logged first, then (later chunk) sent to an Alpaca paper account.

## What it is not

- A money-making strategy. Hedging removes price risk and costs spread.
- A real-money trading system. Paper only.
- Vega hedging, multi-leg positions or automatic strike/expiry selection (not in v1).

The hedged call is hypothetical. Nobody sold it to us, so the hedger prices it
with an assumed volatility. The numbers show how the mechanics behave, not what
a real option book would earn.

## Fixed choices

| Area | Choice |
|---|---|
| Language | C++20 |
| Build | CMake presets + vcpkg |
| Tests | Catch2, ASan/UBSan and TSan presets |
| Market data | Alpaca websocket (IEX feed on the free plan) |
| Orders | Alpaca paper API only |
| Pricing | Black-Scholes, interest rate 0, no dividends, constant volatility |
| Reference | `tools/hedge_sim.py` (Python) |

## Rules for every coding session

Read README.md, ARCHITECTURE.md and TASKS.md first. Implement only the requested
chunk. Preserve recorder behavior and its tests. Never put credentials in source,
logs, fixtures or commits. Never enable real-money trading.

Before coding, state the files you expect to change, the interfaces you add, and
the tests that will prove it. After coding: format, build from a clean directory,
run the whole test suite, run the sanitizer presets, and list changed files and
remaining limitations.

Do not tick a box unless its acceptance criteria pass. Commit after each chunk.

## Completed: recorder

- [x] C++20 project, CMake presets, vcpkg, Catch2, strict warnings, ASan/UBSan and TSan presets
- [x] Bounded blocking queue
- [x] Append-only NDJSON `RawRecorder` with credential-payload redaction
- [x] `IWebSocket` wrapper around IXWebSocket
- [x] Environment-based Alpaca config (AAPL only)
- [x] Auth and subscribe messages, message classification
- [x] `AlpacaRecorder` with reconnect backoff and gap markers in the raw file
- [x] `vanta_recorder` binary with Ctrl-C shutdown
- [x] 22 tests pass under both sanitizer presets

Still to check by hand:

- [ ] Record a real market-hours AAPL session and inspect the lines
- [ ] Decide on fsync or document the accepted last-write-loss window
- [ ] Push and watch CI pass

## Chunk 1 - Black-Scholes pricer in C++

Goal: a small, dependency-free pricer that matches `tools/hedge_sim.py`.

Build:

- [ ] `include/vanta/pricing/black_scholes.hpp`, `src/pricing/black_scholes.cpp`
- [ ] `normalCdf`, `callPrice`, `callDelta`, `callGamma` as plain functions (r = 0)
- [ ] Expiry handling: at or past expiry, price is intrinsic value and gamma is 0
- [ ] Invalid input (non-positive price, strike or volatility) is rejected, not silently priced

Tests:

- [ ] Price, delta and gamma match values computed by `tools/hedge_sim.py` to 1e-9
- [ ] Delta from the formula matches a finite-difference of price; gamma matches a finite-difference of delta
- [ ] Delta is between 0 and 1, gamma is never negative
- [ ] Deep in the money, deep out of the money, at the money and at expiry

Acceptance: the default settings give a premium of about 3.43; all tests pass.

## Chunk 2 - Live delta from a second consumer

Goal: the hedger reads live ticks without disturbing the recorder, and logs delta.

Build:

- [ ] Fan-out: a `BoundedQueue::tryPush` that never blocks. The recorder pushes each market-data tick to an optional second queue and counts drops.
- [ ] A minimal parser that reads bid, ask and timestamp from a quote message into integer ticks
- [ ] A hedger thread with its own queue that logs mid price and delta each tick (hardcoded placeholder volatility)
- [ ] A dropped-tick or stale-tick condition is visible to the hedger

Why a second queue: `pop()` removes the item, so two threads sharing one queue would each see different ticks and the recorder would lose data.

Tests:

- [ ] The raw file output is byte-identical with and without the hedger attached
- [ ] A full hedger queue never blocks the recorder
- [ ] Every tick reaches both consumers when neither is slow
- [ ] Parser handles a normal quote, a malformed message and a crossed quote
- [ ] Existing 22 tests still pass

## Chunk 3 - Rebalance decision (no orders)

Goal: decide when to trade, log it, and send nothing.

Build:

- [ ] Position size is configurable (default one contract = 100 shares)
- [ ] Target shares = round(delta x position size); current shares start at 0
- [ ] When the gap is bigger than the band (default 0.05 delta, 5 shares), log a "would rebalance" line with direction and size

Tests:

- [ ] Inside the band: no event. Outside: correct side and size
- [ ] Exactly on the band edge behaves as documented
- [ ] Hand-calculated examples for share targets

## Chunk 4 - Alpaca paper orders

Goal: place real paper orders from the Chunk 3 decisions.

Build:

- [ ] HTTP client for the paper endpoint only; any other base URL is rejected in code
- [ ] Order submission defaults to disabled and needs an explicit setting to turn on
- [ ] A risk check before every order: maximum order size, maximum position, stale data, disconnect
- [ ] Unique client order ID per decision so a retry cannot double-order
- [ ] Share count changes only when the broker reports a fill
- [ ] Log every decision, rejection, order state change and fill (time, price, size, resulting shares, running cash)

Tests (fake broker, no network):

- [ ] Live endpoint is rejected
- [ ] Orders disabled means no request is sent
- [ ] Risk limits reject oversized orders and the rejection is logged
- [ ] Unknown order state disables trading
- [ ] Repeated decision does not duplicate an order
- [ ] Manual check: one small paper order submitted and filled

## Chunk 5 - Implied volatility input

Goal: replace the hardcoded volatility with a real one.

Build:

- [ ] Check what option data the Alpaca account plan actually provides before starting
- [ ] Back out implied volatility from a quoted option price using the Chunk 1 pricer
- [ ] Fall back to a configured constant if there is no usable quote, and log which one is in use

Tests:

- [ ] Price to implied volatility round trip
- [ ] No solution (price below intrinsic value) returns an error
- [ ] Stale option quote does not silently feed the hedger

## Chunk 6 - P&L tracking and validation

Goal: measure how well the hedge did and compare with theory.

Build:

- [ ] Ledger P&L: cash + shares x price - option payoff owed
- [ ] Increment P&L: premium + sum of shares x price change - payoff owed (as in `hedge_sim.py`)
- [ ] Predicted P&L: sum of 0.5 x gamma x S^2 x (priced vol^2 - realized vol^2) x dt
- [ ] A session report comparing the three

Tests:

- [ ] With zero costs the ledger and increment P&L agree
- [ ] With costs they differ by exactly the costs paid
- [ ] A synthetic path reproduces the Python result
- [ ] Averaged over many paths, mean P&L equals C(priced vol) - C(real vol)

Known limit: one live session is one path, so it can confirm sign and rough size
but not precision.

## V1 checklist

- [ ] Pricer matches the Python reference
- [ ] Live delta logged without affecting recording
- [ ] Rebalance decisions logged
- [ ] Paper orders are off by default and limited by the risk check
- [ ] Every rejection, order change and fill is logged
- [ ] P&L comparison produced for at least one real session
- [ ] No credentials in code, logs or fixtures
- [ ] Recorder tests keep passing under both sanitizer presets

## Later ideas (not started)

- Replay the recorded file through the hedger offline
- Spread and slippage model for simulated fills
- Monte Carlo in C++ (the Python version already exists)
- Gamma or vega hedging

## The next task

Chunk 1.
