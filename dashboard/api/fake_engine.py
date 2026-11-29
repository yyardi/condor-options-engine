"""A stand-in for the C++ engine's ZeroMQ edge, so the dashboard can be tried
end to end before the engine publishes for real (interface.md section 3).

  PUB  tcp://127.0.0.1:5555   EXECUTION.condor and POSITION.condor
  PULL tcp://127.0.0.1:5556   KILL (other commands are logged and ignored)

It plays one short session, using the CREATE_ORDER example from interface.md:
  E-42  condor-001  open the Nov 6 condor for a 0.40 credit      -> FILLED
  E-43  condor-002  second entry, rejected by risk (MAX_EXPOSURE) -> RISK_REJECTED
  E-44  condor-003  buy the Nov 6 condor back for 0.15            -> FILLED, +$25 realized
  E-45  condor-004  open a Dec 18 condor for a 0.52 credit        -> FILLED
  E-46  condor-005  a resting order                               -> ACKED, left open
with a POSITION snapshot after every fill, like the engine (Engine::handle(FillEvent)).

Then it keeps answering commands. KILL does what the engine's handler does
(kill_switch_ = true; cancel_all_working()): every open order goes to
CANCEL_REQUESTED and then CANCELLED.

Run from dashboard/api, with subscriber.py already running:
    python fake_engine.py           # play the session, then answer commands until Ctrl-C
    python fake_engine.py --once    # play the session and exit
"""

import argparse
import json
import logging
import os
import time

import zmq

STRATEGY = "condor"
OPEN_STATES = {"NEW", "SENT", "ACKED", "PARTIAL", "CANCEL_REQUESTED"}

log = logging.getLogger("fake_engine")


def leg(expiry: str, right: str, strike: float, qty: int, avg_price: float) -> dict:
    return {
        "instrument": {"underlying": "SPY", "expiry": expiry, "right": right, "strike": strike},
        "qty": qty,
        "avg_price": avg_price,
    }


NOV_CONDOR = [
    leg("2026-11-06", "P", 628.0, 1, 0.80),
    leg("2026-11-06", "P", 630.0, -1, 1.10),
    leg("2026-11-06", "C", 670.0, -1, 0.65),
    leg("2026-11-06", "C", 672.0, 1, 0.55),
]
DEC_CONDOR = [
    leg("2026-12-18", "P", 625.0, 1, 1.05),
    leg("2026-12-18", "P", 627.0, -1, 1.30),
    leg("2026-12-18", "C", 675.0, -1, 1.00),
    leg("2026-12-18", "C", 677.0, 1, 0.73),
]


class FakeEngine:
    def __init__(self, pub_addr: str, cmd_addr: str, ctx: zmq.Context | None = None):
        self.ctx = ctx or zmq.Context.instance()
        self.pub = self.ctx.socket(zmq.PUB)
        self.pull = self.ctx.socket(zmq.PULL)
        self.pub.bind(pub_addr)
        self.pull.bind(cmd_addr)
        self.orders: dict[str, dict] = {}  # order_id -> latest EXECUTION payload
        self.realized = 0.0
        self.positions: list[dict] = []
        self.kill_switch = False

    # ---- publishing ----------------------------------------------------------

    def publish(self, topic: str, payload: dict) -> None:
        self.pub.send_multipart([topic.encode(), json.dumps(payload).encode()])
        log.info("-> %s %s", topic, payload.get("state", f"{len(payload.get('positions', []))} legs"))

    def execution(self, order_id: str, client_order_id: str, state: str,
                  filled_qty: int = 0, avg_price: float | None = None, reason: str | None = None) -> None:
        msg = {"v": 1, "ts": time.time_ns(), "client_order_id": client_order_id, "order_id": order_id,
               "state": state, "filled_qty": filled_qty, "avg_price": avg_price, "reason": reason}
        self.orders[order_id] = msg
        self.publish(f"EXECUTION.{STRATEGY}", msg)

    def position(self) -> None:
        self.publish(f"POSITION.{STRATEGY}", {"v": 1, "ts": time.time_ns(), "positions": self.positions,
                                              "realized_pnl": self.realized})

    def walk(self, order_id: str, client_order_id: str, fill_price: float | None) -> None:
        """NEW -> SENT -> ACKED, then FILLED at fill_price (None leaves it working)."""
        for state in ("NEW", "SENT", "ACKED"):
            self.execution(order_id, client_order_id, state)
        if fill_price is not None:
            self.execution(order_id, client_order_id, "FILLED", filled_qty=1, avg_price=fill_price)

    def play_session(self, pause: float = 0.05) -> None:
        self.walk("E-42", "condor-001", 0.40)
        self.positions = list(NOV_CONDOR)
        self.position()
        time.sleep(pause)

        self.execution("E-43", "condor-002", "RISK_REJECTED", reason="MAX_EXPOSURE")
        time.sleep(pause)

        self.walk("E-44", "condor-003", 0.15)  # buy back for 0.15: (0.40 - 0.15) * 100 = $25
        self.positions = []
        self.realized = 25.0
        self.position()
        time.sleep(pause)

        self.walk("E-45", "condor-004", 0.52)
        self.positions = list(DEC_CONDOR)
        self.position()
        time.sleep(pause)

        self.walk("E-46", "condor-005", None)

    # ---- commands ------------------------------------------------------------

    def handle_command(self, topic: str, payload: dict) -> None:
        if topic != "KILL":
            log.info("<- %s ignored (this fake only implements KILL)", topic)
            return
        log.info("<- KILL from %s: %s", payload.get("strategy_id"), payload.get("reason"))
        self.kill_switch = True
        for order_id, msg in list(self.orders.items()):
            if msg["state"] in OPEN_STATES:
                self.execution(order_id, msg["client_order_id"], "CANCEL_REQUESTED",
                               msg["filled_qty"], msg["avg_price"])
                self.execution(order_id, msg["client_order_id"], "CANCELLED",
                               msg["filled_qty"], msg["avg_price"])

    def serve(self, until: float | None = None) -> None:
        """Answer commands until `until` (time.monotonic()), or forever."""
        while until is None or time.monotonic() < until:
            if self.pull.poll(200):
                topic, raw = self.pull.recv_multipart()
                try:
                    self.handle_command(topic.decode(), json.loads(raw))
                except (ValueError, KeyError) as e:
                    log.warning("bad command %r: %s", topic, e)

    def close(self) -> None:
        self.pub.close(linger=1000)
        self.pull.close(linger=0)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--pub", default=os.environ.get("ENGINE_PUB_ADDR", "tcp://127.0.0.1:5555"))
    parser.add_argument("--cmd", default=os.environ.get("ENGINE_CMD_ADDR", "tcp://127.0.0.1:5556"))
    parser.add_argument("--once", action="store_true", help="play the session and exit")
    args = parser.parse_args()

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(message)s")
    engine = FakeEngine(args.pub, args.cmd)
    try:
        time.sleep(1)  # give subscribers time to connect (PUB drops messages sent before that)
        engine.play_session()
        if not args.once:
            log.info("session played; answering commands on %s (Ctrl-C to stop)", args.cmd)
            engine.serve()
    except KeyboardInterrupt:
        pass
    finally:
        engine.close()


if __name__ == "__main__":
    main()
