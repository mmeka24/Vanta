"""Two portfolios, one deterministic event loop, no IO or wall clock."""
from dataclasses import dataclass
from decimal import Decimal
from feed import SECOND

D = Decimal
START = D('100000')
FEE = D('0.005')  # per whole share
LATENCY = SECOND // 2
MAX_AGE = 10 * SECOND
EXPIRY = 60 * SECOND


@dataclass
class Portfolio:
    cash: Decimal = START
    shares: int = 0

    def equity(self, mid):
        return self.cash + self.shares * mid

    def fill(self, change, bid, ask):
        # Whole shares keep the simulator easy to explain. No margin or shorting.
        if change > 0:
            change = min(change, int(self.cash / (ask + FEE)))
            self.cash -= change * (ask + FEE)
        elif change < 0:
            change = max(change, -self.shares)
            self.cash += -change * (bid - FEE)
        self.shares += change
        assert self.cash >= 0 and self.shares >= 0
        return change


class Engine:
    def __init__(self):
        self.hold = Portfolio()
        self.strategy = Portfolio()
        self.quote = None
        self.pending = None
        self.initialized = False
        self.points = []
        self.decisions = []
        self.fills = []
        self.news = []

    def process(self, event):
        t, kind = event.time, event.kind
        if kind == 'gap':
            self.quote = None
            self.pending = None
        elif kind == 'news':
            self.news.append({'time': t, **event.data})
        elif kind == 'quote':
            bid, ask = event.data['bid'], event.data['ask']
            mid = (bid + ask) / 2
            self.quote = (t, bid, ask)
            if not self.initialized:
                qty = int(START / 2 / (ask + FEE))
                self.hold.fill(qty, bid, ask)
                self.strategy.fill(qty, bid, ask)
                self.initialized = True
            if self.pending:
                submitted, change = self.pending
                if t - submitted > EXPIRY:
                    self.pending = None
                elif t >= submitted + LATENCY:
                    actual = self.strategy.fill(change, bid, ask)
                    if actual:
                        self.fills.append({'time': t, 'shares': actual,
                                           'price': float(ask if actual > 0 else bid)})
                    self.pending = None
            self.points.append({'time': t, 'price': float(mid),
                                'hold': float(self.hold.equity(mid)),
                                'strategy': float(self.strategy.equity(mid))})
        elif kind == 'score':
            # The score event only exists at its availability timestamp.
            score = event.data['polarity']
            target = D('0.75') if score >= .25 else D('0.25') if score <= -.25 else D('0.50')
            decision = {'time': t, 'score': score, 'headline': event.data['headline'],
                        'target': float(target), 'action': 'skip'}
            if self.pending and t - self.pending[0] > EXPIRY:
                self.pending = None
            if self.quote and t - self.quote[0] <= MAX_AGE and not self.pending:
                _, bid, ask = self.quote
                mid = (bid + ask) / 2
                target_shares = int(target * self.strategy.equity(mid) / mid)
                change = target_shares - self.strategy.shares
                if change:
                    self.pending = (t, change)
                    decision['action'] = 'buy' if change > 0 else 'sell'
                else:
                    decision['action'] = 'hold'
            self.decisions.append(decision)


class Replay:
    """Cursor + virtual clock. Rewind by resetting the state and replaying."""
    def __init__(self, events):
        self.events = events
        self.index = 0
        self.now = events[0].time
        self.engine = Engine()

    def advance_to(self, target):
        if target < self.now:
            self.index = 0
            self.engine = Engine()
        self.now = target
        while self.index < len(self.events) and self.events[self.index].time <= target:
            self.engine.process(self.events[self.index])
            self.index += 1
        return self.engine

    def advance(self, elapsed_ns, speed=60):
        return self.advance_to(min(self.events[-1].time, self.now + int(elapsed_ns * speed)))
