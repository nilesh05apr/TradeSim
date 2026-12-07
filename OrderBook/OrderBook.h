#ifndef ORDERBOOK_H
#define ORDERBOOK_H

#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_hash.hpp>
#include <boost/functional/hash.hpp>
#include "../Order/Order.h"
#include "../Utils/Utils.h"

namespace OrderBook {

// Prices are keyed internally as integer ticks (1 tick = 0.01) so that price
// levels compare exactly; the public Order API still uses double prices.
using Ticks = std::int64_t;
constexpr double kTickSize = 0.01;
inline Ticks toTicks(double price) { return std::llround(price / kTickSize); }
inline double toPrice(Ticks ticks) { return static_cast<double>(ticks) * kTickSize; }

enum class Side { Buy, Sell };

// One execution. The trade price is always the resting (maker) order's price.
struct Trade {
    boost::uuids::uuid takerId;   // the incoming order
    boost::uuids::uuid makerId;   // the resting order it executed against
    Ticks priceTicks;
    int quantity;
    std::uint64_t seq;            // 1-based, increasing per book
    double price() const { return toPrice(priceTicks); }
};

// Single-symbol limit order book with price-time priority.
//
//  * bids_ / asks_ are std::map<Ticks, Level>; begin() is always the best price.
//  * A Level is a FIFO (intrusive doubly linked list over a pooled node array)
//    plus its aggregate quantity. Empty levels are removed immediately.
//  * index_ maps order id -> pool slot, so cancel is O(1) hash lookup + O(1)
//    unlink (the level is reached through a pointer stored in the node).
//  * addOrder matches on arrival: it walks the best opposite levels while the
//    order crosses; a limit remainder rests, a market remainder is DROPPED
//    (market orders never rest).
//
// All public methods take one mutex, so they may be called from any thread.
class OrderBook {
public:
    // expectedOrders only pre-sizes the id index and node pool.
    explicit OrderBook(std::size_t expectedOrders = 0);

    OrderBook(const OrderBook&) = delete;
    OrderBook& operator=(const OrderBook&) = delete;

    // Submit an order; matching happens synchronously. A CANCEL-type order
    // cancels the resting order with the same id. Returns the number of trades
    // produced. Throws std::invalid_argument for a bad quantity, a limit price
    // that rounds to zero ticks, or an id that is already resting. Orders are
    // rejected (returns 0) after stopProcessing().
    std::size_t addOrder(const Order::Order& order);

    // Remove a resting order. Returns false if the id is not resting (never
    // seen, already filled or already cancelled). A cancelled order can never fill.
    bool cancelOrder(const boost::uuids::uuid& orderId);

    // Lifecycle. Matching is synchronous so there is no worker thread any more;
    // after stopProcessing() new orders are rejected until startProcessing().
    void startProcessing();
    void stopProcessing();

    // Logging dumps (no-ops when logging is disabled).
    void print() const;
    void printHistory() const;

    // Queries (snapshots taken under the lock).
    std::optional<Ticks> bestBid() const;
    std::optional<Ticks> bestAsk() const;
    std::size_t levelCount(Side side) const;
    long long levelQuantity(Side side, Ticks price) const;  // 0 if no such level
    std::size_t levelOrderCount(Side side, Ticks price) const;
    std::size_t restingOrderCount() const;
    long long restingQuantity() const;
    bool contains(const boost::uuids::uuid& orderId) const;
    std::size_t tradeCount() const;
    std::vector<Trade> trades() const;

private:
    static constexpr std::uint32_t kNil = 0xFFFFFFFFu;

    struct Level {
        Ticks ticks = 0;
        long long totalQty = 0;
        std::uint32_t head = kNil, tail = kNil;
        std::uint32_t count = 0;
    };

    struct Node {
        boost::uuids::uuid id;
        Level* level = nullptr;       // std::map nodes are address-stable
        std::uint32_t prev = kNil, next = kNil;  // next doubles as the free-list link
        int qty = 0;
        Side side = Side::Buy;
    };

    using BidMap = std::map<Ticks, Level, std::greater<Ticks>>;
    using AskMap = std::map<Ticks, Level>;

    std::uint32_t allocNode();
    void freeNode(std::uint32_t idx);
    template <class Map> void rest(Map& book, Side side, Ticks px, const boost::uuids::uuid& id, int qty);
    template <class Map> void match(Map& opposite, Side takerSide, bool isLimit, Ticks limit,
                                    const boost::uuids::uuid& takerId, int& remaining, std::size_t& nTrades);
    bool cancelLocked(const boost::uuids::uuid& orderId);

    BidMap bids_;
    AskMap asks_;
    std::vector<Node> nodes_;
    std::uint32_t freeHead_ = kNil;
    std::unordered_map<boost::uuids::uuid, std::uint32_t, boost::hash<boost::uuids::uuid>> index_;
    std::vector<Trade> trades_;
    std::uint64_t seq_ = 0;

    mutable std::mutex mutex_;
    std::atomic<bool> stopped_{false};
};

}

#endif // ORDERBOOK_H
