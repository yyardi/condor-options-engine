"""A stand-in for the C++ engine so the runner can be tested end to end.

  PUB  tcp://127.0.0.1:5555   HEARTBEAT, then one CHAIN.<underlying> per fixture line
  PULL tcp://127.0.0.1:5556   accepts SUBSCRIBE and CREATE_ORDER

Every CREATE_ORDER is answered with EXECUTION ACKED then EXECUTION FILLED at
the limit price, on the next publish cycle. No risk checks, no state machine.
That's the point: it exercises the wire format and the runner, not the engine.

Run it:  python -m strategy.fake_engine fixtures/SPY_2025.jsonl --delay 0.05
"""

import argparse
import json
import logging
import time

import zmq

from strategy.replay import read_jsonl

log = logging.getLogger("fake_engine")


class FakeEngine:

    def __init__(self, events, pub_addr="tcp://127.0.0.1:5555",
                 cmd_addr="tcp://127.0.0.1:5556", delay=0.0):
        self.events = events
        self.delay = delay
        self.ctx = zmq.Context.instance()
        self.pub = self.ctx.socket(zmq.PUB)
        self.pull = self.ctx.socket(zmq.PULL)
        self.pub.bind(pub_addr)
        self.pull.bind(cmd_addr)
        self.received = []   # every command that came in
        self._order_count = 0

    def publish(self, topic, payload):
        self.pub.send_multipart([topic.encode(), json.dumps(payload).encode()])

    def drain_commands(self, ts):
        """Read every pending command and answer CREATE_ORDERs with fills."""
        while self.pull.poll(0):
            topic, raw = self.pull.recv_multipart()
            topic = topic.decode()
            payload = json.loads(raw)
            self.received.append((topic, payload))
            if topic == "CREATE_ORDER":
                self._order_count += 1
                oid = f"E-{self._order_count}"
                base = {"v": 1, "ts": ts, "client_order_id": payload["client_order_id"],
                        "order_id": oid, "filled_qty": 0, "avg_price": None, "reason": None}
                exec_topic = f"EXECUTION.{payload['strategy_id']}"
                self.publish(exec_topic, {**base, "state": "ACKED"})
                self.publish(exec_topic, {**base, "state": "FILLED",
                                          "filled_qty": payload["qty"],
                                          "avg_price": payload["limit_price"]})
                log.info("filled %s at %s", payload["client_order_id"], payload["limit_price"])

    def run(self, warmup=0.5):
        # PUB/SUB drops messages sent before the subscriber connects, so
        # heartbeat for a moment first and let the runner attach.
        start = time.time()
        while time.time() - start < warmup:
            self.publish("HEARTBEAT", {"v": 1, "ts": 0, "mode": "BACKTEST"})
            time.sleep(0.05)

        for ev in self.events:
            self.drain_commands(ev["ts"])
            self.publish(f"CHAIN.{ev['underlying']}", ev)
            self.publish("HEARTBEAT", {"v": 1, "ts": ev["ts"], "mode": "BACKTEST"})
            if self.delay:
                time.sleep(self.delay)

        # give the strategy a moment to answer the last chain, then fill it
        time.sleep(0.2)
        self.drain_commands(self.events[-1]["ts"] if self.events else 0)
        log.info("replay done: %d chains, %d commands received", len(self.events), len(self.received))

    def close(self):
        self.pub.close()
        self.pull.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("fixture")
    parser.add_argument("--pub", default="tcp://127.0.0.1:5555")
    parser.add_argument("--cmd", default="tcp://127.0.0.1:5556")
    parser.add_argument("--delay", type=float, default=0.05)
    args = parser.parse_args()

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(message)s")
    engine = FakeEngine(read_jsonl(args.fixture), args.pub, args.cmd, args.delay)
    try:
        engine.run()
    finally:
        engine.close()


if __name__ == "__main__":
    main()
