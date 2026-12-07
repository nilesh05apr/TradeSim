// Unit tests for OrderBook (plain checks, no framework). Registered with CTest.
#include <cstdio>
#include <cstdlib>
#include <random>
#include "OrderBook.h"
#include "Utils.h"

using Order::OrderType;
using OrderBook::Side;
using OrderBook::Ticks;
using OrderBook::toTicks;

#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); std::exit(1); } } while (0)

static Order::Order mk(OrderType t, double px, int qty) { return Order::Order("AAPL", t, px, qty); }
static Order::Order lb(double px, int q) { return mk(OrderType::LIMIT_BUY, px, q); }
static Order::Order ls(double px, int q) { return mk(OrderType::LIMIT_SELL, px, q); }

static void test_price_time_priority() {
    OrderBook::OrderBook b;
    auto a = lb(100.00, 5), c = lb(101.00, 5), d = lb(100.00, 5);  // a before d at the same price
    b.addOrder(a); b.addOrder(d); b.addOrder(c);
    CHECK(b.levelCount(Side::Buy) == 2);
    CHECK(b.addOrder(ls(99.00, 12)) == 3);
    auto t = b.trades();
    CHECK(t.size() == 3);
    CHECK(t[0].makerId == c.id && t[0].quantity == 5 && t[0].priceTicks == toTicks(101.00));  // best price first
    CHECK(t[1].makerId == a.id && t[1].quantity == 5 && t[1].priceTicks == toTicks(100.00));  // then oldest at level
    CHECK(t[2].makerId == d.id && t[2].quantity == 2);
    CHECK(!b.contains(c.id) && !b.contains(a.id) && b.contains(d.id));
    CHECK(b.levelQuantity(Side::Buy, toTicks(100.00)) == 3);
    CHECK(b.restingOrderCount() == 1);
}

static void test_partial_fills_across_levels() {
    OrderBook::OrderBook b;
    b.addOrder(ls(101.00, 10)); b.addOrder(ls(102.00, 10)); b.addOrder(ls(103.00, 10));
    auto buy = lb(102.00, 25);
    CHECK(b.addOrder(buy) == 2);                       // 103 does not cross a 102 limit
    auto t = b.trades();
    CHECK(t[0].priceTicks == toTicks(101.00) && t[0].quantity == 10);
    CHECK(t[1].priceTicks == toTicks(102.00) && t[1].quantity == 10);
    CHECK(t[0].takerId == buy.id && t[1].takerId == buy.id);
    CHECK(b.contains(buy.id));                         // remainder rests
    CHECK(b.levelQuantity(Side::Buy, toTicks(102.00)) == 5);
    CHECK(b.bestBid() == toTicks(102.00) && b.bestAsk() == toTicks(103.00));
    CHECK(b.levelCount(Side::Sell) == 1);

    // partially filled maker keeps its place and reduced quantity
    OrderBook::OrderBook b2;
    auto m = ls(50.00, 10);
    b2.addOrder(m);
    b2.addOrder(lb(50.00, 4));
    CHECK(b2.contains(m.id) && b2.levelQuantity(Side::Sell, toTicks(50.00)) == 6);
    b2.addOrder(lb(50.00, 6));
    CHECK(!b2.contains(m.id) && b2.levelCount(Side::Sell) == 0);
}

static void test_trade_at_maker_price() {
    OrderBook::OrderBook b;
    b.addOrder(ls(100.00, 5));
    b.addOrder(lb(105.00, 5));  // aggressive buy executes at the resting ask
    CHECK(b.trades().at(0).priceTicks == toTicks(100.00));
    CHECK(b.restingOrderCount() == 0);
}

static void test_cancel() {
    OrderBook::OrderBook b;
    auto s = ls(100.00, 10);
    b.addOrder(s);
    CHECK(b.cancelOrder(s.id));
    CHECK(!b.contains(s.id) && b.levelCount(Side::Sell) == 0);
    CHECK(b.addOrder(lb(100.00, 10)) == 0);           // cancelled order cannot fill
    CHECK(b.tradeCount() == 0 && b.restingOrderCount() == 1);
    CHECK(!b.cancelOrder(s.id));                       // double cancel

    // cancel in the middle of a FIFO keeps the rest linked and ordered
    OrderBook::OrderBook b2;
    auto x = ls(10.00, 1), y = ls(10.00, 2), z = ls(10.00, 3);
    b2.addOrder(x); b2.addOrder(y); b2.addOrder(z);
    CHECK(b2.cancelOrder(y.id));
    CHECK(b2.levelQuantity(Side::Sell, toTicks(10.00)) == 4 && b2.levelOrderCount(Side::Sell, toTicks(10.00)) == 2);
    b2.addOrder(lb(10.00, 4));
    auto t = b2.trades();
    CHECK(t.size() == 2 && t[0].makerId == x.id && t[1].makerId == z.id);

    // cancel via a CANCEL-type order (what the demo does)
    OrderBook::OrderBook b3;
    auto r = lb(5.00, 1);
    b3.addOrder(r);
    Order::Order c = r; c.type = OrderType::CANCEL;
    b3.addOrder(c);
    CHECK(b3.restingOrderCount() == 0);
}

