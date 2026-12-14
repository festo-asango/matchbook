// bench.cpp - throughput and per-operation latency under a realistic order flow.
//
// The flow mimics a busy order book: prices follow a random walk around a mid
// price, most orders are passive limits near the touch, some cross the spread,
// and a large share of orders are cancelled (as on real venues).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

#include "matchbook/order_book.hpp"

using namespace matchbook;
using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) {
    const long n = argc > 1 ? std::atol(argv[1]) : 2'000'000;
    std::mt19937_64 rng(42);
    std::uniform_real_distribution<double> u(0.0, 1.0);

    // Pre-generate the operations so the timing measures only the engine.
    struct Op { int kind; NewOrder o; };  // 0 = submit, 1 = cancel
    std::vector<Op> ops;
    ops.reserve(static_cast<std::size_t>(n));
    std::vector<OrderId> live;
    double mid = 10'000;
    OrderId next = 1;
    for (long i = 0; i < n; ++i) {
        mid += (u(rng) - 0.5) * 2.0;
        if (!live.empty() && u(rng) < 0.35) {
            std::size_t k = static_cast<std::size_t>(u(rng) * static_cast<double>(live.size()));
            ops.push_back({1, NewOrder{live[k], Side::Buy, OrderType::Limit, 0, 0}});
            live[k] = live.back();
            live.pop_back();
            continue;
        }
        Side side = u(rng) < 0.5 ? Side::Buy : Side::Sell;
        double r = u(rng);
        OrderType type = r < 0.04 ? OrderType::Market : r < 0.08 ? OrderType::IOC : OrderType::Limit;
        // passive orders sit 0..20 ticks behind the mid; ~10% are aggressive and cross it
        double offset = u(rng) < 0.10 ? -u(rng) * 5 : u(rng) * 20;
        Price px = static_cast<Price>(side == Side::Buy ? mid - offset : mid + offset);
        Qty qty = 1 + static_cast<Qty>(u(rng) * 100);
        ops.push_back({0, NewOrder{next, side, type, std::max<Price>(px, 1), qty}});
        if (type == OrderType::Limit) live.push_back(next);
        ++next;
    }

    OrderBook book(nullptr, 1 << 20);
    std::vector<std::uint32_t> lat;
    lat.reserve(ops.size());

    auto t0 = Clock::now();
    for (const Op& op : ops) {
        auto a = Clock::now();
        if (op.kind == 0) book.submit(op.o);
        else book.cancel(op.o.id);
        auto b = Clock::now();
        lat.push_back(static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count()));
    }
    double secs = std::chrono::duration<double>(Clock::now() - t0).count();

    std::sort(lat.begin(), lat.end());
    auto pct = [&](double p) { return lat[static_cast<std::size_t>(p * static_cast<double>(lat.size() - 1))]; };

    std::printf("operations      %ld\n", n);
    std::printf("trades          %llu\n", static_cast<unsigned long long>(book.trade_count()));
    std::printf("resting orders  %zu (bid levels %zu, ask levels %zu)\n", book.order_count(),
                book.level_count(Side::Buy), book.level_count(Side::Sell));
    std::printf("throughput      %.2f M ops/s (including timer overhead)\n", static_cast<double>(n) / secs / 1e6);
    std::printf("latency ns      p50 %u   p90 %u   p99 %u   p99.9 %u   max %u\n", pct(0.50), pct(0.90), pct(0.99),
                pct(0.999), lat.back());
    book.validate();
    return 0;
}
