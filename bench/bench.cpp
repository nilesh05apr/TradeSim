// TradeSim micro-benchmarks (plain <chrono>, no external dependencies).
//
// What is measured (all with logging disabled via Utils::Logger::setEnabled(false)):
//   * OrderBook::addOrder     - enqueue a resting limit order
//   * OrderBook::cancelOrder  - cancel by id
//   * MatchOrder::matchOrders - the matching step OrderBook::processOrders calls,
//                               run against a resting book of fixed depth
// OrderBook::processOrders itself is not benchmarked: it sleeps 100 ms whenever
// its queue drains, which would dominate any timing.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <cstdio>
#include <random>
#include <vector>
#include "OrderBook.h"
#include "MatchOrder.h"
#include "Utils.h"

using Clock = std::chrono::steady_clock;
using Ord = Order::Order;
using Order::OrderType;

namespace {

constexpr double kMid = 100.0;
constexpr double kTick = 0.01;
constexpr size_t kBookDepth = 1000;  // resting orders kept per side in the matcher's book
constexpr uint64_t kSeed = 42;

double price(int ticks) { return kMid + ticks * kTick; }

Ord makeLimit(std::mt19937_64& rng, bool buy, bool crossing) {
    std::uniform_int_distribution<int> passive(1, 20), cross(1, 5);
    int off = crossing ? cross(rng) : -passive(rng);  // buy: +off crosses, -off rests below mid
    int t = buy ? off : -off;
    return Ord("AAPL", buy ? OrderType::LIMIT_BUY : OrderType::LIMIT_SELL, price(t), 10);
}

// Keep the matcher's book bounded: drop the oldest resting orders.
void capBook(std::vector<Ord>& v) {
    if (v.size() > kBookDepth) v.erase(v.begin(), v.begin() + (v.size() - kBookDepth));
}

void seedBook(std::mt19937_64& rng, std::vector<Ord>& buys, std::vector<Ord>& sells) {
    buys.clear(); sells.clear();
    for (size_t i = 0; i < kBookDepth; ++i) {
        buys.push_back(makeLimit(rng, true, false));
        sells.push_back(makeLimit(rng, false, false));
    }
}

struct Stats { double p50, p99, p999, mean; };

Stats summarize(std::vector<int64_t>& ns) {
    std::sort(ns.begin(), ns.end());
    auto at = [&](double q) { return static_cast<double>(ns[std::min(ns.size() - 1, static_cast<size_t>(q * ns.size()))]); };
    double sum = 0; for (auto x : ns) sum += x;
    return {at(0.50), at(0.99), at(0.999), sum / ns.size()};
}

void report(const char* name, Stats s, size_t n) {
    std::printf("| %-34s | %9.0f | %9.0f | %9.0f | %9.0f | %8zu |\n", name, s.p50, s.p99, s.p999, s.mean, n);
}

int64_t since(Clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count();
}

// ---------------------------------------------------------------- throughput
void throughput(size_t N) {
    std::mt19937_64 rng(kSeed);
    std::uniform_real_distribution<double> u(0.0, 1.0);

    // Pre-generate the whole stream (the Order ctor generates UUIDs; keep it out of the timed region).
    enum Kind { ADD_PASSIVE, ADD_CROSS, MARKET, CANCEL };
    struct Op { Kind kind; Ord order; boost::uuids::uuid cancelId; };
    std::vector<Op> ops; ops.reserve(N);
    std::vector<boost::uuids::uuid> live;
    size_t nPassive = 0, nCross = 0, nMarket = 0, nCancel = 0;
    for (size_t i = 0; i < N; ++i) {
        double r = u(rng);
        bool buy = u(rng) < 0.5;
        if (r < 0.15 && !live.empty()) {                 // 15% cancels of a random live order
            size_t k = rng() % live.size();
            ops.push_back({CANCEL, Ord(), live[k]});
            live[k] = live.back(); live.pop_back(); ++nCancel;
        } else if (r < 0.20) {                           // 5% market
            ops.push_back({MARKET, Ord("AAPL", buy ? OrderType::MARKET_BUY : OrderType::MARKET_SELL, 0.0, 10), {}});
            ++nMarket;
        } else if (r < 0.45) {                           // ~25% crossing limit
            ops.push_back({ADD_CROSS, makeLimit(rng, buy, true), {}});
            live.push_back(ops.back().order.id); ++nCross;
        } else {                                         // rest: passive limit
            ops.push_back({ADD_PASSIVE, makeLimit(rng, buy, false), {}});
            live.push_back(ops.back().order.id); ++nPassive;
        }
    }

    OrderBook::OrderBook book;
    std::vector<Ord> buys, sells, trades;
    seedBook(rng, buys, sells);
    size_t matchCalls = 0, filled = 0;

    auto t0 = Clock::now();
    for (auto& op : ops) {
        switch (op.kind) {
        case CANCEL:
            book.cancelOrder(op.cancelId);
            break;
        case ADD_PASSIVE:
            book.addOrder(op.order);
            (op.order.type == OrderType::LIMIT_BUY ? buys : sells).push_back(op.order);
            capBook(buys); capBook(sells);
            break;
        case ADD_CROSS:
        case MARKET:
            book.addOrder(op.order);
            (op.order.type == OrderType::LIMIT_BUY || op.order.type == OrderType::MARKET_BUY ? buys : sells).push_back(op.order);
            filled += MatchOrder::MatchOrder::matchOrders(buys, sells, trades);
            ++matchCalls;
            capBook(buys); capBook(sells);
            break;
        }
    }
    double secs = std::chrono::duration<double>(Clock::now() - t0).count();

    std::printf("Throughput (N=%zu, seed=%llu): %.2f s -> %.0f orders/sec\n", N,
                (unsigned long long)kSeed, secs, N / secs);
    std::printf("  mix: passive limit %zu, crossing limit %zu, market %zu, cancel %zu\n", nPassive, nCross, nMarket, nCancel);
    std::printf("  matchOrders calls %zu (with >=1 fill: %zu), trades recorded %zu\n", matchCalls, filled, trades.size());
}

// ------------------------------------------------------------------- latency
void latency(size_t samples, size_t warmup) {
    std::printf("\nLatency in nanoseconds (steady_clock, per operation, %zu samples after %zu warm-up)\n", samples, warmup);
    std::printf("| %-34s | %9s | %9s | %9s | %9s | %8s |\n", "operation", "p50", "p99", "p99.9", "mean", "n");
    std::printf("|%s|%s|%s|%s|%s|%s|\n", std::string(36, '-').c_str(), std::string(11, '-').c_str(),
                std::string(11, '-').c_str(), std::string(11, '-').c_str(), std::string(11, '-').c_str(), std::string(10, '-').c_str());
    std::mt19937_64 rng(kSeed);
    std::vector<int64_t> t;

    { // timer overhead
        t.reserve(samples);
        for (size_t i = 0; i < samples; ++i) { auto t0 = Clock::now(); t.push_back(since(t0)); }
        report("(empty timer: now()-now())", summarize(t), t.size());
    }

    { // add resting limit order
        OrderBook::OrderBook book;
        std::vector<Ord> orders;
        for (size_t i = 0; i < samples + warmup; ++i) orders.push_back(makeLimit(rng, i % 2, false));
        t.clear();
        for (size_t i = 0; i < orders.size(); ++i) {
            auto t0 = Clock::now();
            book.addOrder(orders[i]);
            int64_t d = since(t0);
            if (i >= warmup) t.push_back(d);
        }
        report("add limit order (resting)", summarize(t), t.size());
    }

    { // cancel
        OrderBook::OrderBook book;
        std::vector<Ord> orders;
        for (size_t i = 0; i < samples + warmup; ++i) { orders.push_back(makeLimit(rng, i % 2, false)); book.addOrder(orders.back()); }
        std::shuffle(orders.begin(), orders.end(), rng);
        t.clear();
        for (size_t i = 0; i < orders.size(); ++i) {
            auto t0 = Clock::now();
            book.cancelOrder(orders[i].id);
            int64_t d = since(t0);
            if (i >= warmup) t.push_back(d);
        }
        report("cancel order", summarize(t), t.size());
    }

    { // add crossing order + match against a resting book of kBookDepth per side
        OrderBook::OrderBook book;
        std::vector<Ord> buys, sells, trades;
        seedBook(rng, buys, sells);
        t.clear();
        size_t fills = 0;
        for (size_t i = 0; i < samples + warmup; ++i) {
            bool buy = i % 2;
            // Build the order outside the timed region, priced through the current opposite best
            // so that it always crosses.
            double px = buy ? std::min_element(sells.begin(), sells.end(), [](const Ord& a, const Ord& b) { return a.price < b.price; })->price + kTick
                            : std::max_element(buys.begin(), buys.end(), [](const Ord& a, const Ord& b) { return a.price < b.price; })->price - kTick;
            Ord o("AAPL", buy ? OrderType::LIMIT_BUY : OrderType::LIMIT_SELL, px, 10);
            auto t0 = Clock::now();
            book.addOrder(o);
            (buy ? buys : sells).push_back(o);
            int m = MatchOrder::MatchOrder::matchOrders(buys, sells, trades);
            int64_t d = since(t0);
            if (i >= warmup) { t.push_back(d); fills += m; }
            // refill resting depth outside the timed region
            while (buys.size() < kBookDepth) buys.push_back(makeLimit(rng, true, false));
            while (sells.size() < kBookDepth) sells.push_back(makeLimit(rng, false, false));
            capBook(buys); capBook(sells);
            if (trades.size() > 1000000) trades.clear();
        }
        char label[64];
        std::snprintf(label, sizeof label, "add crossing order + match (depth %zu)", kBookDepth);
        report(label, summarize(t), t.size());
        std::printf("  (matchOrders reported a fill in %zu of %zu timed ops)\n", fills, t.size());
    }
}

}  // namespace

int main(int argc, char** argv) {
    size_t N = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 1000000;
    Utils::Logger::setEnabled(false);
    throughput(N);
    latency(200000, 20000);
    return 0;
}
