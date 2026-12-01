// 最小示例: 主动吃单 + 被动挂单在下一区间按 VWAP 分档成交。
#include "fbt/engine.h"
#include <iomanip>
#include <iostream>

using namespace fbt;

static Tick make_tick(int64_t ts, double bid1, double ask1, double vol, double turnover,
                      double bid_v1, double ask_v1) {
    Tick t;
    t.ts = ts;
    t.last = (ts == 0) ? bid1 : ask1;
    t.volume = vol;
    t.turnover = turnover;
    t.bid_p = {bid1, bid1 - 1, bid1 - 2, bid1 - 3, bid1 - 4};
    t.bid_v = {bid_v1, 80, 70, 60, 50};
    t.ask_p = {ask1, ask1 + 1, ask1 + 2, ask1 + 3, ask1 + 4};
    t.ask_v = {ask_v1, 90, 80, 70, 60};
    return t;
}

int main() {
    SimConfig cfg;
    cfg.tick_size = 1.0;
    cfg.multiplier = 10.0;
    cfg.submit_latency_ms = 0;     // 示例里让订单在当前 tick 后立即到达
    cfg.queue_ratio = 0.0;         // 假设排在队首, 便于演示被动成交
    cfg.cancel_model = "none";
    cfg.avg_source = "turnover";

    MatchingEngine eng(cfg);

    Tick t0 = make_tick(0, 3299, 3300, 0, 0, 100, 100);
    Tick t1 = make_tick(1000, 3299, 3300, 50, 50 * 3299 * 10, 100, 100);

    eng.on_tick(t0);
    // 主动买单: 吃掉卖一 5 手
    uint64_t aggressive = eng.submit(Side::Buy, 3300, 5, OrderType::Limit, TIF::GFD, 0);
    eng.process_arrivals(t0.ts);
    // 被动买单: 挂在买一, 下一区间成交量落在 3299 -> 成交
    uint64_t passive = eng.submit(Side::Buy, 3299, 10, OrderType::Limit, TIF::GFD, 0);
    eng.process_arrivals(t0.ts);

    eng.on_tick(t1);
    eng.process_arrivals(t1.ts);
    eng.cancel_all(t1.ts);

    std::cout << "aggressive oid=" << aggressive << " passive oid=" << passive << "\n";
    std::cout << "trades=" << eng.trades().size()
              << " volume=" << eng.volume()
              << " maker_volume=" << eng.maker_volume()
              << " pos=" << eng.pos() << "\n";
    for (const Trade& tr : eng.trades()) {
        std::cout << "  oid=" << tr.oid << " side=" << static_cast<int>(tr.side)
                  << " px=" << tr.price << " qty=" << tr.qty
                  << (tr.maker ? " maker" : " taker") << "\n";
    }
    // 预期: 主动 5 手 @3300 + 被动 10 手 @3299, 共 15 手
    return (eng.volume() == 15 && eng.trades().size() == 2) ? 0 : 1;
}
