# Backtest results

All runs: 50,000 steps, seed 7, burn-in 1,000, executed against the real C++
engine through the bindings. Reproduce with the exact commands shown. PnL is
in tick·lots; Sharpe uses the 1-step≈1-second labeling convention documented
in `BacktestConfig` — on synthetic data it compares runs of this simulator,
nothing more.

## Market maker on a random walk — earns the spread

```sh
lob-backtest --strategy mm --steps 50000 --seed 7 --plot-dir docs/img
```

| metric | value |
| --- | --- |
| final PnL | **+22,769** |
| Sharpe (labeled) | 52.7 |
| max drawdown | 4,818 |
| fills | 729 |
| mean / max \|position\| | 22.2 / 101 |

The crowd's market orders pay the quoted spread; inventory skew keeps the
position oscillating around zero instead of trending. This is the textbook
result: uninformed flow + symmetric quoting + inventory control = spread
capture.

![mm](img/backtest_mm.png)

## Mean reversion on a random walk — correctly loses

```sh
lob-backtest --strategy mr --steps 50000 --seed 7 --plot-dir docs/img
```

| metric | value |
| --- | --- |
| final PnL | **−146,154** |
| fills | 2,342 |
| loss per traded lot | ≈ 3.4 ticks |

A random walk is a martingale — there is no reversion premium to harvest, so
a strategy that takes with market orders just donates spread and impact to
the makers, ~3.4 ticks per lot, 2,342 times. The equity curve is a clean
diagonal bleed. This run is the control group.

![mr](img/backtest_mr.png)

## Mean reversion on an OU market — premise holds, costs still win

```sh
lob-backtest --strategy mr --steps 50000 --seed 7 --kappa 0.015 --sigma 5 --plot-dir docs/img
```

κ=0.015 puts the OU half-life (~46 steps) well inside the strategy's 128-step
z-window, so the signal now measures true deviation from the mean; σ=5 gives
a ~20-tick stationary band.

| metric | value |
| --- | --- |
| final PnL | **−112,830** |
| Sharpe (labeled) | −66.9 (vs −244 on the random walk) |
| fills | 3,599 |
| loss per traded lot | ≈ 3.1 ticks |

The edge is real — Sharpe improves 4× over the control — but it is thinner
than the round-trip cost. The strategy enters and exits with market orders
at z-thresholds it re-crosses constantly, so it pays ~3 ticks/lot against a
harvestable deviation of only a few ticks per round trip.

![mr_ou](img/backtest_mr_ou0.015.png)

## What this demonstrates

A backtest harness is only useful if it can tell you *why* a strategy loses.
This one attributes the loss precisely: taker costs (spread + walking the
book) versus harvestable signal, per lot. The fixes are equally concrete and
are listed in the README's next steps: passive (maker) entries, hysteresis
between entry/exit thresholds to cut turnover, and sizing by signal strength.
I'd rather ship the honest negative result with its diagnosis than a curve
tuned green.
