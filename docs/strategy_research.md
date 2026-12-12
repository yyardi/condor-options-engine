# Strategy research: why the default is a skewed condor

`docs/backtest.md` showed the symmetric iron condor losing in 2024 and 2025 and traced most of the loss to the call side. This note picks up from there: it adds trading costs, tests the alternatives on a fixed grid, and checks them on years our option data does not cover.

All numbers are dollars per one contract of each leg. Reproduce them with the commands at the bottom.

## Setup

- **Data.** Real end-of-day SPY option quotes for 2024 and 2025 (`fixtures/`). SPY rose 24.5% and 17.1% in those years.
- **Costs.** Every fill is moved halfway from the mid price to the worst quoted price, and each leg pays $0.65 commission. The earlier backtest had no costs.
- **Grid.** Chosen before looking at any result: three structures (symmetric condor, condor with the call moved out, put spread only), five exit rules, two entry rules. Every cell is reported in the tables below or in the script output. Nothing was picked for being the best cell.

## What loses and why

The symmetric condor (16 delta on both sides) is negative in both years under every exit rule we tried. With the common settings (45 days out, take 50% of the credit, out at 21 days, stop at 2x credit) it loses $347 in 2024 and $702 in 2025 after costs.

Splitting the losing trades by which side the price ran toward:

| Year | Call side | Put side |
|---|---|---|
| 2024 | 5 trades, -$394 | 0 trades |
| 2025 | 3 trades, -$516 | 1 trade, -$203 |

The index drifts up, so a short call the same distance from the price as the short put is tested far more often. Moving the call further out fixes most of it. Same exits everywhere (50% target, out at 21 days, no stop), $10 wings, after costs:

| Structure | 2024 | 2025 |
|---|---|---|
| 16 delta put, 16 delta call | -$295 | -$218 |
| 16 delta put, 10 delta call | +$180 | -$7 |
| 16 delta put, 8 delta call | +$274 | +$320 |
| 16 delta put, 5 delta call (`skewed_condor`) | +$473 | +$284 |
| 16 delta put, no call (`put_spread`) | +$588 | +$311 |

![Result as the call moves out](img/call_side.png)

Two other things the grid showed:

- **The 2x stop loss costs money.** On the put spread it turns +$588 / +$311 into +$100 / -$111. It closes trades at a loss that would have recovered before the 21-day exit.
- **The IV rank filter did not help on real data.** Requiring IV rank of 0.3 or more left only 4 put spread trades in 2025 and they lost $144.

## Years we have no option data for

Two up years prove little about a strategy that sells downside insurance. `scripts/stress_test.py` builds weekly option chains for 2008 to 2026 from the SPY and VIX weekly closes: implied vol for each strike is the VIX times a skew curve fitted on our real quotes, and prices come from Black-Scholes. On the two years where both exist, the synthetic put spread result (+$273 / +$193 with $5 wings) is close to the real one (+$278 / +$191).

| | Symmetric (`standard`) | `skewed_condor` | `put_spread` |
|---|---|---|---|
| Total, 19 years | -$4,443 | -$1,110 | +$2,712 |
| Trades | 99 | 225 | 227 |
| Years positive | 5 of 19 | 10 of 19 | 14 of 19 |
| Worst year | -$1,055 | -$1,219 (2018) | -$977 (2018) |
| t-statistic per trade | -3.61 | -0.55 | +1.56 |
| Share of resampled 19-year totals above zero | 0% | 33% | 92% |

The put spread loses in 2008, 2011, 2018, 2022 and 2026 so far. Changing one setting at a time (short delta from 0.10 to 0.30, entry window, profit target from 40% to 75%, doubling the costs) leaves the 19-year total positive in every case except exiting at 28 days, which is about zero.

## What real index history says

Cboe publishes indexes that run these two trades mechanically on S&P 500 options, which is a check on our numbers that does not depend on our data or our model.

