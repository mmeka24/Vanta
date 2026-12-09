"""Load a recorded session into one ordered stream of available events."""
from dataclasses import dataclass
from datetime import datetime, timezone
from decimal import Decimal
from pathlib import Path
import json
import gzip
import re

SECOND = 1_000_000_000


@dataclass(frozen=True)
class Event:
    time: int
    seq: int
    kind: str
    data: dict


def timestamp(value):
    if isinstance(value, int):
        return value
    dt = datetime.fromisoformat(value.replace('Z', '+00:00'))
    if dt.tzinfo is None:
        raise ValueError('timestamps must include a timezone')
    delta = dt - datetime(1970, 1, 1, tzinfo=timezone.utc)
    return (delta.days * 86400 + delta.seconds) * SECOND + delta.microseconds * 1000


def market_events(path, ticker):
    events = []
    previous = 0
    text = gzip.open(path, "rt").read() if Path(path).suffix == ".gz" else Path(path).read_text()
    for line in text.splitlines():
        row = json.loads(line)
        if row.get('redacted'):
            continue
        # Receipt time, not the exchange's earlier event time.
        now = max(previous, timestamp(row['arrival_ns']))
        previous = now
        messages = json.loads(row['payload'])
        for msg in messages if isinstance(messages, list) else [messages]:
            if msg.get('T') == 'vanta_status':
                events.append(Event(now, len(events), 'gap', {}))
            elif msg.get('T') == 'q' and msg.get('S') == ticker:
                bid, ask = Decimal(str(msg['bp'])), Decimal(str(msg['ap']))
                if 0 < bid <= ask:
                    events.append(Event(now, len(events), 'quote', {'bid': bid, 'ask': ask}))
    return events


POSITIVE = set('growth profit profits beats beat raises surge strong record upgrade gains positive'.split())
NEGATIVE = set('loss losses misses miss cuts decline downgrade weak falls negative warning'.split())


def lexicon(text):
    words = re.findall(r'[a-z]+', text.lower())
    positive = sum(w in POSITIVE for w in words)
    negative = sum(w in NEGATIVE for w in words)
    return (positive - negative) / max(1, positive + negative)


def news_events(news_path, score_path, model):
    documents = json.loads(Path(news_path).read_text())
    scores = {} if model == 'lexicon' or not score_path or not Path(score_path).exists() else {
        str(row['provider_id']): row for row in json.loads(Path(score_path).read_text())
        if row.get('model_id') == 'finbert' and row.get('status') == 'ok'
        and row.get('origin') == 'live' and row.get('available_at')
    }
    events, seen, headlines = [], set(), set()
    for doc in sorted(documents, key=lambda d: timestamp(d['received_at'])):
        key = str(doc['id'])
        headline_key = ' '.join(doc['headline'].lower().split())
        if key in seen or headline_key in headlines:
            continue
        seen.add(key)
        headlines.add(headline_key)
        received = timestamp(doc['received_at'])
        events.append(Event(received, len(events), 'news', {'id': key, 'headline': doc['headline']}))
        if model == 'lexicon':
            polarity = lexicon(doc['headline'] + ' ' + doc.get('summary', ''))
            available = received + SECOND  # declared comparable inference delay
        elif key in scores:
            row = scores[key]
            polarity = row['polarity']
            available = max(received, timestamp(row['available_at']))
        else:
            continue  # unavailable is not neutral
        if -1 <= polarity <= 1:
            events.append(Event(available, len(events), 'score', {
                'id': key, 'headline': doc['headline'], 'polarity': polarity
            }))
    return events


def load_session(directory, model='finbert'):
    directory = Path(directory)
    session = json.loads((directory / 'session.json').read_text())
    events = market_events(directory / session['market_file'], session['ticker'])
    if not events:
        raise ValueError('session has no market events')
    start, end = events[0].time, events[-1].time
    if session.get('news_file'):
        scores = directory / session['scores_file'] if session.get('scores_file') else None
        events += news_events(directory / session['news_file'], scores, model)
    # Evaluate only the market recording's time range; ties have explicit ordering.
    rank = {'gap': 0, 'quote': 1, 'news': 2, 'score': 3}
    events = sorted((e for e in events if start <= e.time <= end),
                    key=lambda e: (e.time, 0 if e.kind in ('gap', 'quote') else rank[e.kind], e.seq))
    return session, events
