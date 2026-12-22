# Does the textbook market maker survive?

**Krissa Gandhi**

The Avellaneda-Stoikov formula tells a market maker which prices to quote, assuming that orders arrive
independently and never move the price. Which of these assumptions does it depend on most, and when does it
start to lose money?

![Mean profit against tightness of the market](results/charts/headline_spread.svg)

## Findings

1. **Price impact is the assumption that matters.** In a tight market, order flow fitted to Binance trades removes
   60% of the formula's profit. Price impact alone costs 52%, clustered orders alone 9%.
2. **There is a tightness at which the formula fails.** It breaks even when its half-spread is 0.76 of the typical
   price move per order [95% interval 0.75 to 0.76], and loses money below that.
3. **Charging for the measured impact recovers almost a quarter of the loss.** The improved strategy measures how
   far the price moves after each order and widens its quotes by that amount. Risk-adjusted profit rises 36% on
   unseen seeds, by 1.73 [1.69, 1.76]. On the exchange the advantage shrinks as price steps get coarser.

The formula's inventory rule also defends well against informed traders: it breaks even when 57% of orders are
informed, against 16% for quotes that ignore inventory. The full story is in [paper/paper.pdf](paper/paper.pdf).

![The order book in action](results/book.gif)

## How it works

```
Binance trades --> fitted order flow --> simulated sessions --> strategies --> results and charts
 (trades.hpp)        (hawkes.hpp)           (world.hpp)       (strategy.hpp)
                                                                    |
                                   formula's own world (simulate.hpp) or matching engine (exchange.hpp)
```

| Part | Files in `src/` |
|---|---|
| Matching engine: price-time priority, limit, market and cancel | `array_book.hpp`, `flat_index.hpp`, with a simpler `map_book.hpp` to compare against |
| Order flow: two-sided Hawkes process, simulated and fitted | `hawkes.hpp`, `optimize.hpp`, `trades.hpp` |
| Market: price path, price impact, informed traders | `world.hpp`, `random.hpp` |
| Strategies: symmetric, formula, improved | `strategy.hpp` |
| Running and scoring | `simulate.hpp`, `exchange.hpp`, `stats.hpp` |
| Output: charts and animation, no libraries needed | `chart.hpp`, `gif.hpp`, `csv.hpp` |

Every strategy meets exactly the same orders and prices, so differences between them are not luck. Strategies are
tuned on one set of random seeds and reported on another.

## The matching engine

An array indexed by price and a memory pool replace the usual sorted map of linked lists. With 100,000 live orders:

| | Events/s | p50 | p99 | p99.9 | Allocations per event | L1 misses per event |
|---|---|---|---|---|---|---|
| Before: `map` + `list` | 3.9 M | 237 ns | 1290 ns | 2810 ns | 1.21 | 9.4 |
| After: price array + pool + flat hash index | 13.0 M | 56 ns | 685 ns | 1252 ns | 0.00 | 3.6 |

Medians of 5 runs on a shared cloud machine (Intel Xeon, 2.30 GHz), including about 20 ns to read the clock. All
workloads are in [results/bench_cloud_vm.txt](results/bench_cloud_vm.txt). Cache misses are simulated by Cachegrind
for an i5-10300H.

A differential test runs 2.4 million random events through the engine and through a slow, simple reference model, and
compares every trade. It runs with the address and undefined-behaviour sanitizers.

## Run it

Needs Linux or WSL with g++ 11 or newer, CMake, curl and unzip.

```sh
./scripts/run_all.sh          # everything: build, tests, data (about 115 MB), results, charts, paper
./scripts/run_all.sh 500      # a quicker, noisier version

cmake -S . -B build && cmake --build build -j4      # or step by step
ctest --test-dir build -j4 --output-on-failure
./build/bench
```

The paper is rebuilt only if `pdflatex` and `rsvg-convert` are installed. Its numbers come from
`results/numbers.tex`, which the experiments write, so the text cannot drift away from the results.

## Limitations

- The markets are simulated. Clustering and impact are estimated from real trades, but the price path and the other
  market makers are models. The profits are not forecasts.
- Real Bitcoin trading is far tighter than anything tested here: the price typically moved about $2.19 per order,
  while the smallest price step is one cent.
- Part of the link between order flow and price is traders reacting to the price, so the estimated impact is closer
  to an upper bound.
- The Hawkes model beats Poisson clearly on held-out data, but a Kolmogorov-Smirnov test still rejects it.
- There are no fees and no delays, and the data are ten quiet hours over five days.

## References

- Avellaneda and Stoikov (2008). High-frequency trading in a limit order book. *Quantitative Finance* 8(3).
- Bacry, Mastromatteo and Muzy (2015). Hawkes processes in finance. *Market Microstructure and Liquidity* 1(1).
- Glosten and Milgrom (1985). Bid, ask and transaction prices in a specialist market. *Journal of Financial Economics* 14(1).
- Ogata (1981). On Lewis' simulation method for point processes. *IEEE Transactions on Information Theory* 27(1).
- Data: [Binance public archive](https://data.binance.vision), BTCUSDT spot aggregate trades, 14 to 18 December 2026.
