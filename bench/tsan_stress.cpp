// Multi-threaded stress driver for the OrderBook public API.
// Build with -fsanitize=thread (see README, "Concurrency") to check for data races.
#include <thread>
#include <iostream>
#include "OrderBook.h"
#include "Utils.h"

int main() {
    Utils::Logger::setEnabled(false);
    OrderBook::OrderBook book;
    constexpr int N = 2000;

    std::thread producer([&] {
        for (int i = 0; i < N; ++i) {
            Order::Order o("AAPL", i % 2 ? Order::OrderType::LIMIT_BUY : Order::OrderType::LIMIT_SELL,
                           100.0 + (i % 7), 10);
            book.addOrder(o);
        }
    });
    std::thread canceller([&] {
        for (int i = 0; i < N; ++i) book.cancelOrder(boost::uuids::random_generator()());
    });
    std::thread processor([&] { for (int i = 0; i < 3; ++i) book.processOrders(); });
    std::thread printer([&] { for (int i = 0; i < 20; ++i) { book.print(); book.printHistory(); } });

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    book.stopProcessing();
    producer.join(); canceller.join(); processor.join(); printer.join();
    book.processOrders();
    std::cout << "stress done\n";
}
