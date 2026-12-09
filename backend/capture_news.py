"""Optional live news recorder. Run beside vanta_recorder; Ctrl-C to stop."""
import argparse
from datetime import datetime, timezone, timedelta
import json
import os
from pathlib import Path
import time
from urllib.parse import urlencode
from urllib.request import Request, urlopen, build_opener, HTTPRedirectHandler
from urllib.error import URLError


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None  # credentials must never follow a redirect


def utc_now():
    return datetime.now(timezone.utc).isoformat()


def save(path, rows):
    temp = path.with_suffix('.tmp')
    temp.write_text(json.dumps(rows, indent=2))
    temp.replace(path)


def capture(directory, ticker, finbert):
    directory.mkdir(parents=True, exist_ok=True)
    news_path, score_path = directory/'news.json', directory/'scores.json'
    manifest = directory/'session.json'
    if not manifest.exists():
        manifest.write_text(json.dumps({'ticker': ticker, 'session_date': utc_now()[:10], 'market_file': 'market.ndjson', 'news_file': 'news.json', 'scores_file': 'scores.json', 'synthetic': False}, indent=2))
    news = json.loads(news_path.read_text()) if news_path.exists() else []
    scores = json.loads(score_path.read_text()) if score_path.exists() else []
    if not news_path.exists():
        save(news_path, news)
    if not score_path.exists():
        save(score_path, scores)
    seen = {str(d['id']) for d in news}
    scorer = None
    if finbert:
        from transformers import pipeline
        scorer = pipeline('text-classification', model='ProsusAI/finbert',
                          revision='0bc2ac10dda6929bcb1f77ccc43c7ec5c424f031', top_k=None)
    headers = {'APCA-API-KEY-ID': os.environ['APCA_API_KEY_ID'],
               'APCA-API-SECRET-KEY': os.environ['APCA_API_SECRET_KEY']}
    opener = build_opener(NoRedirect())
    while True:
        params = {'symbols': ticker, 'start': (datetime.now(timezone.utc)-timedelta(minutes=10)).isoformat(),
                  'sort': 'asc', 'limit': 50, 'include_content': 'false'}
        try:
            for _ in range(5):
                request = Request('https://data.alpaca.markets/v1beta1/news?'+urlencode(params), headers=headers)
                with opener.open(request, timeout=10) as response:
                    batch = json.load(response)
                received = utc_now()
                for article in batch['news']:
                    key = str(article['id'])
                    if key in seen or ticker not in article.get('symbols', []):
                        continue
                    seen.add(key)
                    doc = {k: article.get(k) or '' for k in ('id','headline','summary')}
                    doc['received_at'] = received
                    news.append(doc)
                    save(news_path, news)
                    if scorer:
                        labels = scorer(doc['headline']+' '+doc['summary'], truncation=True)[0]
                        p = {v['label'].lower(): v['score'] for v in labels}
                        scores.append({'provider_id': key, 'model_id': 'finbert', 'origin': 'live',
                                       'status': 'ok', 'polarity': p['positive']-p['negative'],
                                       'available_at': utc_now()})
                        save(score_path, scores)
                    print(f'Recorded {key}', flush=True)
                if not batch.get('next_page_token'):
                    break
                params['page_token'] = batch['next_page_token']
        except (URLError, TimeoutError, OSError, ValueError, KeyError):
            print('News poll failed; retrying in 30 seconds.', flush=True)
        time.sleep(30)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--ticker', default='AAPL')
    parser.add_argument('--finbert', action='store_true', help='requires optional torch/transformers and model weights')
    args = parser.parse_args()
    try:
        capture(args.directory, args.ticker, args.finbert)
    except KeyboardInterrupt:
        pass
