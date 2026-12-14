// reference_book.hpp - a deliberately naive order book used as a test oracle.
// It scans a flat vector for the best price / oldest order on every step:
// slow, but simple enough to be obviously correct.
#pragma once

#include <algorithm>
#include <map>
#include <vector>

#include "matchbook/order_book.hpp"

namespace matchbook::testing {

class ReferenceBook {
public:
    struct Resting {
        OrderId id;
        Side side;
        Price price;
        Qty qty;
        std::uint64_t seq;
    };

    std::vector<Trade> trades;

    ExecReport submit(const NewOrder& o) {
        ExecReport r;
        if (o.qty <= 0) { r.reason = RejectReason::InvalidQuantity; return r; }
        if (o.type != OrderType::Market && o.price <= 0) { r.reason = RejectReason::InvalidPrice; return r; }
        if (find(o.id) != orders_.end()) { r.reason = RejectReason::DuplicateId; return r; }
        if (o.type == OrderType::Market && !any(opposite(o.side))) {
            r.reason = RejectReason::NoLiquidity;
            r.remaining = o.qty;
            return r;
        }
        if (o.type == OrderType::FOK) {
            Qty avail = 0;
            for (auto& m : orders_)
                if (m.side != o.side && crosses(o, m.price)) avail += m.qty;
            if (avail < o.qty) { r.reason = RejectReason::WouldNotFill; r.remaining = o.qty; return r; }
        }
        Qty left = o.qty;
        while (left > 0) {
            auto best = orders_.end();
            for (auto it = orders_.begin(); it != orders_.end(); ++it) {
                if (it->side == o.side) continue;
                if (o.type != OrderType::Market && !crosses(o, it->price)) continue;
                if (best == orders_.end() || better(it->price, best->price, it->side) ||
                    (it->price == best->price && it->seq < best->seq))
                    best = it;
            }
            if (best == orders_.end()) break;
            Qty f = std::min(left, best->qty);
            trades.push_back(Trade{o.id, best->id, o.side, best->price, f});
            best->qty -= f;
            left -= f;
            if (best->qty == 0) orders_.erase(best);
        }
        r.filled = o.qty - left;
        r.remaining = left;
        if (left == 0) r.status = Status::Filled;
        else if (o.type == OrderType::Limit) {
            orders_.push_back(Resting{o.id, o.side, o.price, left, seq_++});
            r.status = r.filled ? Status::PartiallyFilled : Status::Accepted;
        } else {
            r.status = Status::Cancelled;
        }
        return r;
    }

    ExecReport cancel(OrderId id) {
        ExecReport r;
        auto it = find(id);
        if (it == orders_.end()) { r.reason = RejectReason::UnknownOrder; return r; }
        r.remaining = it->qty;
        r.status = Status::Cancelled;
        orders_.erase(it);
        return r;
    }

    ExecReport amend(OrderId id, Price px, Qty qty) {
        ExecReport r;
        auto it = find(id);
        if (it == orders_.end()) { r.reason = RejectReason::UnknownOrder; return r; }
        if (qty <= 0) { r.reason = RejectReason::InvalidQuantity; return r; }
        if (px <= 0) { r.reason = RejectReason::InvalidPrice; return r; }
        if (px == it->price && qty <= it->qty) {
            it->qty = qty;
            r.status = Status::Accepted;
            r.remaining = qty;
            return r;
        }
        Side s = it->side;
        orders_.erase(it);
        return submit(NewOrder{id, s, OrderType::Limit, px, qty});
    }

    // price -> total quantity, per side
    std::map<Price, Qty> levels(Side s) const {
        std::map<Price, Qty> out;
        for (auto& o : orders_)
            if (o.side == s) out[o.price] += o.qty;
        return out;
    }

private:
    static bool crosses(const NewOrder& o, Price maker_px) {
        return o.side == Side::Buy ? maker_px <= o.price : maker_px >= o.price;
    }
    static bool better(Price a, Price b, Side maker_side) {
        return maker_side == Side::Sell ? a < b : a > b;
    }
    bool any(Side s) const {
        return std::any_of(orders_.begin(), orders_.end(), [s](auto& o) { return o.side == s; });
    }
    std::vector<Resting>::iterator find(OrderId id) {
        return std::find_if(orders_.begin(), orders_.end(), [id](auto& o) { return o.id == id; });
    }

    std::vector<Resting> orders_;
    std::uint64_t seq_ = 0;
};

}  // namespace matchbook::testing
