// 撮合核单元测试: 无第三方依赖, 直接 c++ 编译运行。
#include "fbt/allocator.h"
#include "fbt/engine.h"
#include "fbt/queue.h"
#include <cassert>
#include <cmath>
#include <iostream>

using namespace fbt;

static bool near(double a, double b, double eps = 1e-6) { return std::abs(a - b) <= eps; }

static Tick tick(double bid1, double ask1, double vol, double turnover) {
    Tick t;
    t.ts = 1000; t.last = ask1; t.volume = vol; t.turnover = turnover;
    t.bid_p = {bid1, bid1 - 1, bid1 - 2}; t.bid_v = {100, 80, 60};
    t.ask_p = {ask1, ask1 + 1, ask1 + 2}; t.ask_v = {100, 90, 70};
    return t;
}

void test_exact_and_spread() {
    SimConfig cfg;
    Tick p = tick(3299, 3300, 0, 0), n = tick(3299, 3300, 10, 10 * 3300);
    auto a = allocate(p, n, 10, 3300, cfg);
    assert(a.case_name == "exact");
    assert(a.levels.size() == 1 && near(a.levels[0].first, 3300));

    cfg.inside_spread_mode = "linear_bid_ask";
    auto b = allocate(p, n, 10, 3299.5, cfg);
    assert(b.case_name == "inside_spread");
    assert(b.levels.size() == 2 && near(b.levels[0].second, 5.0) && near(b.levels[1].second, 5.0));
    std::cout << "OK exact / inside_spread\n";
}

void test_tilt_preserves_vwap() {
    SimConfig cfg;
    cfg.deep_levels_mode = "tilt_depth";
    // 均价落在 3298 与 3297 之间(二档以外) -> deep
    Tick p = tick(3299, 3300, 0, 0), n = tick(3299, 3300, 10, 10 * 3297.5);
    auto a = allocate(p, n, 10, 3297.5, cfg);
    assert(a.case_name == "deep");
    double amt = 0.0, vol = 0.0;
    for (auto& kv : a.levels) { amt += kv.first * kv.second; vol += kv.second; }
    assert(near(vol, 10.0) && near(amt / vol, 3297.5, 1e-3));
    std::cout << "OK tilt 加权均价守恒: " << amt / vol << "\n";
}

void test_round_largest_remainder() {
    auto r = round_largest_remainder({{1.0, 1.4}, {2.0, 1.3}, {3.0, 1.3}}, 4);
    int total = 0;
    for (auto& kv : r) total += static_cast<int>(kv.second);
    assert(total == 4);
    std::cout << "OK 最大余数法总量守恒\n";
}

void test_aggressive_consumes_book() {
    SimConfig cfg;
    cfg.submit_latency_ms = 0;
    MatchingEngine eng(cfg);
    Tick t0 = tick(3299, 3300, 0, 0);
    eng.on_tick(t0);
    eng.submit(Side::Buy, 3300, 5, OrderType::Limit, TIF::GFD, 0);
    eng.process_arrivals(0);
    assert(eng.volume() == 5 && eng.trades().size() == 1);
    assert(near(eng.trades()[0].price, 3300) && !eng.trades()[0].maker);
    std::cout << "OK 主动单逐档吃单\n";
}

void test_passive_respects_queue() {
    SimConfig cfg;
    cfg.submit_latency_ms = 0;
    cfg.queue_ratio = 1.0;         // 队尾: 前方 100 手
    cfg.cancel_model = "none";
    MatchingEngine eng(cfg);
    Tick t0 = tick(3299, 3300, 0, 0);              // 买一显示 100
    Tick t1 = tick(3299, 3300, 50, 50 * 3299);     // 成交 50 手全在 3299
    eng.on_tick(t0);
    eng.submit(Side::Buy, 3299, 10, OrderType::Limit, TIF::GFD, 0);
    eng.process_arrivals(0);
    eng.on_tick(t1);
    assert(eng.volume() == 0);                     // 前方 100 > 成交 50, 我方不成交
    std::cout << "OK 队列前方量阻止成交\n";
}

void test_cancel_rule_timeout() {
    SimConfig cfg;
    cfg.submit_latency_ms = 0;
    cfg.queue_ratio = 0.0;
    CancelRuleConfig cr;
    cr.timeout_ms = 500;
    MatchingEngine eng(cfg, cr);
    Tick t0 = tick(3299, 3300, 0, 0);
    eng.on_tick(t0);
    eng.submit(Side::Buy, 3299, 10, OrderType::Limit, TIF::GFD, 0);
    eng.process_arrivals(0);
    assert(eng.n_active() == 1);
    eng.apply_cancel_rules(600);
    assert(eng.n_active() == 0 && eng.n_cancels() == 1);
    std::cout << "OK 超时准则撤单\n";
}

void test_queue_helpers() {
    assert(near(insert_ahead(10, 0.5), 5.0));
    assert(near(cancel_ahead(100, 100, 50, "prob", 1.0), 50.0));
    // 100 - 100*0.2*0.5 + 20*0.5 = 100
    assert(near(arrival_queue(100, 500, 1000, 20, 0.2), 100.0));
    std::cout << "OK 队列位移函数\n";
}

int main() {
    test_exact_and_spread();
    test_tilt_preserves_vwap();
    test_round_largest_remainder();
    test_aggressive_consumes_book();
    test_passive_respects_queue();
    test_cancel_rule_timeout();
    test_queue_helpers();
    std::cout << "ALL C++ MATCHING TESTS PASSED\n";
    return 0;
}
