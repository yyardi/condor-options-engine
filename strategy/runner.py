"""ZeroMQ runner: connects CondorStrategy to the engine (interface.md section 3).

  SUB  tcp://127.0.0.1:5555   topics CHAIN.<underlying>, EXECUTION.<strategy_id>, HEARTBEAT
  PUSH tcp://127.0.0.1:5556   SUBSCRIBE once at start, then CREATE_ORDER as the strategy decides

Each message is two frames: topic string, JSON payload.

Run it:  python -m strategy.runner            (from the repo root)
Stop it: Ctrl-C, or send SIGTERM. The runner finishes the message it is on,
then closes its sockets.

ZeroMQ reconnects on its own if the engine goes away and comes back; we just
log when heartbeats stop arriving so a dead engine is visible.
"""

import argparse
import json
import logging
import signal
import time

import zmq

from strategy.client import PRESETS, CondorStrategy

log = logging.getLogger("runner")


class StrategyRunner:

    def __init__(self, strategy, pub_addr="tcp://127.0.0.1:5555",
                 cmd_addr="tcp://127.0.0.1:5556", heartbeat_timeout=5.0):
        self.strategy = strategy
        self.pub_addr = pub_addr
        self.cmd_addr = cmd_addr
        self.heartbeat_timeout = heartbeat_timeout

        self.ctx = zmq.Context.instance()
        self.sub = self.ctx.socket(zmq.SUB)
        self.push = self.ctx.socket(zmq.PUSH)
        self.running = False
        self.last_heartbeat = None
        self.engine_alive = False
        self.sent = []  # every command we pushed, for tests and debugging

    # ---- lifecycle -----------------------------------------------------------

    def connect(self):
        self.sub.connect(self.pub_addr)
        for topic in (f"CHAIN.{self.strategy.underlying}",
                      f"EXECUTION.{self.strategy.strategy_id}",
                      "HEARTBEAT"):
            self.sub.setsockopt_string(zmq.SUBSCRIBE, topic)
        self.push.setsockopt(zmq.LINGER, 1000)
        self.push.connect(self.cmd_addr)
        log.info("connected: sub %s, push %s", self.pub_addr, self.cmd_addr)

        self.send("SUBSCRIBE", {
            "v": 1, "ts": 0,
            "strategy_id": self.strategy.strategy_id,
            "underlying": self.strategy.underlying,
            "data": ["CHAIN"],
        })

    def close(self):
        self.sub.close()
        self.push.close()
        log.info("sockets closed")

    def stop(self, *_):
        self.running = False

    # ---- messaging -----------------------------------------------------------

    def send(self, topic, payload):
        self.push.send_multipart([topic.encode(), json.dumps(payload).encode()])
        self.sent.append((topic, payload))
        log.info("-> %s %s", topic, payload.get("client_order_id", ""))

    def handle(self, topic, payload):
        """Route one incoming message. Returns the commands it produced."""
        if topic == "HEARTBEAT":
            self.last_heartbeat = time.time()
            if not self.engine_alive:
                log.info("engine alive (mode=%s)", payload.get("mode"))
            self.engine_alive = True
            return []
        if topic.startswith("CHAIN."):
            orders = self.strategy.on_chain(payload)
            for o in orders:
                self.send("CREATE_ORDER", o)
            return orders
        if topic.startswith("EXECUTION."):
            self.strategy.on_execution(payload)
            log.info("<- %s %s %s", topic, payload.get("client_order_id"), payload.get("state"))
            return []
        log.warning("unknown topic %s", topic)
        return []

    def poll_once(self, timeout_ms=500):
        """Wait up to timeout_ms for one message and handle it. Returns True if one arrived."""
        if self.sub.poll(timeout_ms) == 0:
            self._check_heartbeat()
            return False
        topic, raw = self.sub.recv_multipart()
        try:
            payload = json.loads(raw)
        except json.JSONDecodeError:
            log.error("bad JSON on %s, dropping", topic)
            return True
        self.handle(topic.decode(), payload)
        return True

    def _check_heartbeat(self):
        if self.last_heartbeat is None:
            return
        if self.engine_alive and time.time() - self.last_heartbeat > self.heartbeat_timeout:
            log.warning("no heartbeat for %.0fs, engine may be down", self.heartbeat_timeout)
            self.engine_alive = False

    def run(self):
        self.running = True
        signal.signal(signal.SIGINT, self.stop)
        signal.signal(signal.SIGTERM, self.stop)
        self.connect()
        try:
            while self.running:
                self.poll_once()
        finally:
            self.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pub", default="tcp://127.0.0.1:5555")
    parser.add_argument("--cmd", default="tcp://127.0.0.1:5556")
    parser.add_argument("--underlying", default="SPY")
    parser.add_argument("--preset", choices=sorted(PRESETS), default="skewed_condor")
    parser.add_argument("--min-iv-rank", type=float, default=None,
                        help="override the preset's IV rank threshold")
    parser.add_argument("--no-iv-rank", action="store_true",
                        help="enter even when the chain has no IV rank (live data has none)")
    parser.add_argument("--equity", type=float, default=100000.0,
                        help="account size; give the engine the same number")
    parser.add_argument("--risk-pct", type=float, default=4.0,
                        help="percent of the account one position may lose at worst; "
                             "0 trades one contract. The engine rejects orders above 5")
    args = parser.parse_args()

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(message)s")
    params = dict(PRESETS[args.preset])
    if args.min_iv_rank is not None:
        params["min_iv_rank"] = args.min_iv_rank
    if args.no_iv_rank:
        params["require_iv_rank"] = False
    if args.risk_pct > 0:
        params["risk_per_trade"] = args.equity * args.risk_pct / 100
    strategy = CondorStrategy(underlying=args.underlying, **params)
    log.info("preset %s: %s", args.preset, params or "constructor defaults")
    StrategyRunner(strategy, args.pub, args.cmd).run()


if __name__ == "__main__":
    main()
