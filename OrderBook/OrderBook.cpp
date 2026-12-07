#include "OrderBook.h"
#include <algorithm>
#include <stdexcept>

namespace OrderBook {

namespace {
Utils::Logger& logger = Utils::Logger::getInstance();
inline bool isBuy(Order::OrderType t) {
    return t == Order::OrderType::LIMIT_BUY || t == Order::OrderType::MARKET_BUY;
}
inline bool isLimit(Order::OrderType t) {
    return t == Order::OrderType::LIMIT_BUY || t == Order::OrderType::LIMIT_SELL;
}
}

OrderBook::OrderBook(std::size_t expectedOrders) {
    if (expectedOrders) {
        nodes_.reserve(expectedOrders);
        index_.reserve(expectedOrders);
    }
}

std::uint32_t OrderBook::allocNode() {
    if (freeHead_ != kNil) {
        std::uint32_t idx = freeHead_;
        freeHead_ = nodes_[idx].next;
        return idx;
    }
    nodes_.emplace_back();
    return static_cast<std::uint32_t>(nodes_.size() - 1);
}

void OrderBook::freeNode(std::uint32_t idx) {
    nodes_[idx].next = freeHead_;
    freeHead_ = idx;
}

template <class Map>
void OrderBook::rest(Map& book, Side side, Ticks px, const boost::uuids::uuid& id, int qty) {
    auto res = book.try_emplace(px);
    Level& lvl = res.first->second;
    if (res.second) lvl.ticks = px;
    std::uint32_t idx = allocNode();
    Node& n = nodes_[idx];
    n.id = id; n.level = &lvl; n.prev = lvl.tail; n.next = kNil; n.qty = qty; n.side = side;
    if (lvl.tail != kNil) nodes_[lvl.tail].next = idx; else lvl.head = idx;
    lvl.tail = idx;
    lvl.totalQty += qty;
    ++lvl.count;
    index_.emplace(id, idx);
}

// Walk the best opposite levels, oldest order first, until the taker is filled
// or (for limits) the best level no longer crosses.
template <class Map>
void OrderBook::match(Map& opposite, Side takerSide, bool limitOrder, Ticks limit,
                      const boost::uuids::uuid& takerId, int& remaining, std::size_t& nTrades) {
    while (remaining > 0 && !opposite.empty()) {
        auto it = opposite.begin();
        Level& lvl = it->second;
        if (limitOrder && (takerSide == Side::Buy ? lvl.ticks > limit : lvl.ticks < limit)) break;
        while (remaining > 0 && lvl.head != kNil) {
            std::uint32_t idx = lvl.head;
            Node& maker = nodes_[idx];
            int fill = std::min(remaining, maker.qty);
            trades_.push_back(Trade{takerId, maker.id, lvl.ticks, fill, ++seq_});
            ++nTrades;
            remaining -= fill;
            maker.qty -= fill;
            lvl.totalQty -= fill;
            if (maker.qty == 0) {  // maker fully filled: pop from the front of the FIFO
                lvl.head = maker.next;
                if (lvl.head != kNil) nodes_[lvl.head].prev = kNil; else lvl.tail = kNil;
                --lvl.count;
                index_.erase(maker.id);
                freeNode(idx);
            }
        }
        if (lvl.head == kNil) opposite.erase(it);  // remove emptied level
    }
}

std::size_t OrderBook::addOrder(const Order::Order& order) {
    if (Utils::Logger::isEnabled()) {
        logger.info("Adding order " + boost::uuids::to_string(order.id) + " symbol " + order.symbol +
                    " type " + Utils::toString(order.type) + " price " + std::to_string(order.price) +
                    " quantity " + std::to_string(order.quantity));
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (order.type == Order::OrderType::CANCEL) {
        if (!cancelLocked(order.id) && Utils::Logger::isEnabled())
            logger.warning("Cancel ignored, order not resting: " + boost::uuids::to_string(order.id));
        return 0;
    }
    if (stopped_.load()) {
        if (Utils::Logger::isEnabled()) logger.warning("Order book stopped, order rejected.");
        return 0;
    }
    if (order.quantity <= 0) throw std::invalid_argument("Order quantity must be greater than zero.");
    const bool limitOrder = isLimit(order.type);
    const Ticks px = limitOrder ? toTicks(order.price) : 0;
    if (limitOrder && px <= 0) throw std::invalid_argument("Limit order price must be at least one tick.");
    if (index_.find(order.id) != index_.end()) throw std::invalid_argument("Duplicate order id.");

    const bool buy = isBuy(order.type);
    int remaining = order.quantity;
    std::size_t nTrades = 0;
    if (buy) match(asks_, Side::Buy, limitOrder, px, order.id, remaining, nTrades);
    else     match(bids_, Side::Sell, limitOrder, px, order.id, remaining, nTrades);

    // Limit remainder rests; a market remainder is dropped (no liquidity left).
    if (remaining > 0 && limitOrder) {
        if (buy) rest(bids_, Side::Buy, px, order.id, remaining);
        else     rest(asks_, Side::Sell, px, order.id, remaining);
    }
    if (Utils::Logger::isEnabled()) {
        logger.info("Order " + boost::uuids::to_string(order.id) + ": " + std::to_string(nTrades) +
                    " trade(s), remaining " + std::to_string(remaining) +
                    (remaining > 0 && !limitOrder ? " (market remainder dropped)" : ""));
    }
    return nTrades;
}

bool OrderBook::cancelLocked(const boost::uuids::uuid& orderId) {
    auto it = index_.find(orderId);
    if (it == index_.end()) return false;
    std::uint32_t idx = it->second;
    Node& n = nodes_[idx];
    Level& lvl = *n.level;
    if (n.prev != kNil) nodes_[n.prev].next = n.next; else lvl.head = n.next;
    if (n.next != kNil) nodes_[n.next].prev = n.prev; else lvl.tail = n.prev;
    lvl.totalQty -= n.qty;
    --lvl.count;
    if (lvl.count == 0) {  // remove emptied level (copy key first: erase destroys lvl)
        Ticks key = lvl.ticks;
        if (n.side == Side::Buy) bids_.erase(key); else asks_.erase(key);
    }
    index_.erase(it);
    freeNode(idx);
    return true;
}

bool OrderBook::cancelOrder(const boost::uuids::uuid& orderId) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool ok = cancelLocked(orderId);
    if (Utils::Logger::isEnabled())
        logger.info(std::string(ok ? "Cancelled order " : "Cancel: unknown order ") + boost::uuids::to_string(orderId));
    return ok;
}

void OrderBook::startProcessing() {
    stopped_.store(false);
    if (Utils::Logger::isEnabled()) logger.info("OrderBook accepting orders.");
}

void OrderBook::stopProcessing() {
    stopped_.store(true);
    if (Utils::Logger::isEnabled()) logger.info("OrderBook stopped; new orders are rejected.");
}

void OrderBook::print() const {
    if (!Utils::Logger::isEnabled()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto dump = [&](const char* name, const auto& book) {
        for (const auto& kv : book) {
            const Level& l = kv.second;
            logger.info(std::string(name) + " level " + std::to_string(toPrice(l.ticks)) +
                        " qty " + std::to_string(l.totalQty) + " orders " + std::to_string(l.count));
            for (std::uint32_t i = l.head; i != kNil; i = nodes_[i].next)
                logger.info("  Order ID: " + boost::uuids::to_string(nodes_[i].id) +
                            " Quantity: " + std::to_string(nodes_[i].qty) +
                            " Price: " + std::to_string(toPrice(l.ticks)));
        }
    };
    dump("ASK", asks_);  // asks ascending, then bids descending: best prices meet in the middle
    dump("BID", bids_);
}

void OrderBook::printHistory() const {
    if (!Utils::Logger::isEnabled()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& t : trades_) {
        logger.info("Trade #" + std::to_string(t.seq) + ": taker " + boost::uuids::to_string(t.takerId) +
                    " maker " + boost::uuids::to_string(t.makerId) +
                    ", Quantity: " + std::to_string(t.quantity) + ", Price: " + std::to_string(t.price()));
    }
}

std::optional<Ticks> OrderBook::bestBid() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (bids_.empty()) return std::nullopt;
    return bids_.begin()->first;
}

std::optional<Ticks> OrderBook::bestAsk() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (asks_.empty()) return std::nullopt;
    return asks_.begin()->first;
}

