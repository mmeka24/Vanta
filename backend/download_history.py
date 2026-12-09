"""Download real Alpaca IEX quotes and news for an after-hours research replay.
Historical timestamps are proxies, not measured receipt/inference times.
"""
import argparse
import json
import os
from datetime import datetime, timezone, timedelta
from pathlib import Path
from urllib.parse import urlencode, quote
from urllib.request import Request, build_opener
from capture_news import NoRedirect
from feed import timestamp

HOST = 'https://data.alpaca.markets'


def fetch(path, params):
    headers = {'APCA-API-KEY-ID': os.environ['APCA_API_KEY_ID'],
               'APCA-API-SECRET-KEY': os.environ['APCA_API_SECRET_KEY']}
    opener = build_opener(NoRedirect())
    while True:
        with opener.open(Request(HOST + path + '?' + urlencode(params), headers=headers), timeout=30) as response:
            body = json.load(response)
        yield body
        if not body.get('next_page_token'):
            return
        params = {**params, 'page_token': body['next_page_token']}


def download(directory, ticker, start, end, get=fetch):
    directory = Path(directory)
    if directory.exists() and any(directory.iterdir()):
        raise ValueError('Use an empty session directory to avoid mixing recordings.')
    directory.mkdir(parents=True, exist_ok=True)
    if timestamp(start) >= timestamp(end):
        raise ValueError('start must precede end')
    quotes_path = directory/'market.ndjson.tmp'
    count = 0
    with quotes_path.open('w') as f:
        for page in get('/v2/stocks/'+quote(ticker, safe='')+'/quotes',
                        {'start': start, 'end': end, 'feed': 'iex', 'limit': 10000, 'sort': 'asc'}):
            for q in page.get('quotes') or []:
                if not 0 < q['bp'] <= q['ap']:
                    continue
                count += 1
                msg = {**q, 'T': 'q', 'S': ticker}
                f.write(json.dumps({'seq': count, 'source': 'historical_iex', 'arrival_ns': timestamp(q['t']),
                                    'payload': json.dumps([msg])})+'\n')
    if not count:
        raise ValueError('No valid quotes in interval; choose regular market hours.')
    news = {}
    for page in get('/v1beta1/news', {'symbols': ticker, 'start': start, 'end': end,
                                      'sort': 'asc', 'limit': 50, 'include_content': 'false'}):
        for a in page.get('news') or []:
            # The available text may be revised; never assume it existed before its last update.
            received = max([v for v in (a.get('created_at'), a.get('updated_at')) if v], key=timestamp)
            if timestamp(start) <= timestamp(received) <= timestamp(end):
                news[str(a['id'])] = {'id': a['id'], 'headline': a.get('headline') or '',
                                      'summary': a.get('summary') or '', 'received_at': received}
    quotes_path.rename(directory/'market.ndjson')
    (directory/'news.json').write_text(json.dumps(list(news.values()), indent=2))
    (directory/'session.json').write_text(json.dumps({'ticker': ticker, 'session_date': start[:10],
        'market_file': 'market.ndjson', 'news_file': 'news.json', 'synthetic': False,
        'historical': True, 'note': 'Historical IEX quotes and news; exchange and publication/update times are availability proxies.'}, indent=2))
    return count, len(news)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--ticker', default='AAPL')
    parser.add_argument('--start', required=True, help='ISO time with timezone')
    parser.add_argument('--end', required=True, help='ISO time with timezone')
    args = parser.parse_args()
    q, n = download(args.directory, args.ticker, args.start, args.end)
    print(f'Downloaded {q} real quotes and {n} news stories. Run backend/main.py --session {args.directory} --model lexicon')
