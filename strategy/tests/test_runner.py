"""End-to-end over real ZeroMQ sockets: FakeEngine publishes CHAINs, the
runner drives CondorStrategy, orders go back and get filled. Uses a chain
that forces an entry so the test doesn't depend on the fixture's iv_rank."""

import threading
import time

import zmq

from strategy.client import CondorStrategy
from strategy.fake_engine import FakeEngine
from strategy.runner import StrategyRunner
from strategy.tests.test_client import make_chain


PUB = "tcp://127.0.0.1:15555"
CMD = "tcp://127.0.0.1:15556"


def run_runner_until(runner, done, max_seconds=5):
    runner.connect()
    start = time.time()
    while not done.is_set() and time.time() - start < max_seconds:
        runner.poll_once(100)
    # drain anything the engine sent after it signalled done
    while runner.poll_once(100):
        pass
    runner.close()


def test_runner_round_trip_over_zmq():
    # three chains: entry, hold, profit-target exit
    chains = [make_chain(ts=1), make_chain(ts=2)]
    exit_chain = make_chain(ts=3)
    for o in exit_chain["options"]:
        o["bid"] *= 0.4
        o["ask"] *= 0.4
    chains.append(exit_chain)

    engine = FakeEngine(chains, PUB, CMD, delay=0.2)
    strategy = CondorStrategy()
    runner = StrategyRunner(strategy, PUB, CMD)
    done = threading.Event()

    def engine_thread():
        try:
            engine.run(warmup=0.5)
        finally:
            done.set()

    t = threading.Thread(target=engine_thread, daemon=True)
    t.start()
    run_runner_until(runner, done)
    t.join(timeout=2)
    engine.close()

    topics = [tp for tp, _ in engine.received]
    assert topics[0] == "SUBSCRIBE"
    assert topics.count("CREATE_ORDER") == 2
    open_order, close_order = [p for tp, p in engine.received if tp == "CREATE_ORDER"]
    assert open_order["price_type"] == "CREDIT"
    assert close_order["price_type"] == "DEBIT"
    assert strategy.position is None
    assert len(strategy.closed) == 1
    assert strategy.closed[0]["reason"] == "profit_target"
    assert runner.engine_alive


def test_runner_handles_bad_json_and_unknown_topic():
    ctx = zmq.Context.instance()
    pub = ctx.socket(zmq.PUB)
    pull = ctx.socket(zmq.PULL)
    pub.bind("tcp://127.0.0.1:15557")
    pull.bind("tcp://127.0.0.1:15558")
    runner = StrategyRunner(CondorStrategy(), "tcp://127.0.0.1:15557", "tcp://127.0.0.1:15558")
    runner.connect()
    time.sleep(0.3)
    pub.send_multipart([b"CHAIN.SPY", b"{not json"])
    pub.send_multipart([b"HEARTBEAT", b'{"v":1,"ts":0,"mode":"BACKTEST"}'])
    got = 0
    for _ in range(10):
        if runner.poll_once(100):
            got += 1
    assert got == 2
    assert runner.engine_alive
    assert runner.strategy.position is None
    runner.close()
    pub.close()
    pull.close()
