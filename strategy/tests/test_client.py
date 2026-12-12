import os

import pytest

from strategy.client import CondorStrategy
from strategy.replay import read_jsonl


HERE = os.path.dirname(__file__)
SAMPLE = os.path.join(HERE, "data", "spy_sample.jsonl")
YEAR_FIXTURE = os.path.join(HERE, "..", "..", "fixtures", "SPY_2025.jsonl")


def make_chain(ts=1, spot=600.0, dte=35, iv_rank=0.7, expiry="2025-12-19"):
    """A fake CHAIN with $1 strikes from 560 to 640 and deltas that fall off
    linearly from the money, so 16 delta lands on a known strike."""
    options = []
    for k in range(560, 641):
        dist = abs(k - spot)
        # 0.5 at the money, 0.16 at 17 points away, floor at 0.02
        d = max(0.02, 0.5 - 0.02 * dist)
        if k < spot:
            put_delta, call_delta = -d, 1 - d
        else:
            put_delta, call_delta = -(1 - d), d
        # extrinsic falls off with delta, plus intrinsic when in the money
        put_mid = max(0.05, d * 10) + max(0.0, k - spot)
        call_mid = max(0.05, d * 10) + max(0.0, spot - k)
        options.append({"strike": float(k), "right": "P", "bid": put_mid - 0.02, "ask": put_mid + 0.02,
                        "iv": 0.2, "delta": put_delta, "gamma": 0.01, "vega": 0.3, "theta": -0.1})
        options.append({"strike": float(k), "right": "C", "bid": call_mid - 0.02, "ask": call_mid + 0.02,
                        "iv": 0.2, "delta": call_delta, "gamma": 0.01, "vega": 0.3, "theta": -0.1})
    return {"v": 1, "ts": ts, "underlying": "SPY", "expiry": expiry, "spot": spot,
            "dte": dte, "iv_rank": iv_rank, "options": options}


def fill(order, ts=2):
    return {"v": 1, "ts": ts, "client_order_id": order["client_order_id"],
            "order_id": "E-1", "state": "FILLED", "filled_qty": 1,
            "avg_price": order["limit_price"], "reason": None}


# ---- entry -----------------------------------------------------------------

def test_no_entry_when_iv_rank_low():
    s = CondorStrategy()
    assert s.on_chain(make_chain(iv_rank=0.3)) == []


def test_no_entry_when_iv_rank_missing():
    s = CondorStrategy()
    assert s.on_chain(make_chain(iv_rank=None)) == []


def test_falling_rank_filter():
    s = CondorStrategy(enter_on_falling_rank=True)
    assert s.on_chain(make_chain(ts=1, iv_rank=0.6)) == []   # no previous day yet
    assert s.on_chain(make_chain(ts=2, iv_rank=0.8)) == []   # rising
    assert len(s.on_chain(make_chain(ts=3, iv_rank=0.7))) == 1  # fell from 0.8


def test_wing_width_is_configurable():
    s = CondorStrategy(wing_width=5.0)
    o = s.on_chain(make_chain(spot=600.0))[0]
    sp, lp, sc, lc = [l["instrument"]["strike"] for l in o["legs"]]
    assert sp - lp == 5.0 and lc - sc == 5.0


def test_no_entry_outside_dte_window():
    s = CondorStrategy()
    assert s.on_chain(make_chain(dte=10)) == []
    assert s.on_chain(make_chain(dte=60)) == []


def test_entry_builds_four_leg_credit_order():
    s = CondorStrategy()
    out = s.on_chain(make_chain())
    assert len(out) == 1
    o = out[0]
    assert o["strategy_id"] == "condor"
    assert o["client_order_id"] == "condor-001"
    assert o["type"] == "LIMIT" and o["tif"] == "DAY"
    assert o["price_type"] == "CREDIT"
    assert o["limit_price"] > 0
    assert len(o["legs"]) == 4
    sides = [l["side"] for l in o["legs"]]
    assert sides == ["SELL", "BUY", "SELL", "BUY"]
    for leg in o["legs"]:
        assert leg["instrument"]["underlying"] == "SPY"
        assert leg["instrument"]["expiry"] == "2025-12-19"
        assert leg["ratio"] == 1


