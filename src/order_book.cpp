// order_book.cpp - matching logic.
#include "matchbook/order_book.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace matchbook {

OrderBook::OrderBook(TradeSink* sink, std::size_t reserve) : sink_(sink ? sink : &null_sink_) {
    pool_.reserve(reserve);
    index_.reserve(reserve);
}

// ------------------------------------------------------------------ pool
std::int32_t OrderBook::alloc(const Order& o) {
    if (!free_.empty()) {
        std::int32_t slot = free_.back();
        free_.pop_back();
        pool_[static_cast<std::size_t>(slot)] = o;
        return slot;
    }
    pool_.push_back(o);
    return static_cast<std::int32_t>(pool_.size() - 1);
}

void OrderBook::release(std::int32_t slot) { free_.push_back(slot); }

OrderBook::Level& OrderBook::level_of(Side side, Price price) {
    return side == Side::Buy ? bids_[price] : asks_[price];
}

// --------------------------------------------------------------- resting
void OrderBook::rest(const NewOrder& o, Qty qty) {
    Level& lvl = level_of(o.side, o.price);
    std::int32_t slot = alloc(Order{o.id, o.price, qty, lvl.tail, kNil, o.side});
    if (lvl.tail != kNil) pool_[static_cast<std::size_t>(lvl.tail)].next = slot;
    else lvl.head = slot;
    lvl.tail = slot;
    lvl.total += qty;
    ++lvl.count;
    index_.emplace(o.id, slot);
}

void OrderBook::unlink(std::int32_t slot) {
    Order& o = pool_[static_cast<std::size_t>(slot)];
    auto detach = [&](auto& book) {
        auto it = book.find(o.price);
        Level& lvl = it->second;
        if (o.prev != kNil) pool_[static_cast<std::size_t>(o.prev)].next = o.next;
        else lvl.head = o.next;
        if (o.next != kNil) pool_[static_cast<std::size_t>(o.next)].prev = o.prev;
        else lvl.tail = o.prev;
        lvl.total -= o.remaining;
        --lvl.count;
        if (lvl.head == kNil) book.erase(it);
    };
    if (o.side == Side::Buy) detach(bids_);
    else detach(asks_);
}

// -------------------------------------------------------------- matching
template <class Book>
Qty OrderBook::match(Book& book, const NewOrder& taker, Qty qty, bool has_limit) {
    Qty filled = 0;
    while (qty > 0 && !book.empty()) {
        auto it = book.begin();  // best price on the opposite side
        const Price px = it->first;
        if (has_limit && (taker.side == Side::Buy ? px > taker.price : px < taker.price)) break;
        Level& lvl = it->second;
        while (qty > 0 && lvl.head != kNil) {
            const std::int32_t slot = lvl.head;
            Order& maker = pool_[static_cast<std::size_t>(slot)];
            const Qty f = std::min(qty, maker.remaining);
            maker.remaining -= f;
            lvl.total -= f;
            qty -= f;
            filled += f;
            ++trades_;
            volume_ += f;
            sink_->on_trade(Trade{taker.id, maker.id, taker.side, px, f});
            if (maker.remaining == 0) {  // pop the fully filled maker off the FIFO
                lvl.head = maker.next;
                if (lvl.head != kNil) pool_[static_cast<std::size_t>(lvl.head)].prev = kNil;
                else lvl.tail = kNil;
                --lvl.count;
                index_.erase(maker.id);
                release(slot);
            }
        }
        if (lvl.head == kNil) book.erase(it);
    }
    return filled;
}

template <class Book>
Qty OrderBook::available(const Book& book, Price limit, Qty wanted) const {
    Qty sum = 0;
    for (const auto& [px, lvl] : book) {
        if (book.key_comp()(limit, px)) break;  // price beyond the limit
        sum += lvl.total;
        if (sum >= wanted) break;
    }
    return sum;
}

ExecReport OrderBook::submit(const NewOrder& o) {
    ExecReport r;
    if (o.qty <= 0) { r.reason = RejectReason::InvalidQuantity; return r; }
    if (o.type != OrderType::Market && o.price <= 0) { r.reason = RejectReason::InvalidPrice; return r; }
    if (index_.count(o.id)) { r.reason = RejectReason::DuplicateId; return r; }

    const bool buy = o.side == Side::Buy;
    if (o.type == OrderType::Market && (buy ? asks_.empty() : bids_.empty())) {
        r.reason = RejectReason::NoLiquidity;
        r.remaining = o.qty;
        return r;
    }
    if (o.type == OrderType::FOK) {
        const Qty avail = buy ? available(asks_, o.price, o.qty) : available(bids_, o.price, o.qty);
        if (avail < o.qty) { r.reason = RejectReason::WouldNotFill; r.remaining = o.qty; return r; }
    }

    const bool has_limit = o.type != OrderType::Market;
    r.filled = buy ? match(asks_, o, o.qty, has_limit) : match(bids_, o, o.qty, has_limit);
    r.remaining = o.qty - r.filled;

    if (r.remaining == 0) r.status = Status::Filled;
    else if (o.type == OrderType::Limit) {
        rest(o, r.remaining);
        r.status = r.filled ? Status::PartiallyFilled : Status::Accepted;
    } else {
        r.status = Status::Cancelled;  // IOC / market leftovers never rest
    }
    return r;
}