std::size_t OrderBook::levelCount(Side side) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return side == Side::Buy ? bids_.size() : asks_.size();
}

long long OrderBook::levelQuantity(Side side, Ticks price) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (side == Side::Buy) { auto it = bids_.find(price); return it == bids_.end() ? 0 : it->second.totalQty; }
    auto it = asks_.find(price);
    return it == asks_.end() ? 0 : it->second.totalQty;
}

std::size_t OrderBook::levelOrderCount(Side side, Ticks price) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (side == Side::Buy) { auto it = bids_.find(price); return it == bids_.end() ? 0 : it->second.count; }
    auto it = asks_.find(price);
    return it == asks_.end() ? 0 : it->second.count;
}

std::size_t OrderBook::restingOrderCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return index_.size();
}

long long OrderBook::restingQuantity() const {
    std::lock_guard<std::mutex> lock(mutex_);
    long long q = 0;
    for (const auto& kv : bids_) q += kv.second.totalQty;
    for (const auto& kv : asks_) q += kv.second.totalQty;
    return q;
}

bool OrderBook::contains(const boost::uuids::uuid& orderId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return index_.find(orderId) != index_.end();
}

std::size_t OrderBook::tradeCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return trades_.size();
}

std::vector<Trade> OrderBook::trades() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return trades_;
}

}