def test_entry_strikes_are_16_delta_with_2_dollar_wings():
    s = CondorStrategy()
    o = s.on_chain(make_chain(spot=600.0))[0]
    sp, lp, sc, lc = [l["instrument"]["strike"] for l in o["legs"]]
    # 0.5 - 0.02 * 17 = 0.16, so short strikes are 17 points from spot
    assert sp == 583.0 and lp == 581.0
    assert sc == 617.0 and lc == 619.0


def test_entry_is_defined_risk():
    s = CondorStrategy()
    o = s.on_chain(make_chain())[0]
    legs = {(l["instrument"]["right"], l["side"]): l["instrument"]["strike"] for l in o["legs"]}
    assert legs[("P", "BUY")] < legs[("P", "SELL")]
    assert legs[("C", "BUY")] > legs[("C", "SELL")]


def test_no_second_order_while_pending():
    s = CondorStrategy()
    assert len(s.on_chain(make_chain())) == 1
    assert s.on_chain(make_chain(ts=2)) == []


def test_rejected_order_clears_pending():
    s = CondorStrategy()
    o = s.on_chain(make_chain())[0]
    s.on_execution({"client_order_id": o["client_order_id"], "state": "RISK_REJECTED",
                    "reason": "MAX_LOSS", "ts": 2})
    assert not s.pending and s.position is None
    assert len(s.on_chain(make_chain(ts=3))) == 1


def test_fill_opens_position():
    s = CondorStrategy()
    o = s.on_chain(make_chain())[0]
    s.on_execution(fill(o))
    assert not s.pending
    assert s.position["credit"] == o["limit_price"]
    assert s.position["short_put"] == 583.0
    assert s.on_chain(make_chain(ts=3)) == []  # already in, no new entry


# ---- exit ------------------------------------------------------------------

def opened_strategy():
    s = CondorStrategy()
    o = s.on_chain(make_chain())[0]
    s.on_execution(fill(o))
    return s


def test_no_exit_when_price_in_between():
    s = opened_strategy()
    assert s.on_chain(make_chain(ts=3)) == []  # same prices, cost == credit


def test_profit_target_exit():
    s = opened_strategy()
    credit = s.position["credit"]
    # shrink every option price so closing costs 40% of credit
    ch = make_chain(ts=3)
    for o in ch["options"]:
        o["bid"] *= 0.4
        o["ask"] *= 0.4
    out = s.on_chain(ch)
    assert len(out) == 1
    o = out[0]
    assert o["price_type"] == "DEBIT"
    assert o["limit_price"] == pytest.approx(0.4 * credit, abs=0.02)
    assert [l["side"] for l in o["legs"]] == ["BUY", "SELL", "BUY", "SELL"]
    s.on_execution(fill(o, ts=4))
    assert s.position is None
    assert len(s.closed) == 1
    assert s.closed[0]["reason"] == "profit_target"
    assert s.closed[0]["pnl"] > 0


def test_stop_loss_exit():
    s = opened_strategy()
    ch = make_chain(ts=3)
    for o in ch["options"]:
        o["bid"] *= 2.5
        o["ask"] *= 2.5
    out = s.on_chain(ch)
    assert len(out) == 1
    s.on_execution(fill(out[0], ts=4))
    assert s.closed[0]["reason"] == "stop_loss"
    assert s.closed[0]["pnl"] < 0


def test_expiry_exit_closes_at_any_price():
    s = opened_strategy()
    ch = make_chain(ts=3, dte=1)  # same prices as entry, would normally hold
    out = s.on_chain(ch)
    assert len(out) == 1
    assert out[0]["price_type"] == "DEBIT"
    s.on_execution(fill(out[0], ts=4))
    assert s.position is None
    assert s.closed[0]["reason"] == "expiry"


def test_missing_otm_legs_count_as_zero():
    s = opened_strategy()
    ch = make_chain(ts=3, spot=550.0)  # big drop: calls at 617/619 are now far OTM
    ch["options"] = [o for o in ch["options"] if not (o["right"] == "C" and o["strike"] >= 617)]
    cost = s.cost_to_close(ch)
    assert cost is not None
    # puts are deep in the money so the stop fires
    out = s.on_chain(ch)
    assert len(out) == 1
    s.on_execution(fill(out[0], ts=4))
    assert s.closed[0]["reason"] == "stop_loss"


def test_missing_itm_leg_cannot_be_priced():
    s = opened_strategy()
    ch = make_chain(ts=3, spot=560.0)
    ch["options"] = [o for o in ch["options"] if not (o["right"] == "P" and o["strike"] == 583.0)]
    assert s.cost_to_close(ch) is None
    assert s.on_chain(ch) == []


