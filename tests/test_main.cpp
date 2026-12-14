// test_main.cpp - unit tests plus a randomized differential test against ReferenceBook.
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "matchbook/order_book.hpp"
#include "reference_book.hpp"

using namespace matchbook;

namespace {

int g_checks = 0, g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

struct Recorder : TradeSink {
    std::vector<Trade> trades;
    void on_trade(const Trade& t) override { trades.push_back(t); }
};

NewOrder limit(OrderId id, Side s, Price p, Qty q) { return {id, s, OrderType::Limit, p, q}; }

bool same(const Trade& a, const Trade& b) {
    return a.taker == b.taker && a.maker == b.maker && a.taker_side == b.taker_side && a.price == b.price &&
           a.qty == b.qty;
}

// ---------------------------------------------------------------------------
void test_resting_and_top_of_book() {
    OrderBook b;
    CHECK(b.submit(limit(1, Side::Buy, 100, 10)).status == Status::Accepted);
    CHECK(b.submit(limit(2, Side::Buy, 101, 5)).status == Status::Accepted);
    CHECK(b.submit(limit(3, Side::Sell, 105, 7)).status == Status::Accepted);
    CHECK(b.best_bid() == 101);
    CHECK(b.best_ask() == 105);
    CHECK(b.spread() == 4);
    auto bids = b.depth(Side::Buy, 10);
    CHECK(bids.size() == 2 && bids[0].price == 101 && bids[1].price == 100);
    CHECK(b.order_count() == 3);
    b.validate();
}

void test_price_time_priority() {
    Recorder rec;
    OrderBook b(&rec);
    b.submit(limit(1, Side::Sell, 100, 5));  // oldest at 100
    b.submit(limit(2, Side::Sell, 100, 5));
    b.submit(limit(3, Side::Sell, 99, 5));   // better price, newer
    auto r = b.submit(limit(10, Side::Buy, 100, 12));
    CHECK(r.status == Status::Filled && r.filled == 12);
    CHECK(rec.trades.size() == 3);
    CHECK(rec.trades[0].maker == 3 && rec.trades[0].price == 99);  // best price first
    CHECK(rec.trades[1].maker == 1 && rec.trades[1].qty == 5);     // then oldest at 100
    CHECK(rec.trades[2].maker == 2 && rec.trades[2].qty == 2);
    CHECK(b.find(2)->remaining == 3);
    b.validate();
}

void test_trades_at_maker_price() {
    Recorder rec;
    OrderBook b(&rec);
    b.submit(limit(1, Side::Sell, 100, 5));
    b.submit(limit(2, Side::Buy, 120, 5));  // aggressive buyer still pays 100
    CHECK(rec.trades.size() == 1 && rec.trades[0].price == 100);
}

void test_partial_fill_rests_remainder() {
    OrderBook b;
    b.submit(limit(1, Side::Sell, 100, 4));
    auto r = b.submit(limit(2, Side::Buy, 101, 10));
    CHECK(r.status == Status::PartiallyFilled && r.filled == 4 && r.remaining == 6);
    CHECK(b.best_bid() == 101 && !b.best_ask());
    b.validate();
}

void test_market_ioc_fok() {
    OrderBook b;
    b.submit(limit(1, Side::Sell, 100, 5));
    b.submit(limit(2, Side::Sell, 102, 5));

    auto fok = b.submit({3, Side::Buy, OrderType::FOK, 101, 6});  // only 5 at <= 101
    CHECK(fok.status == Status::Rejected && fok.reason == RejectReason::WouldNotFill);
    CHECK(b.order_count() == 2);  // nothing touched

    auto ioc = b.submit({4, Side::Buy, OrderType::IOC, 101, 8});
    CHECK(ioc.status == Status::Cancelled && ioc.filled == 5 && ioc.remaining == 3);
    CHECK(!b.find(4));  // IOC never rests

    auto mkt = b.submit({5, Side::Buy, OrderType::Market, 0, 3});
    CHECK(mkt.status == Status::Filled);
    CHECK(b.find(2)->remaining == 2);

    auto fok2 = b.submit({6, Side::Buy, OrderType::FOK, 102, 2});
    CHECK(fok2.status == Status::Filled);

    auto empty = b.submit({7, Side::Buy, OrderType::Market, 0, 1});
    CHECK(empty.reason == RejectReason::NoLiquidity);
    b.validate();
}

void test_cancel_and_amend() {
    Recorder rec;
    OrderBook b(&rec);
    b.submit(limit(1, Side::Buy, 100, 10));
    b.submit(limit(2, Side::Buy, 100, 10));

    // shrinking keeps priority: order 1 is still first in the queue
    CHECK(b.amend(1, 100, 4).status == Status::Accepted);
    CHECK(b.depth(Side::Buy, 1)[0].qty == 14);
    b.submit(limit(3, Side::Sell, 100, 4));
    CHECK(rec.trades.back().maker == 1);

    // growing loses priority
    b.submit(limit(4, Side::Buy, 100, 5));
    CHECK(b.amend(2, 100, 20).status == Status::Accepted);
    b.submit(limit(5, Side::Sell, 100, 1));
    CHECK(rec.trades.back().maker == 4);

    // amending across the spread trades immediately
    b.submit(limit(6, Side::Sell, 105, 3));
    auto r = b.amend(4, 106, 4);
    CHECK(r.status == Status::PartiallyFilled && r.filled == 3);

    CHECK(b.cancel(2).status == Status::Cancelled);
    CHECK(b.cancel(2).reason == RejectReason::UnknownOrder);
    CHECK(b.amend(999, 1, 1).reason == RejectReason::UnknownOrder);
    b.validate();
}

void test_rejections() {
    OrderBook b;
    CHECK(b.submit(limit(1, Side::Buy, 100, 0)).reason == RejectReason::InvalidQuantity);
    CHECK(b.submit(limit(1, Side::Buy, 0, 5)).reason == RejectReason::InvalidPrice);
    b.submit(limit(1, Side::Buy, 100, 5));
    CHECK(b.submit(limit(1, Side::Sell, 200, 5)).reason == RejectReason::DuplicateId);
}

void test_slot_reuse() {
    OrderBook b(nullptr, 4);
    for (OrderId i = 1; i <= 10000; ++i) {
        b.submit(limit(i, Side::Buy, 100 + static_cast<Price>(i % 7), 1));
        if (i % 2 == 0) b.cancel(i - 1);
    }
    CHECK(b.order_count() == 5000);
    b.validate();
}

// Differential test: thousands of random operations, every report, trade and
// level must match the naive reference implementation exactly.
void test_randomized_against_reference(unsigned seed) {
    std::mt19937_64 rng(seed);
    Recorder rec;
    OrderBook fast(&rec);
    testing::ReferenceBook ref;
    std::vector<OrderId> ids;
    OrderId next = 1;
    auto pick = [&](auto lo, auto hi) { return std::uniform_int_distribution<long long>(lo, hi)(rng); };

    for (int step = 0; step < 20000; ++step) {
        ExecReport a, e;
        long long op = pick(0, 99);
        if (op < 55 || ids.empty()) {
            NewOrder o{next++, pick(0, 1) ? Side::Buy : Side::Sell, OrderType::Limit, pick(95, 105), pick(1, 20)};
            long long t = pick(0, 99);
            if (t < 6) o.type = OrderType::Market;
            else if (t < 12) o.type = OrderType::IOC;
            else if (t < 16) o.type = OrderType::FOK;
            a = fast.submit(o);
            e = ref.submit(o);
            ids.push_back(o.id);
        } else if (op < 85) {
            OrderId id = ids[static_cast<std::size_t>(pick(0, static_cast<long long>(ids.size()) - 1))];
            a = fast.cancel(id);
            e = ref.cancel(id);
        } else {
            OrderId id = ids[static_cast<std::size_t>(pick(0, static_cast<long long>(ids.size()) - 1))];
            Price px = pick(95, 105);
            Qty q = pick(1, 25);
            a = fast.amend(id, px, q);
            e = ref.amend(id, px, q);
        }
        CHECK(a.status == e.status && a.reason == e.reason && a.filled == e.filled && a.remaining == e.remaining);
        if (step % 500 == 0) fast.validate();
    }
    fast.validate();
    CHECK(rec.trades.size() == ref.trades.size());
    bool all_same = rec.trades.size() == ref.trades.size();
    for (std::size_t i = 0; all_same && i < rec.trades.size(); ++i) all_same = same(rec.trades[i], ref.trades[i]);
    CHECK(all_same);
    for (Side s : {Side::Buy, Side::Sell}) {
        auto want = ref.levels(s);
        auto got = fast.depth(s, 1000);
        bool eq = got.size() == want.size();
        for (auto& lv : got) eq = eq && want.count(lv.price) && want[lv.price] == lv.qty;
        CHECK(eq);
    }
    CHECK(rec.trades.size() > 1000);  // the scenario actually exercised matching
}

}  // namespace

int main() {
    std::vector<std::pair<std::string, std::function<void()>>> tests = {
        {"resting orders and top of book", test_resting_and_top_of_book},
        {"price-time priority", test_price_time_priority},
        {"trades execute at the maker's price", test_trades_at_maker_price},
        {"partial fill rests the remainder", test_partial_fill_rests_remainder},
        {"market, IOC and FOK semantics", test_market_ioc_fok},
        {"cancel and amend (priority rules)", test_cancel_and_amend},
        {"rejections", test_rejections},
        {"pool slot reuse", test_slot_reuse},
        {"randomized vs reference (seed 1)", [] { test_randomized_against_reference(1); }},
        {"randomized vs reference (seed 2)", [] { test_randomized_against_reference(2); }},
        {"randomized vs reference (seed 3)", [] { test_randomized_against_reference(3); }},
    };
    for (auto& [name, fn] : tests) {
        int before = g_failures;
        try {
            fn();
        } catch (const std::exception& ex) {
            ++g_failures;
            std::fprintf(stderr, "  exception: %s\n", ex.what());
        }
        std::printf("%s %s\n", g_failures == before ? "ok  " : "FAIL", name.c_str());
    }
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
