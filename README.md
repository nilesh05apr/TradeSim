# TradeSim

TradeSim is a C++ simulation of a stock exchange. It supports order types, including market and limit orders, and employs a multithreaded approach for efficient order processing.

## Features
- **Order Types**: Supports MARKET_BUY, MARKET_SELL, LIMIT_BUY, LIMIT_SELL, and CANCEL.
- **Comprehensive Logging**: Detailed logs for each step of order processing.
- **Order Matching**: FIFO and price-time priority matching algorithms.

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

## Concurrency
`OrderBook` state (`orders_`, `orderMap_`, `tradeHistory_`) is guarded by an internal mutex, and the
stop flag `OrderBook::stopProcessing_` and `Exchange::isRunning` are `std::atomic<bool>`, so
`stopProcessing()` can be called from another thread while orders are being added, cancelled or
processed. To check for races, build the stress driver with ThreadSanitizer:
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
Measured on Apple M4, macOS 27.2.1, Apple clang 21.0.0, flags `-O3 -DNDEBUG -std=gnu++17`, seed 42:

| Metric | Result |
|---|---|
| Throughput, 1M mixed orders (55% passive limit, 25% crossing limit, 5% market, 15% cancel) | 6,901 orders/sec (144.9 s) |

| Operation (ns) | p50 | p99 | p99.9 |
|---|---|---|---|
| add limit order, resting (`OrderBook::addOrder`) | 417 | 1,583 | 4,042 |
| cancel (`OrderBook::cancelOrder`) | 166 | 791 | 1,500 |
| add crossing order + match (`addOrder` + `MatchOrder::matchOrders`, 1000 resting orders/side) | 506,625 | 575,541 | 623,084 |

Timer overhead (`steady_clock` now()-now()) is about 0-42 ns. Notes: `matchOrders` re-sorts both sides and scans
the whole book on every call, and builds log strings even when logging is disabled, so match latency is
linear in book depth (about 5.7 us at depth 10, 46 us at depth 100, 0.5 ms at depth 1000).
`OrderBook::processOrders` is not benchmarked because it sleeps 100 ms when its queue drains.
`cancelOrder` only erases from `orderMap_`; the entry stays in the priority queue.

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
|-- MatchOrder/
|   |-- MatchOrder.h
|   |-- MatchOrder.cpp
|-- OrderBook/
|   |-- OrderBook.h
|   |-- OrderBook.cpp
|-- Stock/
|   |-- Stock.h
|   |-- Stock.cpp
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


