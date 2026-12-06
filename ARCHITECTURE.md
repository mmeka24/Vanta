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

Built so far (Chunks 1 to 4): everything in the diagram down to the paper order and
the fill. Still planned: implied volatility (Chunk 5) and P&L (Chunk 6).
`vanta_recorder` starts the hedger only when `VANTA_STRIKE` is set, and sends orders
only when `VANTA_ORDERS_ENABLED=true`.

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

The same queue object carries the connection state. The recorder marks the link up
once it is subscribed and down when a connection ends, and keeps a disconnect
counter, so a drop that healed before the hedger looked is still noticed. The
hedger passes both facts (link up, data gap) to the executor with every decision.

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

### Executors and orders

The hedger decides and an `Executor` acts. The hedger asks the executor how many
shares are held, so what the system wanted stays separate from what it did.

| Executor | What it does |
|---|---|
| `LogOnlyExecutor` (default) | Logs decisions. The position stays zero. |
| `FakeFillExecutor` | Fills at an explicit price (midpoint or across the spread). Used in tests. |
| `PaperExecutor` | Sends limit orders to the Alpaca paper account. |

`PaperExecutor` keeps these rules:

- Every order passes `checkOrder()` first: bad quantity, wrong symbol, unknown broker
  state, link down, data gap, stale quote, oversized order, position outside 0 to the maximum.
- One order is outstanding at a time. A decision that arrives meanwhile is logged and
  dropped.
- The client order id is made before sending. If the reply never arrives the order may
  exist, so the executor asks the broker for that id and does nothing else until it
  knows. It never retries blindly.
- Fills come from the broker's cumulative totals, so a repeated report adds nothing. A
  submit acknowledgment changes no shares.
- An unrecognised status, fill numbers that go backwards or exceed the order, refused
  keys, or an order unresolved for two minutes turn trading off. Fills for an order
  already in flight are still recorded.

```
decision -> risk check -> submit --+-> accepted -> partial fills -> filled | canceled
                                   +-> rejected (cleared, may decide again)
                                   +-> timeout or 5xx -> unconfirmed
                                          ask by client id -> found (carry on)
                                                              not placed (cleared)
                                                              cannot ask (stay blocked)
```

`AlpacaBroker` talks only to `https://paper-api.alpaca.markets`: any other endpoint is
refused when it is built. Replies are read as: an order means a report, 401 or 403 means
the keys were refused, 400/404/422 means the order was not taken, and a timeout, 5xx or
unreadable reply means the outcome is unknown.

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
- The broker and HTTP code have never talked to real Alpaca; they are tested with fakes
  and a local HTTP server. TASKS.md lists the limits found in Chunk 4.
- The hedger's delta logging passed on Alpaca's test stream but has not been run on
  real AAPL at market volume, and a disconnect only shows up as quotes going stale
  until Chunk 4 adds a connection state.
