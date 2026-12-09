#!/usr/bin/env bash
# Record live market data and news (no trades). Ctrl-C stops and drains the recorder.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ -f "$HOME/.vanta_env" ]]; then set -a; source "$HOME/.vanta_env"; set +a; fi
: "${APCA_API_KEY_ID:?Set your Alpaca API key}" "${APCA_API_SECRET_KEY:?Set your Alpaca API secret}"
export VANTA_ALPACA_DATA_URL=wss://stream.data.alpaca.markets/v2/iex VANTA_ALPACA_FEED=iex VANTA_SYMBOL=AAPL
session="${1:-data/recordings/$(date +%Y-%m-%d-%H%M%S)}"
[[ ! -e "$session" ]] || { echo 'Choose a new session directory.' >&2; exit 1; }
recorder=build/release/vanta_recorder
[[ -x "$recorder" ]] || recorder=build/vanta_recorder
[[ -x "$recorder" ]] || { echo 'Build the recorder first (see README).' >&2; exit 1; }
mkdir -p "$session"
# Initialize the manifest before launching either process.
python3 - "$session" <<'PY'
import json,sys
from datetime import date
from pathlib import Path
p=Path(sys.argv[1]); (p/'session.json').write_text(json.dumps({'ticker':'AAPL','session_date':str(date.today()),'market_file':'market.ndjson','news_file':'news.json','scores_file':'scores.json','synthetic':False})); (p/'news.json').write_text('[]'); (p/'scores.json').write_text('[]')
PY
python3 backend/capture_news.py "$session" ${2:+"$2"} & news=$!
"$recorder" "$session/market.ndjson" & market=$!
finish() { kill -INT "$market" 2>/dev/null || true; kill -TERM "$news" 2>/dev/null || true; wait "$market" 2>/dev/null || true; wait "$news" 2>/dev/null || true; echo "Saved $session. Replay: python3 backend/main.py --session $session --model lexicon"; }
trap 'finish; exit 130' INT TERM
wait "$market" || true
finish
