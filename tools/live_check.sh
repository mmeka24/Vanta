#!/usr/bin/env bash
# Runs vanta_recorder with the hedger for a few seconds and checks what came back.
#
#   tools/live_check.sh [seconds]        (default 20)
#
# It needs APCA_API_KEY_ID and APCA_API_SECRET_KEY, either already exported or in
# ~/.vanta_env (lines like: export APCA_API_KEY_ID=...). Keep that file out of the repo.
#
# By default it uses Alpaca's test stream and the fake ticker FAKEPACA, which sends
# data around the clock, so it works on weekends too. For a real market-hours check:
#
#   VANTA_ALPACA_DATA_URL=wss://stream.data.alpaca.markets/v2/iex \
#   VANTA_ALPACA_FEED=iex VANTA_SYMBOL=AAPL VANTA_STRIKE=<near the price> \
#   tools/live_check.sh 60
#
# Nothing secret is printed. The script also checks that the key and secret do not
# appear in the recording or the log.

set -euo pipefail

seconds_to_run="${1:-20}"
bin="${VANTA_BIN:-./build/debug/vanta_recorder}"

env_file="${VANTA_ENV_FILE:-$HOME/.vanta_env}"
if [ -f "$env_file" ]; then
    set -a
    # shellcheck disable=SC1091
    . "$env_file"
    set +a
fi
: "${APCA_API_KEY_ID:?set APCA_API_KEY_ID (or put it in ~/.vanta_env)}"
: "${APCA_API_SECRET_KEY:?set APCA_API_SECRET_KEY (or put it in ~/.vanta_env)}"

if [ ! -x "$bin" ]; then
    echo "cannot find $bin; build first: cmake --build --preset debug" >&2
    exit 2
fi

in_two_weeks="$(date -u -v+14d +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || date -u -d '+14 days' +%Y-%m-%dT%H:%M:%SZ)"
export VANTA_ALPACA_DATA_URL="${VANTA_ALPACA_DATA_URL:-wss://stream.data.alpaca.markets/v2/test}"
export VANTA_ALPACA_FEED="${VANTA_ALPACA_FEED:-test}"
export VANTA_SYMBOL="${VANTA_SYMBOL:-FAKEPACA}"
export VANTA_STRIKE="${VANTA_STRIKE:-100}"
export VANTA_EXPIRATION="${VANTA_EXPIRATION:-$in_two_weeks}"

raw="$(mktemp)"
log="$(mktemp)"
trap 'rm -f "$raw" "$log"' EXIT

echo "stream : $VANTA_ALPACA_DATA_URL  ticker: $VANTA_SYMBOL  strike: $VANTA_STRIKE  for ${seconds_to_run}s"

"$bin" "$raw" >"$log" 2>&1 &
pid=$!
sleep "$seconds_to_run"
kill -INT "$pid" 2>/dev/null || true
wait "$pid" || true

count() { grep -cE "$1" "$2" || true; }
reasons() { grep "$1" "$2" | grep -o 'reason=[a-z_]*' | sort | uniq -c | tr '\n' ' ' || true; }

# Inside the recording the message is a JSON string, so its quotes are escaped:
# \"T\":\"q\". The optional space makes this work however the sender spaces its JSON.
lines="$(wc -l <"$raw" | tr -d ' ')"
quotes="$(count '\\"T\\": ?\\"q\\"' "$raw")"
trades="$(count '\\"T\\": ?\\"t\\"' "$raw")"
deltas="$(count 'hedge: delta ' "$log")"
skipped="$(count 'hedge: skipped' "$log")"
rejected="$(count 'hedge: rejected' "$log")"
drops="$(count 'dropped ticks' "$log")"
leaks="$(cat "$raw" "$log" | { grep -cF -e "$APCA_API_SECRET_KEY" -e "$APCA_API_KEY_ID" || true; })"

echo
echo "== what the recorder wrote =="
echo "lines in raw file : $lines   (quotes: $quotes, trades: $trades)"
echo "first line        : $(head -n 1 "$raw" | cut -c1-240)"
echo
echo "== what the hedger logged =="
echo "delta readings    : $deltas"
echo "skipped quotes    : $skipped   $(reasons 'hedge: skipped' "$log")"
echo "rejected quotes   : $rejected   $(reasons 'hedge: rejected' "$log")"
echo "dropped-tick notes: $drops"
echo "first readings:"
grep 'hedge: delta ' "$log" | head -n 3 | sed 's/^.*hedge: /  /' || true
echo
echo "== errors and warnings in the log =="
grep -E '\[(error|warning)\]' "$log" | sed 's/^\[[^]]*\] //' | sort | uniq -c | head -n 8 || true
echo
echo "secrets found in recording or log: $leaks"

echo
problems=""
[ "$lines" -gt 0 ] || problems="$problems no data was recorded;"
[ "$quotes" -gt 0 ] || problems="$problems no quotes were recorded;"
[ "$deltas" -gt 0 ] || problems="$problems no quote produced a delta (see skipped/rejected reasons above);"
[ "$leaks" -eq 0 ] || problems="$problems a credential appeared in the output;"

if [ -z "$problems" ]; then
    echo "RESULT: PASS"
else
    echo "RESULT: FAIL -$problems"
    exit 1
fi
