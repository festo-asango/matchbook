# 📈 matchbook

**A fast limit-order-book matching engine in modern C++17: the core of a stock exchange.**

![CI](https://github.com/sharp-boy799/matchbook/actions/workflows/ci.yml/badge.svg)
![C++17](https://img.shields.io/badge/C%2B%2B-17-blue)
![Platforms](https://img.shields.io/badge/platform-linux%20%7C%20macos%20%7C%20windows-lightgrey)
![Dependencies](https://img.shields.io/badge/dependencies-none-brightgreen)
![License](https://img.shields.io/badge/license-MIT-green)

Every exchange has a *matching engine*: when a buy order and a sell order agree on a
price, it turns them into a trade. matchbook implements one with **price-time priority**,
the rule used by nearly every equity and crypto venue. The best price trades first, and at
the same price, whoever arrived first trades first.

```
> SELL 1 100 10100
> SELL 2 50  10100      # same price, queued behind #1
> BUY  6 120 10100
    TRADE  100 @ 10100   taker #6 (BUY)  maker #1
    TRADE  20 @ 10100   taker #6 (BUY)  maker #2
    -> FILLED  filled 120, remaining 0
> BUY  8 500 10150 FOK  # only 230 available at <= 10150
    -> REJECTED (fill-or-kill could not be filled)
```

## Performance

`matchbook_bench` replays 2 million pre-generated operations: a random-walk mid price,
mostly passive limit orders, ~10% aggressive orders, 4% market orders and 35% cancels.

| Metric | Result (2-core cloud VM, GCC 13, `-O3`) |
|---|---|
| Throughput | **5.6 million operations / second** |
| Median latency | **102 ns** per operation |
| p99 / p99.9 latency | 568 ns / 996 ns |
| Trades produced | 1.09 million |

Latency is measured per call with `steady_clock`, so the throughput figure includes the
timer overhead.

## Order types

| Type | Behaviour |
|---|---|
| `Limit` | Matches what it can at its price or better, then **rests** on the book (good-till-cancelled) |
| `Market` | Takes all available liquidity at any price and never rests; rejected if that side of the book is empty |
| `IOC` | *Immediate-or-cancel*: fills what it can at its limit, the remainder is cancelled |
| `FOK` | *Fill-or-kill*: fills **in full** at its limit right now, or is rejected without touching the book |

Plus `cancel(id)` and `amend(id, price, qty)`, with the standard exchange rule: **shrinking
an order keeps its queue position, any other change sends it to the back.** Trades always
execute at the **resting (maker) order's price**.

## Design

```mermaid
flowchart LR
    IN[submit / cancel / amend] --> V{validate}
    V -- reject --> R[ExecReport]
    V --> M[match against best<br/>opposite levels]
    M --> T[TradeSink::on_trade]
    M --> REST{remaining?}
    REST -- Limit --> B[(rest on book)]
    REST -- IOC / Market --> C[cancel remainder]
```

```
 bids (std::map, descending)          asks (std::map, ascending)
 10000 ─► [#4 80] ─► [#11 40]          10100 ─► [#2 30]
  9950 ─► [#5 120]                     10150 ─► [#3 200] ─► [#9 15]
           FIFO per price level = time priority
```

- **Integer prices** in ticks. Floating point never touches money.
- Each side is an ordered `std::map<Price, Level>`, so the best price is always `begin()`.
- A **level** is an intrusive doubly linked FIFO with a cached total quantity.
- Orders live in a **contiguous pool with a free list**. Links are 32-bit indices rather
  than pointers, so there's no allocation per order and the data stays cache-friendly.
- A hash map from order id to pool slot gives **O(1) cancel and amend**.
- `FOK` checks available liquidity *before* matching, so a rejection leaves the book unchanged.
- `validate()` checks every invariant: links, level totals, index consistency, and that the
  book is never crossed.

## Build and run

```bash
cmake -S . -B build && cmake --build build -j
./build/matchbook_tests                          # test suite
./build/matchbook_replay examples/session.txt    # replay a trading session
./build/matchbook_bench 2000000                  # benchmark
```

```cpp
#include "matchbook/order_book.hpp"
using namespace matchbook;

struct Printer : TradeSink {
    void on_trade(const Trade& t) override { /* publish market data, update positions... */ }
} printer;

OrderBook book(&printer);
book.submit({1, Side::Sell, OrderType::Limit, 10100, 100});
auto r = book.submit({2, Side::Buy, OrderType::IOC, 10100, 150});
// r.status == Status::Cancelled, r.filled == 100, r.remaining == 50
```

## Testing

- **Unit tests** for priority, maker-price execution, partial fills, every order type,
  amend priority rules, rejections and pool-slot reuse.
- **Differential testing.** `tests/reference_book.hpp` is a deliberately naive matcher
  that scans a flat vector on every step: slow, but obviously correct. 60,000 random
  submits, cancels and amends across 3 seeds must produce **identical reports, the same
  trades in the same order, and the same final book** in both implementations, and
  `validate()` runs throughout.
- CI builds with `-Wall -Wextra -Wpedantic -Wconversion -Werror` on **GCC, Clang (Linux and
  macOS) and MSVC (Windows)**, and runs the suite under **AddressSanitizer + UBSan**.

## Limitations and roadmap

- Single-threaded per instrument; the usual design is one matching thread per symbol, fed
  by a lock-free queue. That queue is next.
- No self-trade prevention, iceberg or stop orders yet.
- [ ] Multi-symbol engine with an SPSC ring buffer front-end
- [ ] Flat-array price ladder for tick-bounded instruments (avoids `std::map` node hops)
- [ ] Market-data feed (L2 deltas) from the trade sink

## License

MIT
