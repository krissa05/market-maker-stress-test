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

4. **On real trades at a one-cent tick, nothing survives.** Replayed against 82.4 million real Binance orders over
   189 days (June to December 2026), with every strategy's settings chosen afresh each week on the two weeks
   before, every strategy loses money before fees: in every month, at every quote delay from 0 to 100 ms, and on
   volatile days as on quiet ones. Quoting at the best price lost money in all 27 test weeks. The formula earns
   $1.36 per bitcoin on the spread when it trades, and the price then moves $11.61 against it within ten seconds.
   Widening no longer helps, because real orders that reach further from the mid move the price more. Stepping
   back from one-sided flow cuts the loss per hour only by trading less, and per bitcoin it loses more.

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
| Matching engine: price-time priority; limit, market, IOC, FOK and post-only orders; cancel and modify; self-trade prevention | `array_book.hpp`, `flat_index.hpp`, with a simpler `map_book.hpp` to compare against |
| Exchange pipeline: gateway, engine and client threads joined by lock-free queues, a write-ahead journal, latency histograms | `spsc_queue.hpp`, `protocol.hpp`, `engine.hpp`, `pipeline.hpp`, `histogram.hpp` |
| Replay on real trades: inferred book, fill rules, quote delays, hourly calibration | `replay.hpp` |
| Walking forward over many days: folds, daily volatility, the shared candidate settings | `replay_runs.hpp`, `apps/replay_long.cpp` |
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
| Before: `map` + `list` | 3.9 M | 205 ns | 985 ns | 2178 ns | 1.21 | 9.4 |
| After: price array + pool + flat hash index | 16.2 M | 40 ns | 419 ns | 654 ns | 0.00 | 3.6 |

That is 4.1 times the events per second. Medians of 15 runs on a laptop (Intel Core i5-10300H, 2.50 GHz, Ubuntu under
WSL2), pinned to one core, including about 9 ns to read the clock. Separate sets of runs vary by about 15%. All
workloads are in [results/bench_laptop.txt](results/bench_laptop.txt); an earlier run on a shared cloud machine
(13.0 M events/s, 685 ns p99) is in [results/bench_cloud_vm.txt](results/bench_cloud_vm.txt). Cache misses are
simulated by Cachegrind for the same i5-10300H.

A differential test runs 2.4 million random events through both books and through a slow, simple reference model,
and compares every trade after every event. The mix includes every order type, modifies, and three trading firms
whose orders must not trade with each other. It runs with the address and undefined-behaviour sanitizers.

### Order types

| Type | Rule |
|---|---|
| Good till cancelled | trades what it can, the rest waits in the book |
| Immediate or cancel | trades what it can, the rest is dropped |
| Fill or kill | trades in full at once, or is rejected and nothing happens |
| Post-only | rejected if it would trade on arrival |
| Modify | a smaller size at the same price keeps its place in the queue; anything else goes to the back |
| Self-trade prevention | an order that would trade with the same firm's resting order cancels the resting order instead |

### The pipeline

```
gateway thread --requests--> engine thread --reports-->      client thread
(stamps the time)            (journal, match) --best prices--> (measures latency)
```

