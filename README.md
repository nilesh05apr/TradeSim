# TradeSim

TradeSim is a C++ simulation of a stock exchange. It supports order types, including market and limit orders, and employs a multithreaded approach for efficient order processing.

## Features
- **Order Types**: Supports MARKET_BUY, MARKET_SELL, LIMIT_BUY, LIMIT_SELL, and CANCEL.
- **Comprehensive Logging**: Detailed logs for each step of order processing.
- **Order Matching**: price-time priority matching on arrival, per-symbol price-level book.

## Prerequisites
- **CMake**: Ensure CMake is installed on your system.
- **Boost Library**: Install Boost libraries for UUID generation.
- **C++17 Compiler**: Ensure you have a C++17 compatible compiler (e.g., GCC, Clang).

## Installation

### Ubuntu
```sh
sudo apt-get update
sudo apt-get install cmake libboost-all-dev build-essential
```

### MacOS
```sh
brew install cmake boost
```

### WINDOWS
- Install CMake and Boost, ensure they are added to your system PATH.

## Build and Run
### Clone the Repository
```sh
git clone https://github.com/nilesh05apr/TradeSim.git
cd TradeSim
```

### Create Build Directory and Run CMake
```sh
mkdir build
cd build
cmake ..
make
```

### Run the Simulation
```sh
./TradeSim
```

## Design
Each symbol has one `OrderBook` (`OrderBook/OrderBook.{h,cpp}`):
- **Price levels**: bids and asks are `std::map<Ticks, Level>` (bids with `std::greater`), keyed by
  integer ticks (1 tick = 0.01, `Order::price` is converted with `llround`). `begin()` is always the best price.
- **FIFO per level**: a `Level` is an intrusive doubly linked list over a pooled node array (no per-order heap
  allocation once warm) plus its aggregate quantity. Emptied levels are erased immediately.
- **O(1) cancel**: an `unordered_map<uuid, slot>` index finds the order; the node holds a pointer to its level,
  so unlinking needs no price lookup. A cancelled order is really gone and can never fill.
- **Match on arrival**: `addOrder` walks the best opposite levels in price-time priority while the order crosses
  (trade price = resting order's price) and records a `Trade` per fill, including partial fills. A limit remainder
  rests; a **market order's unfilled remainder is dropped** (market orders never rest). `OrderType::CANCEL` orders
  cancel the resting order with the same id.
- The old `MatchOrder` re-sort-and-scan module and the broken priority-queue comparator were removed, and
  `processOrders` (which returned as soon as its queue drained) is gone: matching is synchronous, so
  `startProcessing`/`stopProcessing` only toggle whether new orders are accepted.
- Log strings are only built when `Utils::Logger::isEnabled()`.

## Tests
```sh
mkdir build && cd build && cmake .. && make && ctest --output-on-failure
```
`tests/test_orderbook.cpp` covers price-time priority, partial fills across levels, maker-price execution,
cancel (including that a cancelled order cannot fill, mid-FIFO cancel, unknown id), market orders on an empty
book / dropped remainder, level removal, duplicate ids, stop/start, and a randomized invariant check
(book never crossed, quantity conserved).

## Concurrency
All `OrderBook` state (levels, node pool, id index, trade history) is guarded by one internal mutex, and the
stop flag `OrderBook::stopped_` and `Exchange::isRunning` are `std::atomic<bool>`, so `stopProcessing()` can be
called from another thread while orders are being added, cancelled or printed. To check for races, build the
stress driver with ThreadSanitizer:
```sh
mkdir build-tsan && cd build-tsan
cmake -DTRADESIM_BUILD_BENCH=ON -DCMAKE_CXX_FLAGS="-fsanitize=thread -g" ..
make tradesim_tsan_stress && ./tradesim_tsan_stress
```
Note: `Exchange::listStock` is not synchronized; list all stocks before starting concurrent order flow.

## Benchmarks
Plain `<chrono>`, no extra dependencies, logging disabled (`Utils::Logger::setEnabled(false)`).
```sh
mkdir build-bench && cd build-bench
cmake -DCMAKE_BUILD_TYPE=Release -DTRADESIM_BUILD_BENCH=ON ..
make tradesim_bench
./tradesim_bench          # optional arg: number of throughput orders (default 1000000)
```
Measured on Apple M4, macOS 27.2.1, Apple clang 21.0.0, flags `-O3 -DNDEBUG -std=gnu++17`, seed 42, same stream
and same sampling (200k samples after 20k warm-up, `steady_clock`) for both engines.
"Before" = commit `5c0f29c` (priority queue + `MatchOrder::matchOrders`); "after" = price-level book.

| Metric | Before | After |
|---|---|---|
| Throughput, 1M mixed orders (55% passive, 25% crossing, 5% market, 15% cancel) | 6,901 orders/sec (144.9 s) | about 13.2-14.1 million orders/sec (0.071-0.076 s, 3 runs) |

| Operation (ns) | Before p50 / p99 / p99.9 | After p50 / p99 / p99.9 |
|---|---|---|
| add limit order, resting | 417 / 1,583 / 4,042 | 42 / 167-208 / 958-1,083 |
| cancel | 166 / 791 / 1,500 | 84 / 375 / 833-916 |
| add crossing order + match (1000 resting orders/side) | 506,625 / 575,541 / 623,084 | 42 / 84 / 958-1,000 (single fill) |

Match latency by book depth (after; one crossing limit order that fully fills against the best level, p50 / p99 / p99.9 ns):

| Book depth per side | p50 | p99 | p99.9 |
|---|---|---|---|
| 10 orders | 42 | 84 | 875 |
| 100 orders | 42 | 84 | 917 |
| 1000 orders (over 20 levels) | 42 | 84 | 958 |
| 10 price levels | 42 | 84 | 875 |
| 100 price levels | 42 | 84 | 1,083 |
| 1000 price levels | 42 | 84 | 917 |
| 1000 price levels, order sweeps 10 levels / 10 fills | 334 | 1,250 | 1,667 |

The old engine's match latency grew linearly with depth (about 5.7 us at depth 10, 46 us at 100, 0.5 ms at 1000,
from the earlier run of the old benchmark; its depth was resting orders per side).