def test_delta_breach_exit():
    s = opened_strategy()
    ch = make_chain(ts=3, spot=590.0)  # drifted 10 toward the put side
    # short put 583 now 7 points from spot: delta = 0.5 - 0.14 = 0.36 > 0.30
    for o in ch["options"]:  # keep cost between the profit target and the stop
        o["bid"] *= 1.2
        o["ask"] *= 1.2
    out = s.on_chain(ch)
    assert len(out) == 1
    s.on_execution(fill(out[0], ts=4))
    assert s.closed[0]["reason"] == "delta_breach"


def test_time_exit():
    s = CondorStrategy(time_exit_dte=21)
    o = s.on_chain(make_chain(dte=35))[0]
    s.on_execution(fill(o))
    assert s.on_chain(make_chain(ts=3, dte=22)) == []
    out = s.on_chain(make_chain(ts=4, dte=21))
    assert len(out) == 1
    s.on_execution(fill(out[0], ts=5))
    assert s.closed[0]["reason"] == "time_exit"


def test_multiple_positions_one_per_expiry():
    s = CondorStrategy(max_positions=3)
    o1 = s.on_chain(make_chain(ts=1, expiry="2025-12-19"))[0]
    s.on_execution(fill(o1))
    assert s.on_chain(make_chain(ts=2, expiry="2025-12-19")) == []  # already in this expiry
    o2 = s.on_chain(make_chain(ts=2, expiry="2026-01-16"))[0]
    s.on_execution(fill(o2))
    assert len(s.positions) == 2
    # close only the December one
    ch = make_chain(ts=3, expiry="2025-12-19")
    for o in ch["options"]:
        o["bid"] *= 0.4
        o["ask"] *= 0.4
    out = s.on_chain(ch)
    assert len(out) == 1
    s.on_execution(fill(out[0], ts=4))
    assert list(s.positions) == ["2026-01-16"]
    assert s.closed[0]["expiry"] == "2025-12-19"


def test_max_positions_respected():
    s = CondorStrategy(max_positions=1)
    o1 = s.on_chain(make_chain(ts=1, expiry="2025-12-19"))[0]
    s.on_execution(fill(o1))
    assert s.on_chain(make_chain(ts=2, expiry="2026-01-16")) == []


def test_put_only_is_two_legs():
    s = CondorStrategy(put_only=True)
    o = s.on_chain(make_chain(spot=600.0))[0]
    assert len(o["legs"]) == 2
    assert [l["instrument"]["right"] for l in o["legs"]] == ["P", "P"]
    assert [l["side"] for l in o["legs"]] == ["SELL", "BUY"]
    assert o["price_type"] == "CREDIT"
    s.on_execution(fill(o))
    assert s.position["short_call"] is None
    # rally: nothing to lose on the call side, put spread decays -> profit target
    ch = make_chain(ts=3, spot=640.0)
    out = s.on_chain(ch)
    assert len(out) == 1 and len(out[0]["legs"]) == 2
    s.on_execution(fill(out[0], ts=4))
    assert s.closed[0]["reason"] == "profit_target"


def test_call_delta_can_differ_from_put_delta():
    s = CondorStrategy(call_delta=0.06)
    o = s.on_chain(make_chain(spot=600.0))[0]
    sp, lp, sc, lc = [l["instrument"]["strike"] for l in o["legs"]]
    assert sp == 583.0          # put still at 16 delta
    assert sc == 622.0          # 0.5 - 0.02 * 22 = 0.06 -> 22 points out
    assert lc == 624.0


def test_exit_ignores_other_expiry():
    s = opened_strategy()
    ch = make_chain(ts=3, expiry="2026-01-16")
    for o in ch["options"]:
        o["bid"] *= 0.4
        o["ask"] *= 0.4
    assert s.on_chain(ch) == []


# ---- against real data -----------------------------------------------------

def test_sample_fixture_too_thin_to_trade():
    # one-week sample: iv_rank is null and strikes are $5 apart, so no entry
    s = CondorStrategy()
    for ev in read_jsonl(SAMPLE):
        assert s.on_chain(ev) == []


