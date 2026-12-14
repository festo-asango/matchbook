// replay.cpp - feed a text order session through the engine and print what happens.
//
// Commands (one per line, '#' starts a comment):
//   BUY  <id> <qty> <price> [LIMIT|IOC|FOK]
//   SELL <id> <qty> <price> [LIMIT|IOC|FOK]
//   BUY  <id> <qty> MARKET          (same for SELL)
//   CANCEL <id>
//   AMEND  <id> <qty> <price>
//   BOOK [levels]                   print the order book
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "matchbook/order_book.hpp"

using namespace matchbook;

namespace {

struct Printer : TradeSink {
    void on_trade(const Trade& t) override {
        std::printf("    TRADE  %lld @ %lld   taker #%llu (%s)  maker #%llu\n", static_cast<long long>(t.qty),
                    static_cast<long long>(t.price), static_cast<unsigned long long>(t.taker),
                    std::string(to_string(t.taker_side)).c_str(), static_cast<unsigned long long>(t.maker));
    }
};

void print_report(const ExecReport& r) {
    std::printf("    -> %s", std::string(to_string(r.status)).c_str());
    if (r.status == Status::Rejected) std::printf(" (%s)", std::string(to_string(r.reason)).c_str());
    else std::printf("  filled %lld, remaining %lld", static_cast<long long>(r.filled),
                     static_cast<long long>(r.remaining));
    std::printf("\n");
}

void print_book(const OrderBook& b, std::size_t levels) {
    auto asks = b.depth(Side::Sell, levels);
    auto bids = b.depth(Side::Buy, levels);
    if (asks.empty() && bids.empty()) {
        std::printf("    (empty book)\n");
        return;
    }
    std::printf("    %-10s %8s %6s\n", "", "price", "qty");
    for (auto it = asks.rbegin(); it != asks.rend(); ++it)
        std::printf("    %-10s %8lld %6lld\n", "ask", static_cast<long long>(it->price),
                    static_cast<long long>(it->qty));
    if (auto s = b.spread()) std::printf("    ---------- spread %lld ----------\n", static_cast<long long>(*s));
    else std::printf("    ------------------------------\n");
    for (auto& l : bids)
        std::printf("    %-10s %8lld %6lld\n", "bid", static_cast<long long>(l.price), static_cast<long long>(l.qty));
}

int run(std::istream& in) {
    Printer printer;
    OrderBook book(&printer);
    std::string line;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        if (auto hash = line.find('#'); hash != std::string::npos) line.resize(hash);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) line.pop_back();
        std::istringstream ss(line);
        std::string cmd;
        if (!(ss >> cmd)) continue;
        std::printf("> %s\n", line.c_str());
        if (cmd == "BUY" || cmd == "SELL") {
            NewOrder o{};
            o.side = cmd == "BUY" ? Side::Buy : Side::Sell;
            std::string price, type = "LIMIT";
            if (!(ss >> o.id >> o.qty >> price)) { std::fprintf(stderr, "line %d: bad order\n", lineno); return 2; }
            ss >> type;
            if (price == "MARKET") o.type = OrderType::Market;
            else {
                o.price = std::stoll(price);
                o.type = type == "IOC" ? OrderType::IOC : type == "FOK" ? OrderType::FOK : OrderType::Limit;
            }
            print_report(book.submit(o));
        } else if (cmd == "CANCEL") {
            OrderId id = 0;
            ss >> id;
            print_report(book.cancel(id));
        } else if (cmd == "AMEND") {
            OrderId id = 0;
            Qty q = 0;
            Price p = 0;
            ss >> id >> q >> p;
            print_report(book.amend(id, p, q));
        } else if (cmd == "BOOK") {
            std::size_t n = 5;
            ss >> n;
            print_book(book, n);
        } else {
            std::fprintf(stderr, "line %d: unknown command '%s'\n", lineno, cmd.c_str());
            return 2;
        }
    }
    book.validate();
    std::printf("\n%llu trades, volume %lld, %zu orders resting\n",
                static_cast<unsigned long long>(book.trade_count()), static_cast<long long>(book.volume()),
                book.order_count());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) {
        std::ifstream f(argv[1]);
        if (!f) { std::fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
        return run(f);
    }
    return run(std::cin);
}