- **Put selling (PUT index).** 10.13% a year from mid-1986 to the end of 2015, with a standard deviation of 10.16%. Cboe's study says the option-selling indexes returned about what the S&P 500 did, with lower volatility. [Cboe, 2016](https://ir.cboe.com/news/news-details/2016/Study-Analyzes-Performance-of-CBOE-SP-500-SPX-Options-Selling-Indexes-02-23-2016/default.aspx)
- **Symmetric iron condor (CNDR index).** The lowest volatility of the six indexes in that study (7.23%). One third-party analysis of the index's daily closes puts it at 7.58% a year in the back-tested years to July 2015, and 1.02% a year since it went live in August 2015, against 2.19% for Treasury bills and 14.41% for the S&P 500 over the same span. [Trader Markus, 2026](https://tradermarkus.com/iron-condor/) We have not checked those figures against Cboe's own data.

Both agree with what we found: selling puts has paid over decades, and the symmetric condor has not paid since 2015. There is no published index for a call-skewed condor.

## On a $100,000 account

The numbers above are per contract. This section sizes each position so its worst-case loss is 4% of a $100,000 account (about 4 contracts, up to three positions, so roughly 12% of the account at risk). Open positions are valued at the mid price every day, so drawdown includes losses that were never closed out. After costs.

Real option prices:

| | 2024 return | 2024 max drawdown | 2025 return | 2025 max drawdown |
|---|---|---|---|---|
| SPY | +24.0% | -8.1% | +16.6% | -18.7% |
| Skewed condor | +1.9% | -1.1% | +1.1% | -0.9% |
| Put spread | +2.4% | -1.2% | +1.2% | -3.0% |

![Account value against SPY, 2024 and 2025](img/account_vs_spy_real.png)

Simulated option prices, 2008 to 2026, one continuous run:

| | Return per year | Max drawdown | Volatility | Worst year | Years up |
|---|---|---|---|---|---|
| SPY | +8.8% | -51.7% | 18.4% | -38.3% | 15 of 19 |
| Skewed condor | -0.2% | -11.7% | 1.9% | -4.9% | 10 of 19 |
| Put spread | +0.5% | -5.5% | 2.0% | -3.9% | 14 of 19 |

![Drawdown 2008 to 2026](img/drawdown_2008_2026.png)

At the most the engine's risk limits allow (5% per position), every figure scales by about a quarter: the put spread makes +2.9% and +1.5% on the real years, and its simulated worst drawdown is -6.7%.

How to read this:

- The account's worst drawdown is about a tenth of the index's. That is what a defined-risk strategy is for: the most a position can lose is fixed before the order is sent, and the engine enforces it.
- Most of that stability comes from how little of the account is at risk. Holding 10% of the account in SPY and the rest in cash gives about +0.9% a year with a -5% drawdown over the same 19 years, which is about what the put spread did.
- The returns do not count interest on the idle cash.

## What this does and does not show

- The symmetric condor loses on SPY. That holds on real data, on synthetic data, and across exit rules.
- The put side is where the edge is. Moving the call out improves the result, and removing it is best on every test except 2025, where the 8 delta call is $9 ahead.
- `skewed_condor` is the runner's default because the project is an iron condor engine and it is the four-leg version that is positive on both years of real data. Over 19 synthetic years it is slightly negative, and not distinguishable from zero.
- `put_spread` is the better strategy on every test here. Its long-run edge is still not statistically established (t = 1.56).
- Size of the edge: the put spread risks about $900 per position with up to three open. On real data it made $588 and $311 a year on that, in years when holding SPY made 24.5% and 17.1%. Over the 19 synthetic years it averages about $143 a year, with a worst year of -$977.

Limits of the synthetic test: the skew shape is assumed constant, the call-side fit is weak (R² 0.41 against 0.97 for puts), decisions are weekly, and each year starts flat.

## Reproduce

```bash
python3 scripts/backtest_report.py fixtures/SPY_2025.jsonl --preset skewed_condor --slippage 0.5 --commission 0.65
```

```bash
python3 scripts/backtest_report.py fixtures/SPY_2025.jsonl --preset put_spread --slippage 0.5 --commission 0.65
```

```bash
python3 scripts/stress_test.py
```

The account tables and the charts in `docs/img`:

```bash
python3 scripts/make_charts.py
```

The weekly SPY and VIX closes in `fixtures/SPY_VIX_weekly.csv` and the daily VIX closes in `fixtures/VIX_daily_2024_2025.csv` came from Interactive Brokers' price history.
