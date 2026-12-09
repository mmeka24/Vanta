import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import tempfile
import unittest
from download_history import download
from feed import load_session, timestamp
from main import run

class HistoryTests(unittest.TestCase):
    def test_historical_import_and_replay(self):
        start, end = '2026-12-09T14:30:00Z', '2026-12-09T15:00:00Z'
        def get(path, params):
            if path.endswith('/quotes'):
                self.assertEqual(params['feed'], 'iex')
                yield {'quotes': [{'t': start, 'bp': 100, 'ap': 101}, {'t': '2026-12-09T14:30:01Z', 'bp': 0, 'ap': 0}]}
                yield {'quotes': [{'t': '2026-12-09T14:30:04Z', 'bp': 100, 'ap': 101}, {'t': '2026-12-09T14:30:07Z', 'bp': 101, 'ap': 102}, {'t': end, 'bp': 105, 'ap': 106}]}
            else:
                yield {'news': [{'id': 1, 'headline': 'Profit growth', 'created_at': start, 'updated_at': '2026-12-09T14:30:04Z'}, {'id': 2, 'headline': 'Warning', 'created_at': start, 'updated_at': '2026-12-09T15:30:00Z'}]}
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(download(tmp, 'AAPL', start, end, get=get), (4, 1))
            session, events = load_session(tmp, 'lexicon')
            self.assertTrue(session['historical'])
            self.assertEqual([e.time for e in events if e.kind == 'score'], [timestamp('2026-12-09T14:30:05Z')])
            _, result = run(tmp, 'lexicon')
            self.assertEqual(len(result['fills']), 1)
            self.assertEqual(result['fills'][0]['time'], timestamp('2026-12-09T14:30:07Z'))
