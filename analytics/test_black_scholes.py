"""Tests for analytics.black_scholes.

Covers textbook prices, put-call parity, analytic Greeks against
finite differences, and the implied_vol(price(sigma)) == sigma round trip.
"""

import math

import pytest

from black_scholes import price, delta, gamma, vega, theta, implied_vol


# --- textbook prices ---------------------------------------------------------

def test_hull_textbook_call():
    # Hull, "Options, Futures, and Other Derivatives": S=42, K=40, T=0.5,
    # r=10%, sigma=20% -> call ~ 4.76
    assert price(42, 40, 0.5, 0.10, 0.20, "call") == pytest.approx(4.76, abs=0.005)


def test_hull_textbook_put():
    # Same inputs -> put ~ 0.81
    assert price(42, 40, 0.5, 0.10, 0.20, "put") == pytest.approx(0.81, abs=0.005)


def test_atm_one_year_call():
    # Widely tabulated value: S=K=100, T=1, r=5%, sigma=20% -> 10.4506
    assert price(100, 100, 1.0, 0.05, 0.20, "call") == pytest.approx(10.4506, abs=1e-4)


def test_expiry_returns_intrinsic_value():
    assert price(105, 100, 0.0, 0.05, 0.20, "call") == pytest.approx(5.0)
    assert price(105, 100, 0.0, 0.05, 0.20, "put") == pytest.approx(0.0)
    assert price(90, 100, 0.0, 0.05, 0.20, "put") == pytest.approx(10.0)


def test_zero_vol_call_is_discounted_forward_intrinsic():
    # With sigma=0 the call is worth max(S - K*exp(-rT), 0)
    expected = 105 - 100 * math.exp(-0.05 * 1.0)
    assert price(105, 100, 1.0, 0.05, 0.0, "call") == pytest.approx(expected)


def test_invalid_option_type_raises():
    with pytest.raises(ValueError):
        price(100, 100, 1.0, 0.05, 0.2, "straddle")


# --- put-call parity ---------------------------------------------------------

@pytest.mark.parametrize("S,K,T,r,sigma", [
    (100, 100, 1.0, 0.05, 0.20),
    (42, 40, 0.5, 0.10, 0.20),
    (80, 120, 2.0, 0.01, 0.45),
    (250, 200, 0.25, 0.03, 0.15),
])
def test_put_call_parity(S, K, T, r, sigma):
    c = price(S, K, T, r, sigma, "call")
    p = price(S, K, T, r, sigma, "put")
    assert c - p == pytest.approx(S - K * math.exp(-r * T), abs=1e-10)


# --- Greeks ------------------------------------------------------------------

CASES = [
    (100, 100, 1.0, 0.05, 0.20),
    (42, 40, 0.5, 0.10, 0.20),
    (80, 120, 2.0, 0.01, 0.45),
]


@pytest.mark.parametrize("S,K,T,r,sigma", CASES)
@pytest.mark.parametrize("opt", ["call", "put"])
def test_delta_matches_finite_difference(S, K, T, r, sigma, opt):
    h = 1e-4 * S
    fd = (price(S + h, K, T, r, sigma, opt) - price(S - h, K, T, r, sigma, opt)) / (2 * h)
    assert delta(S, K, T, r, sigma, opt) == pytest.approx(fd, abs=1e-6)


@pytest.mark.parametrize("S,K,T,r,sigma", CASES)
def test_gamma_matches_finite_difference(S, K, T, r, sigma):
    h = 1e-3 * S
    fd = (
        price(S + h, K, T, r, sigma, "call")
        - 2 * price(S, K, T, r, sigma, "call")
        + price(S - h, K, T, r, sigma, "call")
    ) / (h * h)
    assert gamma(S, K, T, r, sigma) == pytest.approx(fd, abs=1e-6)


@pytest.mark.parametrize("S,K,T,r,sigma", CASES)
def test_vega_matches_finite_difference(S, K, T, r, sigma):
    h = 1e-6
    fd = (price(S, K, T, r, sigma + h, "call") - price(S, K, T, r, sigma - h, "call")) / (2 * h)
    assert vega(S, K, T, r, sigma) == pytest.approx(fd, abs=1e-4)


@pytest.mark.parametrize("S,K,T,r,sigma", CASES)
@pytest.mark.parametrize("opt", ["call", "put"])
def test_theta_matches_finite_difference(S, K, T, r, sigma, opt):
    # theta is dV/dt (calendar time), i.e. -dV/dT
    h = 1e-6
    fd = -(price(S, K, T + h, r, sigma, opt) - price(S, K, T - h, r, sigma, opt)) / (2 * h)
    assert theta(S, K, T, r, sigma, opt) == pytest.approx(fd, abs=1e-4)


def test_atm_call_delta_known_value():
    # S=K=100, T=1, r=5%, sigma=20% -> d1 = 0.35, N(0.35) ~ 0.6368
    assert delta(100, 100, 1.0, 0.05, 0.20, "call") == pytest.approx(0.6368, abs=1e-4)


def test_put_delta_is_call_delta_minus_one():
    c = delta(100, 110, 0.5, 0.03, 0.25, "call")
    p = delta(100, 110, 0.5, 0.03, 0.25, "put")
    assert c - p == pytest.approx(1.0, abs=1e-12)


def test_gamma_and_vega_same_for_puts_and_calls():
    # gamma and vega don't depend on option type; the functions take no type arg,
    # so just sanity-check they're positive
    assert gamma(100, 100, 1.0, 0.05, 0.20) > 0
    assert vega(100, 100, 1.0, 0.05, 0.20) > 0


# --- implied vol -------------------------------------------------------------

@pytest.mark.parametrize("sigma", [0.05, 0.10, 0.20, 0.45, 0.80, 1.50])
@pytest.mark.parametrize("opt", ["call", "put"])
def test_implied_vol_round_trip(sigma, opt):
    S, K, T, r = 100, 105, 0.5, 0.03
    p = price(S, K, T, r, sigma, opt)
    assert implied_vol(p, S, K, T, r, opt) == pytest.approx(sigma, abs=1e-8)


def test_implied_vol_round_trip_deep_otm():
    # Deep OTM has tiny vega; Newton can struggle -> bisection fallback territory
    S, K, T, r, sigma = 100, 180, 0.1, 0.02, 0.30
    p = price(S, K, T, r, sigma, "call")
    assert implied_vol(p, S, K, T, r, "call") == pytest.approx(sigma, abs=1e-6)


def test_implied_vol_rejects_price_below_arbitrage_bound():
    # A call can never be worth less than S - K*exp(-rT)
    with pytest.raises(ValueError):
        implied_vol(1.0, 100, 50, 1.0, 0.05, "call")


def test_implied_vol_rejects_negative_price():
    with pytest.raises(ValueError):
        implied_vol(-1.0, 100, 100, 1.0, 0.05, "call")
