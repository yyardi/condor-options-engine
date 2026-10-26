import os

import pandas as pd
import pytest

from strategy.loader import load_chain, chain_on


SAMPLE = os.path.join(os.path.dirname(__file__), "data", "spy_sample.csv")


@pytest.fixture
def chain():
    return load_chain(SAMPLE)


def test_columns(chain):
    for col in ["underlying", "quote_date", "expiry", "strike", "right", "bid", "ask", "mid", "spread", "dte"]:
        assert col in chain.columns
    assert "symbol" not in chain.columns
    assert "created" not in chain.columns


def test_dates_are_parsed(chain):
    assert pd.api.types.is_datetime64_any_dtype(chain["quote_date"])
    assert pd.api.types.is_datetime64_any_dtype(chain["expiry"])
    assert set(chain["quote_date"].dt.strftime("%Y-%m-%d")) == {"2025-10-13", "2025-10-14"}


def test_right_is_c_or_p(chain):
    # matches docs/interface.md
    assert set(chain["right"]) == {"C", "P"}


def test_strikes_in_dollars(chain):
    assert chain["strike"].min() == 640.0
    assert chain["strike"].max() == 690.0


def test_dte(chain):
    row = chain[(chain["quote_date"] == "2025-10-13") & (chain["expiry"] == "2025-10-17")].iloc[0]
    assert row["dte"] == 4
    row = chain[(chain["quote_date"] == "2025-10-14") & (chain["expiry"] == "2025-11-21")].iloc[0]
    assert row["dte"] == 38


def test_bad_rows_are_dropped(chain):
    # sample has 90 rows, 2 of them have bid == 0
    assert len(chain) == 88
    assert (chain["bid"] > 0).all()
    assert (chain["bid"] <= chain["ask"]).all()


def test_mid_and_spread(chain):
    row = chain[(chain["quote_date"] == "2025-10-13") & (chain["expiry"] == "2025-10-17") & (chain["strike"] == 640.0) & (chain["right"] == "P")].iloc[0]
    assert row["bid"] == pytest.approx(0.60)
    assert row["ask"] == pytest.approx(0.61)
    assert row["mid"] == pytest.approx(0.605)
    assert row["spread"] == pytest.approx(0.01)


def test_chain_on(chain):
    one_day = chain_on(chain, "2025-10-14")
    assert (one_day["quote_date"] == pd.Timestamp("2025-10-14")).all()
    one_exp = chain_on(chain, "2025-10-14", "2025-11-21")
    assert len(one_exp) == 22   # 11 strikes x call/put
    assert (one_exp["expiry"] == pd.Timestamp("2025-11-21")).all()
