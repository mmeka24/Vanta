# Vanta (minimal)

A small research engine for evaluating financial-news sentiment against a passive stock holding strategy. No real orders, options, hedging, database, or web framework.

## Run the offline demo

Python 3.11+; standard library only.

```sh
python3 backend/main.py
open report.html
python3 -m unittest discover -s backend/tests -v
```

The report has a model selector, a historical playback slider and play/pause, equity curves and a decision log. The browser visualizes the Python engine's precomputed results; the actual event simulation lives in Python. The included demo is synthetic, not evidence of market performance.

## Three pieces to understand

1. **Record:** `src/alpaca/recorder.cpp` receives market data over a WebSocket. It pushes messages to a mutex/condition-variable bounded FIFO, and a writer thread appends them to NDJSON with sequence numbers and receipt timestamps.
2. **Replay:** `backend/feed.py` reads quotes and news scores, sorts by availability time with explicit tie-breakers, and returns events. `Replay` in `backend/engine.py` advances a virtual clock and walks the event list once. Rewinding resets the engine and replays from the start.
3. **Backtest:** `Engine` starts two $100k simulated portfolios with 50% stock exposure. The hold baseline never adjusts. Each newly available sentiment score proposes 25%, 50%, or 75% exposure depending on the thresholds −0.25 and +0.25. The order fills at the next quote at least 500 ms later (ask for buys, bid for sells, $0.005 per share commission). Stale prices, disconnects and expired/pending orders block adjustments. Whole-share quantities and `Decimal` money make accounting simple. Each valid quote marks both portfolios to the midpoint.

The two supported signal inputs are previously recorded FinBERT scores and an elementary keyword baseline. FinBERT uses the actual recorded score-availability time; keyword scores use a declared 1-second delay. A small matched-headline comparison reports Pearson correlation with five-minute forward midpoint returns, using a common start after both scores exist. This is descriptive, not conclusive evidence of predictive power. Neither model proves alpha.

## Capture real market data

C++20, CMake, Ninja and vcpkg are required. Set `VCPKG_ROOT` to your vcpkg directory.

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
# Set APCA_API_KEY_ID and APCA_API_SECRET_KEY in your shell; never commit them.
export VANTA_ALPACA_DATA_URL=wss://stream.data.alpaca.markets/v2/iex
export VANTA_ALPACA_FEED=iex
export VANTA_SYMBOL=AAPL
./build/release/vanta_recorder data/raw.ndjson
```

The recorder records live market data only; the dashboard replays recorded sessions. To use a real recording, create a session directory with `session.json` (ticker, session_date, market_file, optional news_file and scores_file, synthetic=false). See `data/demo/session.json` for the schema. News entries need `id`, `headline`, optional `summary`, and a timezone-aware `received_at`. FinBERT score entries need `provider_id`, `model_id=finbert`, `origin=live`, `status=ok`, `polarity`, and `available_at`. Run:

```sh
python3 backend/main.py --session path/to/session --model lexicon
```

Optional: record real news in a second terminal during the market session. Create a fresh directory and record the market stream to the expected filename in the first terminal:

```sh
mkdir -p data/my-session
./build/release/vanta_recorder data/my-session/market.ndjson
```

The news recorder automatically creates the session manifest:

```sh
python3 backend/capture_news.py data/my-session --ticker AAPL
# Optional local FinBERT inference: install torch and transformers first.
python3 backend/capture_news.py data/my-session --ticker AAPL --finbert
```

Use one recorder command per news session, not both simultaneously. This polls every 30 seconds with a ten-minute overlap and records receipt times, not original publication times. FinBERT scores are saved with completion timestamps. It is a small best-effort collector, not a guaranteed complete news feed. It may download the pinned FinBERT model on first use if enabled. No credentials or network calls are required for replay.

## Real data tonight or tomorrow

**After hours:** download a historical interval (actual IEX quotes and news, no live connection needed). The example is December 9, 2026, 9:30–10:00 a.m. Eastern. Requires Alpaca credentials and network access.

```sh
set -a; source ~/.vanta_env; set +a
python3 backend/download_history.py data/recordings/history-2026-12-09 --start 2026-12-09T14:30:00Z --end 2026-12-09T15:00:00Z
python3 backend/main.py --session data/recordings/history-2026-12-09 --model lexicon
open report.html
```

**During market hours:** after building the recorder, run both collectors with one command:

```sh
bash scripts/record.sh data/recordings/2026-12-10
# Stop with Ctrl-C, then replay:
python3 backend/main.py --session data/recordings/2026-12-10 --model lexicon
open report.html
```

Add `--finbert` as the second argument to `record.sh` for optional model scoring (requires torch/transformers). After such a recording, use `--model both` for comparison. Historical import uses exchange timestamps and later of article publication/update times as proxies; unlike live capture it cannot measure actual delivery latency and does not run FinBERT. A quiet news interval may yield no signals. Real data stays local and is ignored by Git.

## Tradeoffs and scope

- The queue blocks its producer at capacity: bounded memory, but prolonged stalls can cause network gaps.
- Replay loads and sorts all events (O(n log n) sort, O(n) memory); a streaming merge could scale better.
- The simulator reacts to individual scored headlines rather than rolling windows. It uses a simple deterministic fill model, not actual liquidity, market impact, or exchange order matching.
- The model comparison is descriptive; collect more real data and control for inference delay and market exposure before drawing a conclusion.

## What was removed

Options hedging, broker order submission, defensive strategy, rolling sentiment, statistical research dashboard, SQLite/API/run manager, live UI publishing and model-download infrastructure. The older project is untouched.
