# Vanta Architecture

## Goal

Record live market data for one configured stock (AAPL by default) from Alpaca,
and on top of it run an automatic delta hedger for one hypothetical short call
per run. The strike, expiration and contract count come from configuration. The
hedger first logs what it would trade, then places Alpaca paper orders. See
TASKS.md for the chunk order.

## What exists today

```
Alpaca websocket
      |
IWebSocket (IXWebSocket)
      |  socket thread: classify message, push market data
      v
BoundedQueue<Incoming>
      |  writer thread
      v
RawRecorder -> data/raw.ndjson   (append-only)
```

- `recording/` holds the queue and the NDJSON writer. No networking.
- `alpaca/` holds config, protocol helpers, the websocket wrapper and `AlpacaRecorder`.
- `vanta_recorder` is the binary that wires them together.

Each line in the file is `{"seq","source","arrival_ns","payload"}`. The payload is
Alpaca's text, untouched. The recorder never reads prices. On a disconnect it
writes `vanta_status` lines so gaps are visible. Payloads that look like
credentials are replaced by a `redacted` line.

## What gets added

Built so far (Chunk 2): the second queue, the quote parser, the delta tracker and
the hedger thread, up to the logged delta. Everything after the delta is planned
(Chunks 3 to 6). `vanta_recorder` starts the hedger only when `VANTA_STRIKE` is set.

```
                 +--> BoundedQueue (recorder) --> RawRecorder --> raw.ndjson
tick (from socket)
                 +--> BoundedQueue (hedger) --> quote parser
                                                    |
                                          Black-Scholes delta
                                                    |
                                       band check: |target - held| > band ?
                                                    |
                                               risk check
                                                    |
                                       Alpaca paper order --> fill
                                                    |
                                          ledger + P&L log
```

### Why a second queue

`BoundedQueue::pop()` removes the item. If the hedger and the writer shared one
queue they would each get different ticks. So the recorder pushes every tick to
both queues. The recorder's own push may block (that is its backpressure). The
hedger's push never blocks: if the hedger falls behind, the tick is dropped and
counted. Because the queue is full at that moment, the stale flag cannot travel
through it, so it is a separate signal (for example an atomic) that the hedger
checks every loop. A dropped tick makes the hedger treat its data as stale and
stop trading until fresh data arrives. The recording must never slow down
because of the hedger.

### Threads

| Thread | Owns |
|---|---|
| socket | receives, classifies, pushes to both queues |
| writer | `RawRecorder` and the file |
| hedger | position, cash, orders, P&L (no other thread touches these) |
| main | start, reconnect backoff, shutdown |

Queues are the only shared state.

### Pricing

Black-Scholes with interest rate 0, no dividends, constant volatility. It returns
price, delta and gamma. `tools/hedge_sim.py` is the reference; the C++ tests
compare against its numbers.

The modeled call is fixed per run: ticker, strike, expiration, contract count,
and an opening premium and opening volatility recorded at inception. Later
volatility updates change the hedge target but never the premium collected.
Expiration and quote freshness are measured with an injectable clock, so tests
can advance time without waiting.

Prices, cash, share counts and order prices are integers. The pricer is the one
place that uses `double`, and only for the price and Greek math.

### Hedging rule

Target shares = round(delta x 100 x contract count). If the gap to the shares
held is bigger than the band, trade the difference (with a five-share band, a gap
of 5 is a hold and a gap of 6 is a trade). Shares held change only when the
broker confirms a fill. In log-only mode the decision is logged but the actual
position never changes. Only one hedge order is outstanding at a time, and after
a timeout the order is reconciled by its client ID before any retry.

### P&L

Two independent calculations should agree when costs are zero:

- ledger: cash + shares x price - payoff owed
- increments: premium + sum of (shares x price change) - payoff owed

With costs they differ by exactly the costs paid. A third number, the theoretical
0.5 x gamma x S^2 x (priced vol^2 - realized vol^2) sum, is compared against them.

## Safety and failure behavior

- Paper endpoint only. Any other order URL is rejected in code.
- Order submission is off unless explicitly enabled.
- Every order goes through the risk check (size, position, stale data, disconnect).
- A disconnect, stale data or unknown broker state turns trading off.
- Every decision, rejection, order change and fill is logged.
- Credentials are read from the environment and never written to logs, fixtures or the raw file.

## Known limits

- The hedged option is hypothetical and priced with an assumed volatility.
- Black-Scholes assumes constant volatility and no jumps. Real markets have both.
- The free IEX feed covers one exchange, so quotes and sizes are thin.
- Paper fills do not model queue position or market impact.
- One live session is one price path, so it cannot prove a hedge is good.
- One ticker per run (AAPL by default, set with `VANTA_SYMBOL`). Several tickers at
  once are not planned for v1.
- The hedger's delta logging passed on Alpaca's test stream but has not been run on
  real AAPL at market volume, and a disconnect only shows up as quotes going stale
  until Chunk 4 adds a connection state.
