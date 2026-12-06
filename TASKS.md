# Vanta Build Plan

This file is the source of truth. Complete one chunk at a time.

## What Vanta is

Vanta records live quotes and trades from Alpaca into an append-only file. On top
of that recorder it runs an automatic delta hedger for **one configurable stock
and one hypothetical short call per run**. Start it with AAPL (the default) or
another ticker, watch it turn quotes into hedge decisions, and see what the hedge
cost and how well it worked.

The option is modeled. The stock hedge runs in log-only mode or submits orders to
an Alpaca paper account.

```
tick -> recorder queue -> raw recording
     -> hedger queue -> quote, time left, volatility
                     -> delta and rebalance decision
                     -> risk check -> paper order -> confirmed fill
                     -> position and P&L
```

## What it is not

- A money-making strategy. Hedging removes price risk and costs spread.
- A real-money trading system. Paper only.
- Vega hedging, multi-leg positions or automatic strike/expiry selection.
- Long calls, puts or several tickers at once (see "After V1").

The hedged call is hypothetical. Nobody sold it to us, so the hedger prices it
with a modeled volatility. The numbers show how the mechanics behave, not what a
real option book would earn.

## Fixed choices

| Area | Choice |
|---|---|
| Language | C++20 |
| Build | CMake presets + vcpkg |
| Tests | Catch2, ASan/UBSan and TSan presets |
| Market data | Alpaca websocket (IEX feed on the free plan) |
| Orders | Alpaca paper API only |
| Pricing | Black-Scholes, interest rate 0, no dividends, constant volatility |
| Numbers | The pricer uses floating point. Cash, quote prices and fills are fixed-point integers, with one documented conversion between the two. |
| Reference | `tools/hedge_sim.py` (Python) is the numerical reference |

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
- [x] Environment-based Alpaca config (AAPL only until Chunk 2)
- [x] Auth and subscribe messages, message classification
- [x] `AlpacaRecorder` with reconnect backoff and gap markers in the raw file
- [x] `vanta_recorder` binary with Ctrl-C shutdown
- [x] 22 recorder tests pass under both sanitizer presets

Still to check by hand:

- [ ] Record a real market-hours session and inspect the lines
- [ ] Decide on fsync or document the accepted last-write-loss window
- [ ] Watch CI pass
- [ ] Run `tools/live_check.sh` against real AAPL (IEX) during market hours. The test-stream run passed on 2026-12-05.

## Chunk 1 - Black-Scholes pricer in C++ (done)

Goal: the shared math layer, matching `tools/hedge_sim.py`.

- [x] `include/vanta/pricing/black_scholes.hpp`, `src/pricing/black_scholes.cpp`
- [x] `normalCdf`, `callPrice`, `callDelta`, `callGamma` as plain functions (r = 0)
- [x] Expiry handling: at or past expiry, price is intrinsic value and gamma is 0
- [x] Invalid input (non-positive price, strike or volatility) is rejected, not silently priced
- [x] Price, delta and gamma match the Python reference to 1e-9
- [x] Delta and gamma match finite differences
- [x] Delta is between 0 and 1, gamma is never negative
- [x] Deep in the money, deep out of the money, at the money and at expiry

Default inputs (stock 100, strike 100, 30 days, volatility 0.30) give a premium of
3.43014 per share and a delta of 0.51715. For one 100-share contract that is a
hedge target of 52 long shares.

## Chunk 2 - Configurable ticker and delta from live quotes (done; passed on Alpaca's test stream, real AAPL run pending)

Goal: the hedger reads live quotes without disturbing the recorder, and logs delta
for the configured ticker.

Build:

- [x] Configuration for ticker (default AAPL), strike, expiration timestamp, contract count and initial volatility
- [x] The configured ticker is the single source for the data subscription, quote validation, hedge position and eventual order symbol. Replace the AAPL-only check in `config.cpp` with a ticker-format check.
- [x] A `BoundedQueue::tryPush` that never blocks, a hedger queue and a hedger thread. Every tick reaches both the recorder and the hedger.
- [x] If the hedger queue is full: count the drop and flag the data as stale through a signal (for example an atomic) that still reaches the hedger when its queue is full
- [x] The raw recording path stays independent of the hedger
- [x] The hedger parses bid, ask, symbol and timestamp into fixed-point prices, then computes the midpoint and time left
- [x] Log the quote, its age and the resulting delta
- [x] An injectable clock drives expiration and freshness checks so tests can advance time without waiting
- [x] Document the fixed-point to floating-point conversion used for the pricer

Why a second queue: `pop()` removes the item, so two threads sharing one queue
would each see different ticks and the recorder would lose data.

Done when:

- [x] The same fixture gives byte-identical recorder output with the hedger attached or detached
- [x] A full hedge queue cannot delay recording
- [x] A second ticker works in a test
- [x] Malformed, crossed, out-of-order and wrong-symbol quotes never drive a hedge decision
- [x] The existing recorder tests still pass

To try it (needs paper keys and market hours): set the recorder variables from the
README plus `VANTA_STRIKE` and `VANTA_EXPIRATION`, and run `vanta_recorder`. The
hedger logs one `hedge:` line per quote. The order symbol follows the same ticker
when orders arrive in Chunk 4.

Limits found while building it:

- A dropped tick is reported on the next reading, even if the dropped ticks came after that one. It is a cautious "the data has a gap" flag, not an exact position in the stream.
- A disconnect is not signaled to the hedger. It only shows up as quotes going stale. Chunk 4 adds an explicit connection state.
- Quote age compares the local clock with the exchange timestamp, so clock skew changes the age. A quote from the future is not rejected.
- Checked on Alpaca's real test stream on 2026-12-05 with `tools/live_check.sh` (ticker FAKEPACA): 4 messages recorded, 4 deltas, nothing skipped, rejected or dropped, no credentials in the output. Quote times were a few milliseconds ahead of the local clock (negative age), which is the clock-skew limit above.
- Not yet run on real IEX AAPL during market hours. Behavior at real message volume (queue pressure, dropped ticks) is untested, and real IEX quotes are assumed to use the same fields as the test stream.

