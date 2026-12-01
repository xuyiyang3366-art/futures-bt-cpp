// 撮合核: 只做撮合, 不移植策略/数据/事件堆。对应 Python 项目 fbt/matching.py。
//
// 使用方式(单合约单交易日):
//   MatchingEngine eng(cfg, cancel_rule);
//   for (const Tick& tk : ticks) {
//       eng.on_tick(tk);                       // 区间成交 + 队列推进
//       eng.process_arrivals(tk.ts);           // 订单按延迟到达, 主动吃单/挂入队列
//       eng.apply_cancel_rules(tk.ts);         // 准则化撤单
//   }
//   eng.cancel_all(ticks.back().ts);
//
// 同一时刻顺序: tick < 订单到达 < 撤单评估, 与 Python 引擎的三铁律一致。
#pragma once
#include "types.h"
#include "allocator.h"
#include <unordered_map>
#include <vector>
#include <functional>
#include <utility>

namespace fbt {

class MatchingEngine {
public:
    explicit MatchingEngine(SimConfig cfg, CancelRuleConfig cancel = {})
        : cfg_(std::move(cfg)), cancel_(cancel) {}

    void on_tick(const Tick& tick);
    uint64_t submit(Side side, double price, int qty, OrderType otype, TIF tif, int64_t now_ms);
    bool cancel(uint64_t oid, int64_t now_ms);
    void cancel_all(int64_t ts);
    void process_arrivals(int64_t up_to_ts);
    void apply_cancel_rules(int64_t now_ms);
    void run(const std::vector<Tick>& ticks);

    const std::vector<Trade>& trades() const { return trades_; }
    const std::unordered_map<uint64_t, Order>& orders() const { return orders_; }
    const std::unordered_map<std::string, int>& case_count() const { return case_count_; }
    int volume() const { return volume_; }
    int maker_volume() const { return maker_volume_; }
    int pos() const { return pos_; }
    int max_abs_pos() const { return max_abs_pos_; }
    double cash() const { return cash_; }
    double fees() const { return fees_; }
    int n_orders() const { return n_orders_; }
    int n_rejected() const { return n_rejected_; }
    int n_cancels() const { return n_cancels_; }
    int n_active() const { return static_cast<int>(orders_.size()); }

private:
    struct Arrival { int64_t arrive_ts; Order order; };

    bool eligible(const Order& o) const { return o.eligible_idx <= tick_idx_; }
    void on_new_order(const Order& o);
    void on_trades(const Tick& tick, double dv_eff);
    void update_queues(const Tick& tick);
    void fill(Order& o, int qty, double price, int64_t ts, bool maker);
    void maker_fill(Order& o, int qty, double price, int64_t ts);
    void remove_order(uint64_t oid);
    void report_order(Order& o, int64_t ts);
    double initial_queue(const Order& o) const;
    std::pair<double, double> vols_at(Side side, double px) const;  // (穿价量, 本档量)

    SimConfig cfg_;
    CancelRuleConfig cancel_;
    Tick prev_{};
    Tick book_{};
    bool has_prev_ = false;
    bool has_book_ = false;
    int tick_idx_ = 0;
    uint64_t next_oid_ = 1;
    std::vector<Arrival> arrivals_;
    std::vector<Trade> trades_;
    std::unordered_map<uint64_t, Order> orders_;
    std::map<Side, std::map<double, std::vector<uint64_t>>> rest_;
    std::unordered_map<uint64_t, int64_t> send_ts_;
    std::unordered_map<std::string, uint64_t> pending_arrivals_;
    std::map<std::pair<int, double>, int> consumed_;
    std::vector<std::pair<double, double>> alloc_;
    std::unordered_map<std::string, int> case_count_;

    int volume_ = 0, maker_volume_ = 0, pos_ = 0, max_abs_pos_ = 0;
    double cash_ = 0.0, fees_ = 0.0;
    int n_orders_ = 0, n_rejected_ = 0, n_cancels_ = 0;
};

}  // namespace fbt
