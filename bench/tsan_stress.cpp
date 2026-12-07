// Multi-threaded stress driver for the OrderBook public API.
// Build with -fsanitize=thread (see README, "Concurrency") to check for data races.
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>
#include "OrderBook.h"
#include "Utils.h"

int main() {
    Utils::Logger::setEnabled(false);
    OrderBook::OrderBook book;
    constexpr int N = 20000;

    std::mutex idsMutex;
    std::vector<boost::uuids::uuid> ids;

    // Alternating buys/sells at overlapping prices so orders both rest and match.
    auto producer = [&](int seed) {
        for (int i = 0; i < N; ++i) {
            Order::Order o("AAPL", (i + seed) % 2 ? Order::OrderType::LIMIT_BUY : Order::OrderType::LIMIT_SELL,
                           100.0 + (i % 7) * 0.01, 10);
            book.addOrder(o);
            if (i % 3 == 0) { std::lock_guard<std::mutex> l(idsMutex); ids.push_back(o.id); }
        }
    };
    std::thread p1(producer, 0), p2(producer, 1);
    std::thread canceller([&] {
        for (int i = 0; i < N; ++i) {
            book.cancelOrder(boost::uuids::random_generator()());  // unknown id
            boost::uuids::uuid id{};
            { std::lock_guard<std::mutex> l(idsMutex); if (!ids.empty()) { id = ids.back(); ids.pop_back(); } }
            book.cancelOrder(id);                                    // possibly resting id
        }
    });
    std::thread printer([&] {
        for (int i = 0; i < 200; ++i) {
            book.print(); book.printHistory();
            (void)book.bestBid(); (void)book.bestAsk(); (void)book.restingQuantity(); (void)book.trades();
        }
    });
    std::thread stopper([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        book.stopProcessing();   // concurrent with producers: late orders are rejected
        book.startProcessing();
    });

    p1.join(); p2.join(); canceller.join(); printer.join(); stopper.join();
    std::cout << "stress done: " << book.tradeCount() << " trades, " << book.restingOrderCount() << " resting\n";
}
