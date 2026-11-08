import json
import os

import pytest

from strategy.loader import load_chain
from strategy.replay import spot_from_parity, build_events, write_jsonl


SAMPLE = os.path.join(os.path.dirname(__file__), "data", "spy_sample.csv")


@pytest.fixture
def chain():
    return load_chain(SAMPLE)


@pytest.fixture
def events(chain):
    return build_events(chain)


def test_spot_is_reasonable(chain):
    grp = chain[(chain["quote_date"] == "2025-10-13") & (chain["expiry"] == "2025-10-17")]
    spot = spot_from_parity(grp)
    # SPY closed around 660 on 2025-10-13
    assert 650 < spot < 675


def test_one_event_per_date_and_expiry(events):
    keys = {(e["ts"], e["expiry"]) for e in events}
    assert len(events) == 4
    assert len(keys) == 4


def test_event_shape_matches_interface(events):
    ev = events[0]
    for k in ["v", "ts", "underlying", "expiry", "spot", "iv_rank", "options"]:
        assert k in ev
    assert ev["v"] == 1
    assert ev["underlying"] == "SPY"
    opt = ev["options"][0]
    for k in ["strike", "right", "bid", "ask", "iv", "delta", "gamma", "vega", "theta"]:
        assert k in opt
    assert opt["right"] in ("C", "P")


def test_greeks_make_sense(events):
    ev = [e for e in events if e["expiry"] == "2025-11-21"][0]
    for o in ev["options"]:
        if o["iv"] is None:
            continue
        assert 0.05 < o["iv"] < 1.0
        if o["right"] == "C":
            assert 0 <= o["delta"] <= 1
        else:
            assert -1 <= o["delta"] <= 0
        assert o["gamma"] >= 0
        assert o["vega"] >= 0
        assert o["theta"] <= 0
        # Units: per vol point and per calendar day are small numbers for SPY.
        # Per-unit-sigma vega (~80) or per-year theta (~-80) would fail these.
        assert o["vega"] < 10
        assert o["theta"] > -5


def test_most_contracts_get_iv(events):
    total = sum(len(e["options"]) for e in events)
    with_iv = sum(1 for e in events for o in e["options"] if o["iv"] is not None)
    assert with_iv / total > 0.8


def test_write_jsonl_roundtrip(events, tmp_path):
    out = tmp_path / "replay.jsonl"
    write_jsonl(events, out)
    lines = out.read_text().strip().split("\n")
    assert len(lines) == len(events)
    assert json.loads(lines[0])["underlying"] == "SPY"
