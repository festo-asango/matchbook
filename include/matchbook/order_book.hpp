// order_book.hpp - a single-instrument limit order book with price-time priority.
//
// Design:
//   * Each side is an ordered map from price to a price level.
//   * A level is an intrusive FIFO linked list of orders (oldest first), so
//     price-time priority is a walk from the head.
//   * Orders live in a contiguous pool with a free list; links are 32-bit indices,
//     which keeps the hot data cache-friendly and avoids one allocation per order.
//   * A hash map from order id to pool slot gives O(1) cancel and amend.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "types.hpp"

namespace matchbook {

// Receives every trade in execution order. Default does nothing.
class TradeSink {
public:
    virtual ~TradeSink() = default;
    virtual void on_trade(const Trade&) {}
};

struct LevelView {
    Price price;
    Qty qty;
    std::uint32_t orders;
};

struct OrderView {
    OrderId id;
    Side side;
    Price price;
    Qty remaining;
};

class OrderBook {
public:
    explicit OrderBook(TradeSink* sink = nullptr, std::size_t reserve = 1 << 16);

    ExecReport submit(const NewOrder& order);
    ExecReport cancel(OrderId id);
    // Reduce quantity in place (keeps time priority) when only the size shrinks.
    // Any other change (price, or size up) re-queues the order at the back.
    ExecReport amend(OrderId id, Price new_price, Qty new_qty);

    std::optional<Price> best_bid() const;
    std::optional<Price> best_ask() const;
    std::optional<Price> spread() const;
    std::vector<LevelView> depth(Side side, std::size_t levels) const;
    std::optional<OrderView> find(OrderId id) const;

    std::size_t order_count() const noexcept { return index_.size(); }
    std::size_t level_count(Side s) const noexcept { return s == Side::Buy ? bids_.size() : asks_.size(); }
    std::uint64_t trade_count() const noexcept { return trades_; }
    Qty volume() const noexcept { return volume_; }

    // Throws std::logic_error if any internal invariant is broken (used by tests).
    void validate() const;

private:
    static constexpr std::int32_t kNil = -1;

    struct Order {
        OrderId id;
        Price price;
        Qty remaining;
        std::int32_t prev, next;
        Side side;
    };

    struct Level {
        Qty total = 0;
        std::int32_t head = kNil, tail = kNil;
        std::uint32_t count = 0;
    };

    using Bids = std::map<Price, Level, std::greater<Price>>;
    using Asks = std::map<Price, Level, std::less<Price>>;

    template <class Book>
    Qty match(Book& book, const NewOrder& taker, Qty qty, bool has_limit);
    template <class Book>
    Qty available(const Book& book, Price limit, Qty wanted) const;

    void rest(const NewOrder& o, Qty qty);
    void unlink(std::int32_t slot);
    std::int32_t alloc(const Order& o);
    void release(std::int32_t slot);
    Level& level_of(Side side, Price price);

    std::vector<Order> pool_;
    std::vector<std::int32_t> free_;
    std::unordered_map<OrderId, std::int32_t> index_;
    Bids bids_;
    Asks asks_;
    TradeSink* sink_;
    TradeSink null_sink_;
    std::uint64_t trades_ = 0;
    Qty volume_ = 0;
};

}  // namespace matchbook
