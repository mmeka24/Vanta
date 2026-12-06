# Vanta Project Instructions

## Required context

Before making changes, read:

- README.md
- ARCHITECTURE.md
- TASKS.md

## Scope

- Implement only the requested TASKS.md chunk.
- Do not begin future chunks.
- Avoid unrelated refactors or unnecessary abstractions.
- Ask before materially changing the architecture.
- V1 hedges one configured stock per run, using Alpaca paper trading only. AAPL is the default, and the code accepts only AAPL until Chunk 2 makes the ticker configurable.
- No long calls, puts, or simultaneous tickers in V1.

## Architecture invariants

- The recorder's raw file is append-only, and the recorder never blocks on the hedger.
- The hedger has its own queue and thread. Only the hedger thread mutates position, cash, orders and P&L.
- Prices, cash, share counts and order prices use fixed-point integers. The Black-Scholes pricer may use double internally for price and Greek math only; convert before the result touches cash, fills or orders.
- Every rebalance decision must pass through the risk check before an order is sent.
- Decision code gets time from tick timestamps or an injected clock, not the system clock, so tests are deterministic.
- Tests make no network requests.
- Deterministic inputs must produce deterministic outputs (seed any randomness).

## Trading safety

- Never enable real-money trading.
- Paper order submission must default to disabled.
- Never bypass the risk check.
- Never place credentials in code, logs, fixtures, or commits.
- Disconnects, stale data, and unknown broker state must disable trading.
- Every rejection, order transition, and fill must be logged.

## Implementation workflow

Before coding:

1. Explain the requested change.
2. List the files you expect to modify.
3. Describe the tests you will add.

After coding:

1. Format all changed code.
2. Build from a clean directory.
3. Run the complete test suite.
4. Run relevant sanitizer checks.
5. Summarize changed files and remaining limitations.

Do not mark a TASKS.md item complete unless its acceptance criteria pass.
