// types.hpp - core value types for the matching engine.
#pragma once

#include <cstdint>
#include <string_view>

namespace matchbook {

using OrderId = std::uint64_t;
using Price = std::int64_t;  // integer ticks: never use floating point for money
using Qty = std::int64_t;

enum class Side : std::uint8_t { Buy, Sell };

enum class OrderType : std::uint8_t {
    Limit,   // rests on the book until filled or cancelled (GTC)
    Market,  // takes whatever liquidity exists, never rests
    IOC,     // immediate-or-cancel: fill what you can at the limit, cancel the rest
    FOK,     // fill-or-kill: fill completely at the limit right now, or not at all
};

enum class Status : std::uint8_t {
    Accepted,         // resting on the book, nothing filled yet
    PartiallyFilled,  // some quantity filled, remainder resting
    Filled,           // completely filled
    Cancelled,        // IOC / market remainder cancelled
    Rejected,
};

enum class RejectReason : std::uint8_t {
    None,
    DuplicateId,
    InvalidQuantity,
    InvalidPrice,
    UnknownOrder,
    WouldNotFill,  // FOK could not be filled in full
    NoLiquidity,   // market order against an empty side
};

struct NewOrder {
    OrderId id;
    Side side;
    OrderType type;
    Price price;  // ignored for Market
    Qty qty;
};

struct Trade {
    OrderId taker;
    OrderId maker;
    Side taker_side;
    Price price;  // always the resting (maker) order's price
    Qty qty;
};

struct ExecReport {
    Status status = Status::Rejected;
    RejectReason reason = RejectReason::None;
    Qty filled = 0;
    Qty remaining = 0;
};

constexpr Side opposite(Side s) noexcept { return s == Side::Buy ? Side::Sell : Side::Buy; }

constexpr std::string_view to_string(Side s) noexcept { return s == Side::Buy ? "BUY" : "SELL"; }

constexpr std::string_view to_string(Status s) noexcept {
    switch (s) {
        case Status::Accepted: return "ACCEPTED";
        case Status::PartiallyFilled: return "PARTIAL";
        case Status::Filled: return "FILLED";
        case Status::Cancelled: return "CANCELLED";
        case Status::Rejected: return "REJECTED";
    }
    return "?";
}

constexpr std::string_view to_string(RejectReason r) noexcept {
    switch (r) {
        case RejectReason::None: return "none";
        case RejectReason::DuplicateId: return "duplicate order id";
        case RejectReason::InvalidQuantity: return "quantity must be positive";
        case RejectReason::InvalidPrice: return "price must be positive";
        case RejectReason::UnknownOrder: return "unknown order";
        case RejectReason::WouldNotFill: return "fill-or-kill could not be filled";
        case RejectReason::NoLiquidity: return "no liquidity";
    }
    return "?";
}

}  // namespace matchbook