## Chunk 3 - Turn delta into a trade decision (log-only)

Goal: one deterministic, easy-to-inspect decision, with no orders.

Build:

- [ ] A function taking target shares, shares held and the rebalance band and returning buy, sell or hold with a quantity
- [ ] `target shares = round(call delta x 100 x contract count)` and `trade quantity = target shares - shares held`
- [ ] With a five-share band: held 52, target 57 means hold. Held 52, target 58 means log `would buy 6`.
- [ ] Each log line includes quote time, delta, current shares, target shares and the reason
- [ ] A fake fill model with an explicit execution price for multi-tick demos
- [ ] A log-only decision never changes the actual position. Keep what the system wanted to do separate from what it did.

Done when:

- [ ] A recorded or synthetic sequence gives predictable buy, sell and hold decisions, including at the exact band edge
- [ ] Replaying the same sequence gives the same decisions and makes no broker calls

## Chunk 4 - Paper execution and uncertain orders

Goal: place paper orders safely, including when the outcome is unclear.

Build:

- [ ] Paper execution is off by default and needs an explicit setting. The paper endpoint is enforced in code; any other base URL is rejected.
- [ ] One outstanding hedge order at a time
- [ ] Before submission, check symbol, data freshness, connection state, order size, projected position and whether the broker state is known
- [ ] A fill updates position and cash. An acknowledgment only means the order was accepted.
- [ ] Generate a unique client order ID before sending. After a timeout, use it to reconcile with the broker before any retry.
- [ ] Handle partial fills and repeated fill updates so a repeated message cannot add shares twice
- [ ] While an order is unresolved, do not stack new orders on the same target
- [ ] Log every decision, rejection, order state change and fill

Done when (fake broker, no network):

- [ ] Disabled execution sends nothing
- [ ] Risk rejections are logged
- [ ] A partial fill is handled
- [ ] A duplicate update does not double-count
- [ ] A disconnect disables trading
- [ ] A timeout after the broker accepted the order is reconciled, not retried blindly
- [ ] One manual paper session recorded: decision, submission, confirmed fill and resulting position

## Chunk 5 - Implied volatility input

Goal: replace the fixed volatility with one backed out of a real option quote.

Build:

- [ ] First verify what option quote data the Alpaca account provides
- [ ] Use a quote for the same ticker, strike and expiration as the modeled call
- [ ] From a usable midpoint, solve for the volatility that makes the Chunk 1 pricer reproduce the price (bracketed bisection is enough)
- [ ] Log whether each volatility came from a quote or the configured fallback
- [ ] A stale quote, bad market or price the model cannot reproduce causes a visible fallback
- [ ] Record the opening premium and opening volatility at inception. Later volatility updates change the hedge target but never the premium collected.

Done when:

- [ ] A price generated from a known volatility round-trips through the solver
- [ ] Stale or invalid option quotes produce the documented fallback

## Chunk 6 - Reconcile P&L and run the experiment

Goal: measure how well the hedge worked, and show how band size changes it.

Build:

- [ ] Ledger P&L: premium, cash, fills and marked stock value
- [ ] Increment P&L: gains and losses from the shares held during each stock move
- [ ] At expiry both subtract the actual modeled call payoff. Before expiry, report marked P&L using the call's remaining model value.
- [ ] Use the same marks and cost assumptions for both. With zero costs and fills at the mark they must agree. Fills away from the mark and fees are accounted for explicitly.
- [ ] Compare against the gamma-and-volatility prediction on controlled simulations with fixed pricing volatility
- [ ] Seeded experiment: the same stock paths run against several hedge bands

Report for each band:

| Metric | What it answers |
|---|---|
| Mean P&L | Did the result line up with the modeled premium and realized volatility? |
| P&L standard deviation | How much did the result vary across paths? |
| Rebalances and shares traded | How much trading did each band need? |
| P&L after modeled costs | How much did execution costs change the trade-off? |

Done when:

- [ ] A hand-calculated path reconciles exactly
- [ ] A synthetic path matches Python
- [ ] A seeded experiment shows how band size affects hedge error and trading activity
- [ ] For the matched-volatility simulation, the mean is consistent with zero relative to its Monte Carlo standard error

## Demo

Show the same quote stream in two short runs. In the first, walk through a quote,
the delta, the share target, a paper fill and the resulting P&L. In the second,
force a stale quote or an uncertain order response and show why the system
pauses. Finish with the band comparison: how much hedge accuracy was gained for
the extra trading.

## V1 checklist

- [x] Pricer matches the Python reference
- [ ] Ticker is configurable and live delta is logged without affecting recording
- [ ] Rebalance decisions logged in log-only mode
- [ ] Paper orders are off by default, limited by the risk check, and safe after a timeout
- [ ] Every rejection, order change and fill is logged
- [ ] Implied volatility with a visible fallback
- [ ] Two P&L calculations reconcile and the band experiment is reported
- [ ] No credentials in code, logs or fixtures
- [ ] Recorder tests keep passing under both sanitizer presets

## After V1 (not started)

Finish the single-position workflow first. Long calls and puts can reuse the hedge
loop with different payoffs and signed deltas. Several tickers at once need a
separate order, position and P&L lifecycle per symbol, so they come later.

Other ideas: replay a recording through the hedger offline, a spread and slippage
model for simulated fills, gamma or vega hedging.

## The next task

Chunk 3.
