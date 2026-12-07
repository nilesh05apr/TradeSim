// TradeSim micro-benchmarks (plain <chrono>, no external dependencies).
//
// Same methodology as the original (pre-price-level-book) benchmark so before/after
// numbers are comparable: seed 42, logging disabled, steady_clock, 1M-order mixed stream
// (~55% passive limit, ~25% crossing limit, ~5% market, ~15% cancel), 200k latency
// samples after 20k warm-up. Everything goes through the public OrderBook::addOrder /
// cancelOrder; matching now happens inside addOrder.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <cstdio>
#include <random>
#include <vector>
#include "OrderBook.h"
#include "Utils.h"

using Clock = std::chrono::steady_clock;
using Ord = Order::Order;
using Order::OrderType;

namespace {

constexpr double kMid = 100.0;
constexpr double kTick = 0.01;
constexpr uint64_t kSeed = 42;

double price(int ticks) { return kMid + ticks * kTick; }

Ord makeLimit(std::mt19937_64& rng, bool buy, bool crossing) {
    std::uniform_int_distribution<int> passive(1, 20), cross(1, 5);
    int off = crossing ? cross(rng) : -passive(rng);  // buy: +off crosses, -off rests below mid
    int t = buy ? off : -off;
    return Ord("AAPL", buy ? OrderType::LIMIT_BUY : OrderType::LIMIT_SELL, price(t), 10);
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

    OrderBook::OrderBook book(1 << 20);
    size_t cancelHit = 0, withFill = 0;

    auto t0 = Clock::now();
    for (auto& op : ops) {
        if (op.kind == CANCEL) cancelHit += book.cancelOrder(op.cancelId);
        else withFill += book.addOrder(op.order) > 0;
    }
    double secs = std::chrono::duration<double>(Clock::now() - t0).count();

    std::printf("Throughput (N=%zu, seed=%llu): %.3f s -> %.0f orders/sec\n", N,
                (unsigned long long)kSeed, secs, N / secs);
    std::printf("  mix: passive limit %zu, crossing limit %zu, market %zu, cancel %zu\n", nPassive, nCross, nMarket, nCancel);
    std::printf("  orders that traded %zu, trades recorded %zu, cancels that hit a resting order %zu\n",
                withFill, book.tradeCount(), cancelHit);
    std::printf("  final book: %zu resting orders, %zu bid levels, %zu ask levels\n",
                book.restingOrderCount(), book.levelCount(OrderBook::Side::Buy), book.levelCount(OrderBook::Side::Sell));
}

// Match latency against a book with `orders` resting orders per side spread over `levels`
// price levels (level j is j ticks from mid; qty 10 per order). The timed op is a crossing
// limit order that consumes `sweep` best levels' front orders (sweep == 1: a single fill).
// After each op the consumed orders are re-added (untimed) so the shape stays constant.
void matchBench(const char* what, size_t orders, size_t levels, size_t sweep, size_t samples, size_t warmup) {
    OrderBook::OrderBook book(4 * orders + 64);
    for (size_t i = 0; i < orders; ++i) {
        int j = 1 + static_cast<int>(i % levels);
        book.addOrder(Ord("AAPL", OrderType::LIMIT_SELL, price(j), 10));
        book.addOrder(Ord("AAPL", OrderType::LIMIT_BUY, price(-j), 10));
    }
    std::vector<int64_t> t; t.reserve(samples);
    size_t trades = 0;
    for (size_t i = 0; i < samples + warmup; ++i) {
        bool buy = i % 2;
        int sgn = buy ? 1 : -1;
        // Crosses the `sweep` best opposite levels (1..sweep ticks from mid).
        Ord o("AAPL", buy ? OrderType::LIMIT_BUY : OrderType::LIMIT_SELL, price(sgn * static_cast<int>(sweep)),
              static_cast<int>(10 * sweep));
        auto t0 = Clock::now();
        size_t m = book.addOrder(o);
        int64_t d = since(t0);
        if (i >= warmup) { t.push_back(d); trades += m; }
        for (size_t k = 1; k <= sweep; ++k)   // restore consumed liquidity (back of the level's FIFO)
            book.addOrder(Ord("AAPL", buy ? OrderType::LIMIT_SELL : OrderType::LIMIT_BUY, price(sgn * static_cast<int>(k)), 10));
    }
    char label[80];
    if (sweep > 1) std::snprintf(label, sizeof label, "%zu levels deep, sweep %zu levels", levels, sweep);
    else std::snprintf(label, sizeof label, "depth %zu %s/side", what[0] == 'o' ? orders : levels, what);
    report(label, summarize(t), t.size());
    if (trades != t.size() * sweep) std::printf("  WARNING: expected %zu trades, saw %zu\n", t.size() * sweep, trades);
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

    t.clear();
    std::printf("\nadd crossing order + match, by resting book depth (each timed op = one addOrder that fully matches;\n"
                "book is topped back up to its original shape outside the timed region):\n");
    std::printf("| %-34s | %9s | %9s | %9s | %9s | %8s |\n", "scenario", "p50", "p99", "p99.9", "mean", "n");
    for (size_t n : {10, 100, 1000}) matchBench("orders", n, std::min<size_t>(n, 20), 1, samples, warmup);
    for (size_t n : {10, 100, 1000}) matchBench("levels", n, n, 1, samples, warmup);
    matchBench("levels", 1000, 1000, 10, samples, warmup);
}

}  // namespace

int main(int argc, char** argv) {
    size_t N = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 1000000;
    Utils::Logger::setEnabled(false);
    throughput(N);
    latency(200000, 20000);
    return 0;
}
