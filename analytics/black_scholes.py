"""Black-Scholes pricing, Greeks, and implied volatility.

Pure standard library (math.erf), no external dependencies.

Conventions:
- S: spot price, K: strike, T: time to expiry in years,
  r: continuously compounded risk-free rate, sigma: annualized volatility
- option_type: "call" or "put"
- vega is per unit of sigma (divide by 100 for per vol point)
- theta is per year, dV/dt calendar time (divide by 365 for per day)
"""

import math

__all__ = ["price", "delta", "gamma", "vega", "theta", "implied_vol"]

_SQRT_2 = math.sqrt(2.0)
_SQRT_2PI = math.sqrt(2.0 * math.pi)


def _norm_cdf(x):
    return 0.5 * (1.0 + math.erf(x / _SQRT_2))


def _norm_pdf(x):
    return math.exp(-0.5 * x * x) / _SQRT_2PI


def _validate_type(option_type):
    if option_type not in ("call", "put"):
        raise ValueError(f"option_type must be 'call' or 'put', got {option_type!r}")


def _d1_d2(S, K, T, r, sigma):
    d1 = (math.log(S / K) + (r + 0.5 * sigma * sigma) * T) / (sigma * math.sqrt(T))
    d2 = d1 - sigma * math.sqrt(T)
    return d1, d2


def price(S, K, T, r, sigma, option_type="call"):
    """Black-Scholes price of a European option."""
    _validate_type(option_type)
    if T <= 0 or sigma <= 0:
        # Expired, or deterministic forward: discounted intrinsic on the forward
        fwd_intrinsic = S - K * math.exp(-r * T) if T > 0 else S - K
        if option_type == "call":
            return max(fwd_intrinsic, 0.0)
        return max(-fwd_intrinsic, 0.0)
    d1, d2 = _d1_d2(S, K, T, r, sigma)
    disc_K = K * math.exp(-r * T)
    if option_type == "call":
        return S * _norm_cdf(d1) - disc_K * _norm_cdf(d2)
    return disc_K * _norm_cdf(-d2) - S * _norm_cdf(-d1)


def delta(S, K, T, r, sigma, option_type="call"):
    """dV/dS."""
    _validate_type(option_type)
    d1, _ = _d1_d2(S, K, T, r, sigma)
    if option_type == "call":
        return _norm_cdf(d1)
    return _norm_cdf(d1) - 1.0


def gamma(S, K, T, r, sigma):
    """d2V/dS2 (same for calls and puts)."""
    d1, _ = _d1_d2(S, K, T, r, sigma)
    return _norm_pdf(d1) / (S * sigma * math.sqrt(T))


def vega(S, K, T, r, sigma):
    """dV/dsigma, per unit of sigma (same for calls and puts)."""
    d1, _ = _d1_d2(S, K, T, r, sigma)
    return S * _norm_pdf(d1) * math.sqrt(T)


def theta(S, K, T, r, sigma, option_type="call"):
    """dV/dt in calendar time, per year (negative for long options, typically)."""
    _validate_type(option_type)
    d1, d2 = _d1_d2(S, K, T, r, sigma)
    decay = -S * _norm_pdf(d1) * sigma / (2.0 * math.sqrt(T))
    disc_K = r * K * math.exp(-r * T)
    if option_type == "call":
        return decay - disc_K * _norm_cdf(d2)
    return decay + disc_K * _norm_cdf(-d2)


def implied_vol(target_price, S, K, T, r, option_type="call",
                tol=1e-10, max_iter=100):
    """Implied volatility via Newton's method with a bisection fallback.

    Raises ValueError if target_price violates no-arbitrage bounds.
    """
    _validate_type(option_type)
    if T <= 0:
        raise ValueError("cannot imply volatility for an expired option (T <= 0)")

    # No-arbitrage bounds: sigma -> 0 gives the lower bound, sigma -> inf the upper
    lower = price(S, K, T, r, 0.0, option_type)
    upper = S if option_type == "call" else K * math.exp(-r * T)
    if target_price < lower - 1e-12 or target_price > upper:
        raise ValueError(
            f"price {target_price} outside no-arbitrage bounds [{lower}, {upper}]"
        )

    # Newton's method from a standard initial guess
    sigma = max(math.sqrt(2.0 * abs(math.log(S / K) + r * T) / T), 0.1)
    for _ in range(max_iter):
        diff = price(S, K, T, r, sigma, option_type) - target_price
        if abs(diff) < tol:
            return sigma
        v = vega(S, K, T, r, sigma)
        if v < 1e-12:
            break  # vega too small for Newton; fall back to bisection
        step = diff / v
        if abs(step) > 1.0:
            break  # step too large; Newton is diverging
        sigma -= step
        if sigma <= 0:
            break

    # Bisection fallback on [lo, hi]; price is monotonic in sigma
    lo, hi = 1e-12, 1.0
    while price(S, K, T, r, hi, option_type) < target_price and hi < 1e4:
        hi *= 2.0
    for _ in range(200):
        mid = 0.5 * (lo + hi)
        if price(S, K, T, r, mid, option_type) < target_price:
            lo = mid
        else:
            hi = mid
        if hi - lo < 1e-14:
            break
    return 0.5 * (lo + hi)