@pytest.mark.skipif(not os.path.exists(YEAR_FIXTURE), reason="fixtures/SPY_2025.jsonl not built yet")
def test_year_replay_trades_and_stays_defined_risk():
    s = CondorStrategy()
    n_orders = 0
    for ev in read_jsonl(YEAR_FIXTURE):
        for order in s.on_chain(ev):
            n_orders += 1
            assert len(order["legs"]) == 4
            s.on_execution(fill(order, ts=ev["ts"]))  # pretend every order fills at limit
    assert n_orders >= 2, "expected at least one open and one close over a year"
    assert len(s.closed) >= 1
    assert s.position is None, "every position should be closed by end of year"
    for t in s.closed:
        assert t["reason"] in ("profit_target", "stop_loss", "delta_breach", "time_exit", "expiry")


def test_standard_preset_builds_and_differs_from_spec():
    from strategy.client import PRESETS
    spec = CondorStrategy(**PRESETS["spec"])
    std = CondorStrategy(**PRESETS["standard"])
    assert (spec.wing_width, spec.time_exit_dte, spec.max_short_delta) == (2.0, None, 0.30)
    assert (std.wing_width, std.time_exit_dte, std.min_dte, std.max_dte) == (5.0, 21, 38, 52)
    assert std.max_short_delta == 1.0  # delta exit off: no |delta| reaches it before the stop


def test_missing_iv_rank_blocks_entry_unless_allowed():
    chain = make_chain(iv_rank=None)
    assert CondorStrategy().on_chain(chain) == []
    orders = CondorStrategy(require_iv_rank=False).on_chain(chain)
    assert len(orders) == 1 and orders[0]["price_type"] == "CREDIT"
    # a rank that is present still has to clear the threshold
    assert CondorStrategy(require_iv_rank=False).on_chain(make_chain(iv_rank=0.1)) == []


def test_put_spread_preset_sends_two_put_legs_without_iv_rank():
    from strategy.client import PRESETS
    s = CondorStrategy(**PRESETS["put_spread"])
    orders = s.on_chain(make_chain(dte=45, iv_rank=None))
    assert len(orders) == 1
    legs = orders[0]["legs"]
    assert [l["instrument"]["right"] for l in legs] == ["P", "P"]
    assert [l["side"] for l in legs] == ["SELL", "BUY"]
    assert legs[0]["instrument"]["strike"] - legs[1]["instrument"]["strike"] == 10.0
    assert s.stop_loss is None and s.time_exit_dte == 21


def test_skewed_condor_preset_puts_the_call_further_out_than_the_put():
    from strategy.client import PRESETS
    s = CondorStrategy(**PRESETS["skewed_condor"])
    chain = make_chain(dte=45, iv_rank=None)
    orders = s.on_chain(chain)
    assert len(orders) == 1
    legs = orders[0]["legs"]
    assert [l["instrument"]["right"] for l in legs] == ["P", "P", "C", "C"]
    short_put, short_call = legs[0]["instrument"]["strike"], legs[2]["instrument"]["strike"]
    assert short_call - chain["spot"] > chain["spot"] - short_put


def test_risk_per_trade_sizes_the_order_and_the_close_and_pnl_follow_it():
    from strategy.client import PRESETS
    s = CondorStrategy(**PRESETS["put_spread"], risk_per_trade=4000.0)
    open_order = s.on_chain(make_chain(dte=45, iv_rank=None))[0]
    worst_loss = (10.0 - open_order["limit_price"]) * 100
    assert open_order["qty"] == int(4000 // worst_loss) > 1
    assert open_order["qty"] * worst_loss <= 4000

    s.on_execution({"client_order_id": open_order["client_order_id"], "state": "FILLED",
                    "filled_qty": open_order["qty"], "avg_price": open_order["limit_price"], "ts": 1})
    close_order = s.on_chain(make_chain(dte=20, iv_rank=None))[0]
    assert close_order["qty"] == open_order["qty"]
    s.on_execution({"client_order_id": close_order["client_order_id"], "state": "FILLED",
                    "filled_qty": close_order["qty"], "avg_price": close_order["limit_price"], "ts": 2})
    per_contract = (open_order["limit_price"] - close_order["limit_price"]) * 100
    assert abs(s.closed[0]["pnl"] - per_contract * open_order["qty"]) < 1e-6


def test_risk_per_trade_never_goes_below_one_contract():
    from strategy.client import PRESETS
    s = CondorStrategy(**PRESETS["put_spread"], risk_per_trade=50.0)
    assert s.on_chain(make_chain(dte=45, iv_rank=None))[0]["qty"] == 1
