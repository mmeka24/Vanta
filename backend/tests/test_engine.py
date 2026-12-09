import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import unittest
from decimal import Decimal as D
from feed import Event, SECOND, load_session
from engine import Replay

ROOT = Path(__file__).resolve().parents[2]


def quote(seconds, seq, bid='99', ask='101'):
    return Event(int(seconds * SECOND), seq, 'quote', {'bid': D(bid), 'ask': D(ask)})


def score(seconds, value):
    return Event(int(seconds * SECOND), 10, 'score', {'id': 'news', 'headline': 'News', 'polarity': value})


def outputs(engine):
    return engine.points, engine.decisions, engine.fills


class ReplayTests(unittest.TestCase):
    def setUp(self):
        self.events = [quote(0, 0), score(1, .9), quote(1.25, 1), quote(1.75, 2),
                       quote(3, 3, '109', '111')]

    def test_same_outputs_at_any_speed(self):
        one = Replay(self.events).advance_to(3 * SECOND)
        stepped = Replay(self.events)
        for i in range(13):
            stepped.advance_to(i * SECOND // 4)
        self.assertEqual(outputs(one), outputs(stepped.engine))

    def test_no_future_scores_or_early_fills(self):
        replay = Replay(self.events)
        self.assertEqual(replay.advance_to(0).decisions, [])
        self.assertEqual(replay.advance_to(int(1.25 * SECOND)).fills, [])
        filled = replay.advance_to(int(1.75 * SECOND))
        self.assertEqual(len(filled.fills), 1)
        self.assertEqual(filled.fills[0]['time'], int(1.75 * SECOND))
        self.assertEqual(filled.fills[0]['price'], 101)
        self.assertGreater(filled.strategy.shares, filled.hold.shares)

    def test_rewind_rebuilds(self):
        replay = Replay(self.events)
        result = outputs(replay.advance_to(3 * SECOND))
        self.assertEqual(replay.advance_to(0).decisions, [])
        self.assertEqual(result, outputs(replay.advance_to(3 * SECOND)))

    def test_gap_cancels_order(self):
        events = [quote(0, 0), score(1, .9), Event(SECOND+1, 1, 'gap', {}), quote(2, 2)]
        self.assertEqual(Replay(events).advance_to(2*SECOND).fills, [])

    def test_stale_quotes_block_orders(self):
        engine = Replay([quote(0, 0), score(11, .9), quote(12, 2)]).advance_to(12*SECOND)
        self.assertEqual(engine.decisions[0]['action'], 'skip')
        self.assertEqual(engine.fills, [])

    def test_demo_models_share_hold_baseline(self):
        results = []
        for model in ('finbert', 'lexicon'):
            _, events = load_session(ROOT/'data/demo', model)
            engine = Replay(events).advance_to(events[-1].time)
            self.assertTrue(engine.fills)
            results.append(engine.points[-1]['hold'])
        self.assertEqual(*results)


if __name__ == '__main__':
    unittest.main()
