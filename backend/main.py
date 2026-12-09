"""Run both models on the same market recording and write a self-contained report."""
import argparse
from bisect import bisect_right
from statistics import correlation, StatisticsError
import json
from pathlib import Path
from feed import load_session
from engine import Replay, START

ROOT = Path(__file__).resolve().parents[1]


def run(directory, model):
    session, events = load_session(directory, model)
    replay = Replay(events)
    engine = replay.advance_to(events[-1].time)
    if not engine.points:
        raise ValueError('no quotes in session')
    last = engine.points[-1]
    return session, {'model': model, 'points': engine.points, 'news': engine.news,
                     'decisions': engine.decisions, 'fills': engine.fills,
                     'return': 100 * (last['strategy'] / float(START) - 1),
                     'hold_return': 100 * (last['hold'] / float(START) - 1)}


def compare_signals(directory):
    """Same headlines, same prices, and a common entry time after both scores exist."""
    _, finbert = load_session(directory, 'finbert')
    _, keyword = load_session(directory, 'lexicon')
    quotes = [e for e in finbert if e.kind == 'quote']
    times = [e.time for e in quotes]
    models = [{e.data['id']: e for e in events if e.kind == 'score'}
              for events in (finbert, keyword)]
    samples = []
    from feed import SECOND
    for key in sorted(models[0].keys() & models[1].keys()):
        a, b = (m[key] for m in models)
        start = max(a.time, b.time)
        end = start + 300 * SECOND
        i, j = bisect_right(times, start) - 1, bisect_right(times, end) - 1
        if i < 0 or end > times[-1] or start - times[i] > 10*SECOND or end - times[j] > 10*SECOND:
            continue
        mid = lambda k: (quotes[k].data['bid'] + quotes[k].data['ask']) / 2
        samples.append((a.data['polarity'], b.data['polarity'], float(mid(j)/mid(i)-1)))
    def corr(index):
        try:
            return correlation([s[index] for s in samples], [s[2] for s in samples])
        except (StatisticsError, ValueError, TypeError):
            return None
    return {'n': len(samples), 'finbert': corr(0), 'lexicon': corr(1)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--session', type=Path, default=ROOT / 'data/demo')
    parser.add_argument('--output', type=Path, default=ROOT / 'report.html')
    parser.add_argument('--model', choices=['both', 'lexicon', 'finbert'], default='both')
    args = parser.parse_args()
    models = ['finbert', 'lexicon'] if args.model == 'both' else [args.model]
    results = []
    for model in models:
        session, result = run(args.session, model)
        results.append(result)
        print(f"{model}: {result['return']:+.3f}% vs hold {result['hold_return']:+.3f}% | {len(result['fills'])} adjustments")
    data = json.dumps({'session': session, 'runs': results, 'study': compare_signals(args.session)}).replace('<', '\\u003c')
    template = (ROOT / 'backend/report.html').read_text()
    args.output.write_text(template.replace('/*__DATA__*/', data))
    print(f'Report: {args.output.resolve()}')


if __name__ == '__main__':
    main()
