# Vanta Architecture

## Goal

Record live AAPL market data from Alpaca, and on top of it run an automatic
delta hedger for a hypothetical short call. The hedger first logs what it would
trade, then places Alpaca paper orders. See TASKS.md for the chunk order.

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
counted, and a dropped tick makes the hedger treat its data as stale. The
recording must never slow down because of the hedger.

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

Prices, cash, share counts and order prices are integers. The pricer is the one
place that uses `double`, and only for the price and Greek math.

### Hedging rule

Target shares = round(delta x position size). If the gap to the shares held is
bigger than the band, trade the difference. Shares held change only when the
broker confirms a fill.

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
- The recorder is AAPL only by design for v1.
