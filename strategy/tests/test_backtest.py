"""The backtest helpers in scripts/: cost handling and the synthetic pricer."""
import math
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "scripts"))

import backtest_report
import stress_test
from strategy.client import PRESETS
from strategy.replay import read_jsonl

FIXTURE = os.path.join(os.path.dirname(__file__), "..", "..", "fixtures", "SPY_2025.jsonl")


def test_costs_only_ever_reduce_pnl():
    events = read_jsonl(FIXTURE)
    free = backtest_report.run(events, **PRESETS["put_spread"]).closed
    paid = backtest_report.run(events, 0.0, 0.65, **PRESETS["put_spread"]).closed
    assert len(free) == len(paid) > 0
    for a, b in zip(free, paid):
        # two legs in, two legs out, $0.65 each
        assert math.isclose(a["pnl"] - b["pnl"], 4 * 0.65, abs_tol=1e-9)


def test_gate_blocks_entries():
    events = read_jsonl(FIXTURE)
    assert backtest_report.run(events, gate=lambda chain: False, **PRESETS["put_spread"]).closed == []


def test_black_scholes_put_call_parity():
    spot, strike, years, vol = 600.0, 570.0, 45 / 365, 0.2
    call, call_delta = stress_test.black_scholes(spot, strike, years, vol, "C")
    put, put_delta = stress_test.black_scholes(spot, strike, years, vol, "P")
    assert math.isclose(call - put, spot - strike * math.exp(-stress_test.RATE * years), abs_tol=1e-9)
    assert math.isclose(call_delta - put_delta, 1.0, abs_tol=1e-12)


def test_third_friday():
    assert stress_test.third_friday(2025, 3).isoformat() == "2025-03-21"
    assert stress_test.third_friday(2024, 11).isoformat() == "2024-11-15"