Caveats:
- The `steady_clock` tick on this machine is about 41.7 ns, so a "42" is one tick: sub-tick costs are not resolvable
  per operation (empty timer: p50 0, p99 42 ns). Treat the single-op p50/p99 as "at or below timer resolution";
  the throughput figure (an amortized average) is the more reliable speed indicator.
- Order construction (UUID generation) is outside the timed regions in both versions.
- The after numbers vary a few percent run to run (ranges above come from 2-3 runs); the before numbers are the
  single earlier run, not re-measured.
- Workloads are not identical in effect: the old engine never matched across calls, so its throughput run did
  far less real matching. In the new run 218,406 orders traded and 335,578 orders rested (16-17 price levels per side) at the end.
- Matching scenarios use fixed-shape books topped back up outside the timed region; real depth would also affect cache behaviour.
- Trade history is an unbounded `std::vector<Trade>`.

## Project Structure
```shell
TradeSim/
|-- Utils/
|   |-- Utils.h
|   |-- Utils.cpp
|-- Exchange/
|   |-- Exchange.h
|   |-- Exchange.cpp
|-- Order/
|   |-- Order.h
|-- OrderBook/
|   |-- OrderBook.h
|   |-- OrderBook.cpp
|-- Stock/
|   |-- Stock.h
|   |-- Stock.cpp
|-- tests/
|   |-- test_orderbook.cpp
|-- bench/
|   |-- bench.cpp
|   |-- tsan_stress.cpp
|-- main.cpp
|-- CMakeLists.txt
```

## How to Use

### Listing a Stock
Edit main.cpp to list a stock with the following code:
```c++
exchange.listStock("AAPL", "Apple Inc.", 150.0, 1000000);
```

### Placing Orders
Add code in main.cpp to place orders:
```c++
Order::Order buyOrder1("AAPL", Order::OrderType::LIMIT_BUY, 150.0, 10);
Order::Order sellOrder1("AAPL", Order::OrderType::LIMIT_SELL, 150.0, 5);
Order::Order marketBuyOrder("AAPL", Order::OrderType::MARKET_BUY, 0.0, 15);
exchange.placeOrder(buyOrder1);
exchange.placeOrder(sellOrder1);
exchange.placeOrder(marketBuyOrder);
```

### Query Order Book and Trade History
```c++
exchange.getOrderBook("AAPL");
exchange.getTradeHistory("AAPL");
```

### Stopping the Exchange
Ensure to stop the exchange to gracefully terminate threads:
```c++
exchange.stop();
```
## License
```sh
This project is licensed under the MIT License. See the LICENSE file for details.
```