static void test_cancel_unknown() {
    OrderBook::OrderBook b;
    CHECK(!b.cancelOrder(boost::uuids::random_generator()()));
    Order::Order c;  // default: CANCEL type, nil id
    CHECK(b.addOrder(c) == 0);
    CHECK(b.restingOrderCount() == 0 && b.tradeCount() == 0);
}

static void test_market_orders() {
    OrderBook::OrderBook b;
    CHECK(b.addOrder(mk(OrderType::MARKET_BUY, 0.0, 10)) == 0);   // empty book
    CHECK(b.addOrder(mk(OrderType::MARKET_SELL, 0.0, 10)) == 0);
    CHECK(b.restingOrderCount() == 0 && b.tradeCount() == 0 && b.restingQuantity() == 0);

    b.addOrder(ls(100.00, 5)); b.addOrder(ls(101.00, 5));
    auto mb = mk(OrderType::MARKET_BUY, 0.0, 15);
    CHECK(b.addOrder(mb) == 2);                                    // sweeps both levels
    CHECK(b.trades()[1].priceTicks == toTicks(101.00));
    CHECK(!b.contains(mb.id) && b.restingOrderCount() == 0);       // remainder 5 dropped, not rested
    CHECK(b.bestBid() == std::nullopt && b.bestAsk() == std::nullopt);
}

static void test_level_removal() {
    OrderBook::OrderBook b;
    b.addOrder(lb(100.00, 5)); b.addOrder(lb(99.00, 5));
    CHECK(b.levelCount(Side::Buy) == 2);
    b.addOrder(ls(100.00, 5));                                     // empties the 100 level
    CHECK(b.levelCount(Side::Buy) == 1 && b.bestBid() == toTicks(99.00));
    CHECK(b.levelQuantity(Side::Buy, toTicks(100.00)) == 0);
    auto o = ls(105.00, 1);
    b.addOrder(o);
    CHECK(b.levelCount(Side::Sell) == 1);
    b.cancelOrder(o.id);                                           // cancelling the last order drops the level
    CHECK(b.levelCount(Side::Sell) == 0 && b.bestAsk() == std::nullopt);
}

static void test_validation_and_stop() {
    OrderBook::OrderBook b;
    auto o = lb(10.00, 1);
    b.addOrder(o);
    bool threw = false;
    try { b.addOrder(o); } catch (const std::invalid_argument&) { threw = true; }
    CHECK(threw);                                                  // duplicate resting id
    b.stopProcessing();
    CHECK(b.addOrder(lb(10.00, 1)) == 0 && b.restingOrderCount() == 1);
    b.startProcessing();
    b.addOrder(lb(10.00, 1));
    CHECK(b.restingOrderCount() == 2);
}

// Random limit-order flow: book never stays crossed, and quantity is conserved
// (submitted == resting + 2 * traded).
static void test_random_invariants() {
    OrderBook::OrderBook b;
    std::mt19937_64 rng(7);
    long long submitted = 0;
    std::vector<boost::uuids::uuid> ids;
    for (int i = 0; i < 20000; ++i) {
        if (!ids.empty() && rng() % 5 == 0) {
            size_t k = rng() % ids.size();
            // only cancels of orders that are known unfilled keep the conservation check exact
            if (b.contains(ids[k])) {
                long long before = b.restingQuantity();
                b.cancelOrder(ids[k]);
                submitted -= before - b.restingQuantity();
            }
            ids[k] = ids.back(); ids.pop_back();
            continue;
        }
        int q = 1 + rng() % 20;
        double px = 100.0 + static_cast<int>(rng() % 21 - 10) * 0.01;
        auto o = (rng() & 1) ? lb(px, q) : ls(px, q);
        submitted += q;
        b.addOrder(o);
        ids.push_back(o.id);
        auto bb = b.bestBid(), ba = b.bestAsk();
        CHECK(!bb || !ba || *bb < *ba);
    }
    long long traded = 0;
    for (auto& t : b.trades()) traded += t.quantity;
    CHECK(submitted == b.restingQuantity() + 2 * traded);
}

int main() {
    Utils::Logger::setEnabled(false);
    test_price_time_priority();
    test_partial_fills_across_levels();
    test_trade_at_maker_price();
    test_cancel();
    test_cancel_unknown();
    test_market_orders();
    test_level_removal();
    test_validation_and_stop();
    test_random_invariants();
    std::printf("all OrderBook tests passed\n");
    return 0;
}