ExecReport OrderBook::cancel(OrderId id) {
    ExecReport r;
    auto it = index_.find(id);
    if (it == index_.end()) { r.reason = RejectReason::UnknownOrder; return r; }
    const std::int32_t slot = it->second;
    r.remaining = pool_[static_cast<std::size_t>(slot)].remaining;
    unlink(slot);
    index_.erase(it);
    release(slot);
    r.status = Status::Cancelled;
    return r;
}

ExecReport OrderBook::amend(OrderId id, Price new_price, Qty new_qty) {
    ExecReport r;
    auto it = index_.find(id);
    if (it == index_.end()) { r.reason = RejectReason::UnknownOrder; return r; }
    if (new_qty <= 0) { r.reason = RejectReason::InvalidQuantity; return r; }
    if (new_price <= 0) { r.reason = RejectReason::InvalidPrice; return r; }

    Order& o = pool_[static_cast<std::size_t>(it->second)];
    if (new_price == o.price && new_qty <= o.remaining) {  // shrink in place: keep priority
        Level& lvl = level_of(o.side, o.price);
        lvl.total -= o.remaining - new_qty;
        o.remaining = new_qty;
        r.status = Status::Accepted;
        r.remaining = new_qty;
        return r;
    }
    const Side side = o.side;  // anything else loses priority: cancel and re-enter
    cancel(id);
    return submit(NewOrder{id, side, OrderType::Limit, new_price, new_qty});
}

// ------------------------------------------------------------- queries
std::optional<Price> OrderBook::best_bid() const {
    if (bids_.empty()) return std::nullopt;
    return bids_.begin()->first;
}

std::optional<Price> OrderBook::best_ask() const {
    if (asks_.empty()) return std::nullopt;
    return asks_.begin()->first;
}

std::optional<Price> OrderBook::spread() const {
    auto b = best_bid(), a = best_ask();
    if (!b || !a) return std::nullopt;
    return *a - *b;
}

std::vector<LevelView> OrderBook::depth(Side side, std::size_t levels) const {
    std::vector<LevelView> out;
    auto collect = [&](const auto& book) {
        for (const auto& [px, lvl] : book) {
            if (out.size() == levels) break;
            out.push_back(LevelView{px, lvl.total, lvl.count});
        }
    };
    if (side == Side::Buy) collect(bids_);
    else collect(asks_);
    return out;
}

std::optional<OrderView> OrderBook::find(OrderId id) const {
    auto it = index_.find(id);
    if (it == index_.end()) return std::nullopt;
    const Order& o = pool_[static_cast<std::size_t>(it->second)];
    return OrderView{o.id, o.side, o.price, o.remaining};
}

void OrderBook::validate() const {
    auto fail = [](const std::string& msg) { throw std::logic_error("order book invariant: " + msg); };
    std::size_t seen = 0;
    auto check = [&](const auto& book, Side side) {
        for (const auto& [px, lvl] : book) {
            if (lvl.head == kNil) fail("empty level left in map");
            Qty sum = 0;
            std::uint32_t n = 0;
            std::int32_t prev = kNil;
            for (std::int32_t s = lvl.head; s != kNil; s = pool_[static_cast<std::size_t>(s)].next) {
                const Order& o = pool_[static_cast<std::size_t>(s)];
                if (o.prev != prev) fail("broken prev link");
                if (o.price != px || o.side != side) fail("order in wrong level");
                if (o.remaining <= 0) fail("non-positive resting quantity");
                auto it = index_.find(o.id);
                if (it == index_.end() || it->second != s) fail("index mismatch");
                sum += o.remaining;
                ++n;
                prev = s;
            }
            if (prev != lvl.tail) fail("tail mismatch");
            if (sum != lvl.total || n != lvl.count) fail("level totals out of sync");
            seen += n;
        }
    };
    check(bids_, Side::Buy);
    check(asks_, Side::Sell);
    if (seen != index_.size()) fail("index has orders that are not on the book");
    if (!bids_.empty() && !asks_.empty() && bids_.begin()->first >= asks_.begin()->first) fail("book is crossed");
}

}  // namespace matchbook