The three threads share nothing but single-producer, single-consumer ring buffers: no locks, no allocation after
start-up, and the two indexes on separate cache lines so that the threads do not fight over one line. The engine
writes every request to a journal before handling it, and replaying the journal rebuilds the same book. Tests check
that running on threads changes nothing but timing (the client's fingerprint of every report equals the
single-threaded engine's), and CI runs them under the thread sanitizer as well.

Latency is measured from the moment the gateway sends a request to the moment the client reads the answer:

| Machine | Rate | p50 | p99 | p99.9 | Flat out |
|---|---|---|---|---|---|
| Linux, 4-CPU GitHub runner (Xeon 6975P-C) | 1,000,000 a second | 559-591 ns | 1.4-1.5 µs | 3.6-5.8 µs | 3.6-4.9 M a second |
| same, writing the journal | 1,000,000 a second | 559-623 ns | 2.0-2.1 µs | 5.0-9.5 µs | |
| Windows laptop under WSL2 (i5-10300H) | 1,000,000 a second | 295 ns | 24 µs to 8 ms | | 6-8 M a second |

Three runs each. The Linux runner is a shared virtual machine without isolated cores, so its tail is an upper
bound; it runs in CI on every push ([results/bench_github_linux.txt](results/bench_github_linux.txt)). On the laptop
the median is faster, but Windows pauses the virtual machine's cores while other programs run, so the tail swings
by a factor of a hundred between identical runs and says nothing about the code
([results/bench_laptop.txt](results/bench_laptop.txt)).

## Replay on real trades

The simulations leave open what happens in the real market, so `replay` runs the strategies against every real order
of the five days, at the real one-cent tick. The public files hold trades, not the book, so the book is inferred:
an order's first trade is at the best price just before it arrived. Quotes go live after a delay, and a quote fills
only when a real order traded at a worse price, which never counts a fill that could not have happened; a second,
optimistic rule also counts trades at the quote's own price. Each hour uses the formula calibrated on the hour before.
Settings are chosen on 14-15 December and tested on 16-18 December. Strict rule, 1 ms delay, dollars per bitcoin:

| Strategy | Bitcoin per hour | Spread earned | Move against within 10 s | Net | Rebate needed |
|---|---|---|---|---|---|
| Quote the best bid and ask | 5.15 | 1.32 | 7.23 | -6.04 | 1.35 bp |
| ... stepping back from one-sided flow | 0.33 | 0.03 | 6.21 | -6.05 | 1.35 bp |
| Formula | 5.58 | 1.52 | 8.11 | -7.58 | 1.70 bp |
| Symmetric | 4.31 | 2.15 | 8.56 | -10.46 | 2.34 bp |
| Widened by measured impact | 0.02 | 13.57 | 21.56 | -7.85 | 1.75 bp |

Every strategy loses money before fees. A quote at the best price fills under the strict rule only when an order
sweeps through it, and those orders move the price. The fifth row tests the usual defence: pull the quote on the side
being hit when buyers or sellers lead by more than a set amount over a recent window, or for a cooldown after an
order walks through several price levels (51 settings tried on the tuning days). It cuts the loss per hour from
$31.09 to $1.99, but only by trading 94% less. Per bitcoin it loses the same, because the fills it keeps are still
sweeps it could not see coming.

Every delay and both fill rules are in [results/replay_summary.txt](results/replay_summary.txt), and every hour in
[results/replay_hours.csv](results/replay_hours.csv).

### Six months, walking forward

Three test days are a small sample, so `replay_long` runs the same 164 candidate settings on every day from 1 June
to 21 December 2026 (204 days, 2.9 GB of trades). Each strategy's settings are chosen on two weeks and tested on
the week after, then chosen again: 27 rounds, 189 test days, each tested once and out of sample. Days are read one
at a time, so it runs in 3 GB of memory, in 18 minutes on 8 cores. Run on the December days alone, it reproduces
the table above to the cent. Strict rule, 1 ms delay, dollars per bitcoin:

| Strategy | Bitcoin per hour | Spread earned | Move against within 10 s | Net | Rebate needed | Net, quiet days | Net, busy days |
|---|---|---|---|---|---|---|---|
| Quote the best bid and ask | 2.40 | 1.63 | 10.19 | -8.97 | 1.41 bp | -9.68 | -8.29 |
| ... stepping back from one-sided flow | 0.93 | 1.25 | 10.83 | -10.16 | 1.41 bp | -9.82 | -9.70 |
| Formula | 3.19 | 1.36 | 11.61 | -10.69 | 1.57 bp | -10.01 | -10.39 |
| Symmetric | 2.41 | 1.77 | 11.71 | -10.92 | 1.64 bp | -10.39 | -11.76 |
| Widened by measured impact | 0.15 | 6.76 | 16.30 | -11.20 | 1.56 bp | -10.22 | -14.41 |

Quiet and busy days are the thirds of test days with the lowest and highest volatility (8-31% and 44-206% a year,
from five-minute returns). Every strategy lost money in each of the seven months. Quoting at the best price and
the formula lost money in all 27 test weeks; the others made money in at most one. Even under the optimistic fill
rule that ignores the queue, the best strategy would need a rebate of 0.20 bp to break even. Month by month, by
volatility and every delay: [results/replay_long_summary.txt](results/replay_long_summary.txt); every test day:
[results/replay_long_days.csv](results/replay_long_days.csv); every weekly choice:
[results/replay_long_choices.csv](results/replay_long_choices.csv).

## Run it

Needs Linux or WSL with g++ 11 or newer, CMake, curl, and unzip or Python 3.

```sh
./scripts/run_all.sh          # everything: build, tests, data (about 115 MB), results, charts, paper
./scripts/run_all.sh 500      # a quicker, noisier version
LONG=1 ./scripts/run_all.sh   # also six months of trades (about 2.9 GB) and the walk-forward replay

cmake -S . -B build && cmake --build build -j4      # or step by step
ctest --test-dir build -j4 --output-on-failure
./build/bench                                       # the books on their own
./build/pipeline_bench 2000000 2 4 6                # the threaded pipeline, pinned to cores 2, 4 and 6
./build/replay --tune 2 data/BTCUSDT-aggTrades-2026-12-1[4-8].zip   # the five-day replay
./build/replay_long --tune 14 --test 7 $(ls data/BTCUSDT-aggTrades-2026-*.zip | sort)   # the six-month replay
```

The paper is rebuilt only if `pdflatex` and `rsvg-convert` are installed. Its numbers come from
`results/numbers.tex`, which the experiments write, so the text cannot drift away from the results.

## Limitations

- The simulated markets are models. Clustering and impact are estimated from real trades, but the price path and the
  other market makers are models, and every order moves the price by the same amount. The replay shows that real
  orders reaching further from the mid move it more.
- The replay infers the book from trades. A real market maker sees the book and can cancel before a sweep arrives,
  and the replay assumes that our small quotes changed nothing.
- Part of the link between order flow and price is traders reacting to the price, so the estimated impact is closer
  to an upper bound.
- The Hawkes model beats Poisson clearly on held-out data, but a Kolmogorov-Smirnov test still rejects it.
- The simulations have no fees and no delays, and are calibrated on ten quiet hours over five days. The replay adds
  delays and 189 days of every kind, and states fees as the rebate needed to break even.

## References

- Avellaneda and Stoikov (2008). High-frequency trading in a limit order book. *Quantitative Finance* 8(3).
- Bacry, Mastromatteo and Muzy (2015). Hawkes processes in finance. *Market Microstructure and Liquidity* 1(1).
- Glosten and Milgrom (1985). Bid, ask and transaction prices in a specialist market. *Journal of Financial Economics* 14(1).
- Ogata (1981). On Lewis' simulation method for point processes. *IEEE Transactions on Information Theory* 27(1).
- Data: [Binance public archive](https://data.binance.vision), BTCUSDT spot aggregate trades, 14 to 18 December 2026.
