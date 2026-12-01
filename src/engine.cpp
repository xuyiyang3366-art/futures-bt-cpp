#include "fbt/engine.h"
#include "fbt/queue.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace fbt {
namespace {

constexpr double EPS_TOL(double t) { return 1e-6 * t; }
bool close_price(double a, double b, double tick) { return std::abs(a - b) <= 1e-6 * tick; }

// 按最优价优先的价格序列(买: 从高到低; 卖: 从低到高)
std::vector<double> sorted_prices(const std::map<double, std::vector<uint64_t>>& book, Side side) {
    std::vector<double> out;
    for (const auto& kv : book) out.push_back(kv.first);
    if (side == Side::Buy) std::reverse(out.begin(), out.end());
    return out;
}

}  // namespace

void MatchingEngine::on_tick(const Tick& tick) {
    // 保留上一快照的值副本, 避免外部复用 Tick 对象导致 prev 被改写
    const bool had_prev = has_book_;
    prev_ = book_;
    has_prev_ = had_prev;
    book_ = tick;
    has_book_ = true;
    ++tick_idx_;
    consumed_.clear();
    alloc_.clear();

    bool has_rest = !rest_[Side::Buy].empty() || !rest_[Side::Sell].empty();
    if (!had_prev || (!has_rest)) return;

    double dv = tick.volume - prev_.volume;
    bool reset = dv < 0.0;
    if (reset) dv = tick.volume;
    if (dv <= 0.0) { update_queues(tick); return; }

    double dv_eff = dv * (1.0 - cfg_.implied_trade_ratio);
    bool used_tn = false;
    double avg = trade_avg_price(prev_, tick, dv, reset, cfg_, used_tn);
    Allocation a = allocate(prev_, tick, dv_eff, avg, cfg_);
    alloc_ = std::move(a.levels);
    case_count_[a.case_name]++;

    if (has_rest) on_trades(tick, dv_eff);
    update_queues(tick);
}

std::pair<double, double> MatchingEngine::vols_at(Side side, double px) const {
    double thr = 0.0, at = 0.0;
    for (const auto& kv : alloc_) {
        double p = kv.first, v = kv.second;
        if (close_price(p, px, cfg_.tick_size)) at += v;
        else if ((side == Side::Buy) ? (p < px) : (p > px)) thr += v;
    }
    return {thr, at};
}

void MatchingEngine::on_trades(const Tick& tick, double dv) {
    (void)dv;
    int64_t span = std::max<int64_t>(1, tick.ts - (has_prev_ ? prev_.ts : tick.ts));
    for (Side side : {Side::Buy, Side::Sell}) {
        auto& book = rest_[side];
        for (double px : sorted_prices(book, side)) {
            auto& lst = book[px];
            auto [thr, at] = vols_at(side, px);
            // 成交可能把订单从 lst 中移除, 先复制 oid 列表避免迭代器失效
            const std::vector<uint64_t> ids = lst;
            if (thr > 0.0) {
                // 穿价: 认为我方在队列最前, 按比例成交, 按我方挂单价
                for (uint64_t oid : ids) {
                    auto it = orders_.find(oid);
                    if (it == orders_.end() || !eligible(it->second)) continue;
                    Order& o = it->second;
                    int f = static_cast<int>(o.remaining() * cfg_.through_fill_ratio + 1e-9);
                    o.queue_ahead = 0.0;
                    if (f > 0) maker_fill(o, f, px, tick.ts);
                }
                continue;
            }
            if (at <= 0.0) continue;
            for (uint64_t oid : ids) {
                auto it = orders_.find(oid);
                if (it == orders_.end() || !eligible(it->second)) continue;
                Order& o = it->second;
                double frac = 1.0;
                if (cfg_.partial_interval_mode == "pro_rata") {
                    int64_t begin = std::max<int64_t>(o.arrive_ts, has_prev_ ? prev_.ts : tick.ts);
                    frac = std::clamp(static_cast<double>(tick.ts - begin) / span, 0.0, 1.0);
                }
                double budget = at * frac;
                double ahead = o.queue_ahead;
                int f = static_cast<int>(std::min<double>(o.remaining(), std::max(0.0, budget - ahead)));
                o.queue_ahead = std::max(0.0, ahead - budget);
                if (f > 0) maker_fill(o, f, px, tick.ts);
            }
        }
    }
}

void MatchingEngine::update_queues(const Tick& tick) {
    bool has_rest = !rest_[Side::Buy].empty() || !rest_[Side::Sell].empty();
    if (!has_rest || !has_prev_) return;

    double fixed_ins = cfg_.queue_insert_lots;
    double fixed_can = cfg_.queue_cancel_rate;
    if (fixed_ins > 0.0) {
        for (Side side : {Side::Buy, Side::Sell})
            for (auto& kv : rest_[side])
                for (uint64_t oid : kv.second) {
                    auto it = orders_.find(oid);
                    if (it != orders_.end() && eligible(it->second)) it->second.queue_ahead += fixed_ins;
                }
    }

    for (Side side : {Side::Buy, Side::Sell}) {
        if (rest_[side].empty()) continue;
        std::map<double, double> old_v, new_v;
        const auto& old_ps = (side == Side::Buy) ? prev_.bid_p : prev_.ask_p;
        const auto& old_vs = (side == Side::Buy) ? prev_.bid_v : prev_.ask_v;
        const auto& new_ps = (side == Side::Buy) ? tick.bid_p : tick.ask_p;
        const auto& new_vs = (side == Side::Buy) ? tick.bid_v : tick.ask_v;
        for (size_t i = 0; i < old_ps.size() && i < old_vs.size(); ++i) old_v[old_ps[i]] = old_vs[i];
        for (size_t i = 0; i < new_ps.size() && i < new_vs.size(); ++i) new_v[new_ps[i]] = new_vs[i];

        for (double px : sorted_prices(rest_[side], side)) {
            auto oi = old_v.find(px), ni = new_v.find(px);
            if (oi == old_v.end() || ni == new_v.end()) continue;
            double traded = std::min(vols_at(side, px).second, oi->second);
            double rem_old = oi->second - traded;
            if (rem_old <= 0.0) continue;
            auto& lst = rest_[side][px];
            double own_before = 0.0;
            if (ni->second > rem_old) {
                if (cfg_.queue_insert_ratio > 0.0)
                    for (uint64_t oid : lst) {
                        auto it = orders_.find(oid);
                        if (it != orders_.end() && eligible(it->second))
                            it->second.queue_ahead += insert_ahead(ni->second - rem_old,
                                                                   cfg_.queue_insert_ratio, 1.0);
                    }
                continue;
            }
            if (cfg_.cancel_model == "none") continue;
            for (uint64_t oid : lst) {
                auto it = orders_.find(oid);
                if (it == orders_.end() || !eligible(it->second)) continue;
                Order& o = it->second;
                double ext = std::max(0.0, o.queue_ahead - own_before);
                ext = cancel_ahead(ext, rem_old, ni->second, cfg_.cancel_model,
                                   cfg_.cancel_ahead_ratio, 1.0);
                o.queue_ahead = ext + own_before;
                own_before += o.remaining();
            }
        }
    }

    if (fixed_can > 0.0) {
        for (Side side : {Side::Buy, Side::Sell})
            for (auto& kv : rest_[side]) {
                double own = 0.0;
                for (uint64_t oid : kv.second) {
                    auto it = orders_.find(oid);
                    if (it == orders_.end() || !eligible(it->second)) continue;
                    Order& o = it->second;
                    double ext = std::max(0.0, o.queue_ahead - own);
                    o.queue_ahead = ext * (1.0 - fixed_can) + own;
                    own += o.remaining();
                }
            }
    }
    // frame_delay: 刚变为可撮合的订单按当前盘口重新定位
    if (cfg_.frame_delay > 0) {
        for (Side side : {Side::Buy, Side::Sell})
            for (auto& kv : rest_[side]) {
                double own = 0.0;
                for (uint64_t oid : kv.second) {
                    auto it = orders_.find(oid);
                    if (it == orders_.end()) continue;
                    Order& o = it->second;
                    if (o.eligible_idx == tick_idx_ + 1) o.queue_ahead = initial_queue(o) + own;
                    own += o.remaining();
                }
            }
    }
}

double MatchingEngine::initial_queue(const Order& o) const {
    std::vector<double> ps, vs;
    if (o.side == Side::Buy) { ps = book_.bid_p; vs = book_.bid_v; }
    else { ps = book_.ask_p; vs = book_.ask_v; }
    double vis = 0.0;
    if (!ps.empty()) {
        bool better = (o.side == Side::Buy) ? (o.price > ps.front()) : (o.price < ps.front());
        bool worse = (o.side == Side::Buy) ? (o.price < ps.back()) : (o.price > ps.back());
        if (worse) vis = vs.back();
        else if (!better) {
            for (size_t i = 0; i < ps.size(); ++i)
                if (close_price(ps[i], o.price, cfg_.tick_size)) { vis = vs[i]; break; }
        }
    }
    vis *= (1.0 - cfg_.implied_depth_ratio);
    double ratio = cfg_.queue_ratio;
    if (cfg_.queue_pos_mode == "tail") ratio = 1.0;
    else if (cfg_.queue_pos_mode == "head") ratio = 0.0;
    else if (cfg_.queue_pos_mode == "mid") ratio = 0.5;
    return ratio * vis;
}

uint64_t MatchingEngine::submit(Side side, double price, int qty, OrderType otype, TIF tif,
                                int64_t now_ms) {
    Order o;
    o.oid = next_oid_++;
    o.side = side; o.price = price; o.qty = qty;
    o.otype = otype; o.tif = tif;
    o.send_ts = now_ms;
    o.arrive_ts = now_ms + cfg_.submit_latency_ms;
    o.status = Status::Pending;
    send_ts_[o.oid] = now_ms;
    arrivals_.push_back({o.arrive_ts, o});
    return o.oid;
}

void MatchingEngine::process_arrivals(int64_t up_to_ts) {
    std::vector<Arrival> remain;
    std::vector<Order> due;
    for (auto& a : arrivals_) {
        if (a.arrive_ts <= up_to_ts) due.push_back(a.order);
        else remain.push_back(a);
    }
    arrivals_ = std::move(remain);
    for (auto& o : due) on_new_order(o);
}

void MatchingEngine::on_new_order(const Order& in) {
    ++n_orders_;
    if (!has_book_ || in.qty <= 0) {
        n_rejected_++;
        return;
    }
    if (in.otype == OrderType::Limit) {
        double r = std::round(in.price / cfg_.tick_size) * cfg_.tick_size;
        if (std::abs(r - in.price) > 1e-6 * cfg_.tick_size) { n_rejected_++; return; }
    }
    Order o = in;
    o.status = Status::New;

    const auto& opp_ps = (o.side == Side::Buy) ? book_.ask_p : book_.bid_p;
    const auto& opp_vs = (o.side == Side::Buy) ? book_.ask_v : book_.bid_v;
    Side opp = (o.side == Side::Buy) ? Side::Sell : Side::Buy;
    std::vector<std::pair<double, int>> levels;
    for (size_t i = 0; i < opp_ps.size() && i < opp_vs.size(); ++i) {
        double p = opp_ps[i];
        bool ok = (o.otype == OrderType::Market) ||
                  ((o.side == Side::Buy) ? (p <= o.price) : (p >= o.price));
        if (!ok) break;
        int a = static_cast<int>(opp_vs[i] * (1.0 - cfg_.implied_depth_ratio) + 1e-9);
        auto key = std::make_pair(static_cast<int>(opp), p);
        auto it = consumed_.find(key);
        if (it != consumed_.end()) a -= it->second;
        if (a > 0) levels.emplace_back(p, a);
    }
    if (o.tif == TIF::FOK) {
        int total = 0;
        for (const auto& lv : levels) total += lv.second;
        if (total < o.qty) {
            o.status = Status::Cancelled; o.reason = "FOK_NOT_FILLED";
            report_order(o, o.arrive_ts);
            return;
        }
    }
    for (const auto& lv : levels) {
        if (o.remaining() <= 0) break;
        int q = std::min(lv.second, o.remaining());
        auto key = std::make_pair(static_cast<int>(opp), lv.first);
        consumed_[key] += q;
        fill(o, q, lv.first, o.arrive_ts, false);
    }
    if (o.remaining() > 0) {
        if (o.otype == OrderType::Limit && o.tif == TIF::GFD) {
            o.queue_ahead = initial_queue(o);
            double own = 0.0;
            for (uint64_t other : rest_[o.side][o.price]) {
                auto it = orders_.find(other);
                if (it != orders_.end()) own += it->second.remaining();
            }
            o.queue_ahead += own;
            o.eligible_idx = tick_idx_ + 1 + cfg_.frame_delay;
            o.arrive_ts = o.arrive_ts;
            o.status = (o.filled == 0) ? Status::New : Status::Partial;
            orders_[o.oid] = o;
            rest_[o.side][o.price].push_back(o.oid);
        } else {
            o.status = Status::Cancelled;
            o.reason = (o.filled == 0) ? "NO_LIQUIDITY" : "REMAINDER_CANCELLED";
        }
    }
    report_order(o, o.arrive_ts);
}

bool MatchingEngine::cancel(uint64_t oid, int64_t ts) {
    auto it = orders_.find(oid);
    if (it == orders_.end()) return false;
    Order snapshot = it->second;   // remove_order 会 erase, 必须先用副本
    remove_order(oid);
    snapshot.status = Status::Cancelled;
    snapshot.reason = "USER_CANCEL";
    ++n_cancels_;
    report_order(snapshot, ts);
    return true;
}

void MatchingEngine::cancel_all(int64_t ts) {
    std::vector<uint64_t> ids;
    for (const auto& kv : orders_) ids.push_back(kv.first);
    for (uint64_t oid : ids) {
        auto it = orders_.find(oid);
        if (it == orders_.end()) continue;
        Order snapshot = it->second;
        remove_order(oid);
        snapshot.status = Status::Cancelled;
        snapshot.reason = "EOD";
        report_order(snapshot, ts);
    }
}

void MatchingEngine::remove_order(uint64_t oid) {
    auto it = orders_.find(oid);
    if (it == orders_.end()) return;
    Order& o = it->second;
    auto& lst = rest_[o.side][o.price];
    auto pos = std::find(lst.begin(), lst.end(), oid);
    if (pos != lst.end()) {
        for (auto jt = pos + 1; jt != lst.end(); ++jt) {
            auto nx = orders_.find(*jt);
            if (nx != orders_.end())
                nx->second.queue_ahead = std::max(0.0, nx->second.queue_ahead - o.remaining());
        }
        lst.erase(pos);
        if (lst.empty()) rest_[o.side].erase(o.price);
    }
    orders_.erase(it);
}

void MatchingEngine::fill(Order& o, int qty, double price, int64_t ts, bool maker) {
    if (qty <= 0) return;
    double fee = qty * cfg_.fee_per_lot + price * qty * cfg_.multiplier * cfg_.fee_rate;
    o.avg_price = (o.avg_price * o.filled + price * qty) / (o.filled + qty);
    o.filled += qty;
    o.status = (o.remaining() <= 0) ? Status::Filled : Status::Partial;
    pos_ += static_cast<int>(o.side) * qty;
    cash_ -= static_cast<int>(o.side) * price * qty * cfg_.multiplier;
    fees_ += fee;
    volume_ += qty;
    if (maker) maker_volume_ += qty;
    max_abs_pos_ = std::max(max_abs_pos_, std::abs(pos_));
    trades_.push_back({o.oid, ts, o.side, price, qty, maker, fee});
}

void MatchingEngine::maker_fill(Order& o, int qty, double price, int64_t ts) {
    fill(o, qty, price, ts, true);
    Order snapshot = o;
    if (o.remaining() <= 0) remove_order(o.oid);
    report_order(snapshot, ts);
}

void MatchingEngine::report_order(Order& o, int64_t ts) {
    (void)o; (void)ts;
}

void MatchingEngine::apply_cancel_rules(int64_t now_ms) {
    if (!cancel_.enabled()) return;
    std::vector<uint64_t> ids;
    for (const auto& kv : orders_) ids.push_back(kv.first);
    for (uint64_t oid : ids) {
        auto it = orders_.find(oid);
        if (it == orders_.end()) continue;
        Order& o = it->second;
        bool hit = false;
        auto st = send_ts_.find(oid);
        if (cancel_.timeout_ms > 0 && st != send_ts_.end() &&
            now_ms - st->second >= cancel_.timeout_ms) hit = true;
        if (cancel_.max_queue_ahead >= 0.0 && o.queue_ahead > cancel_.max_queue_ahead) hit = true;
        if (cancel_.max_price_away_ticks >= 0.0 && has_book_) {
            double ref = (o.side == Side::Buy) ? book_.bid1() : book_.ask1();
            if (ref > 0.0 &&
                std::abs(ref - o.price) / cfg_.tick_size > cancel_.max_price_away_ticks) hit = true;
        }
        if (hit) cancel(oid, now_ms + cfg_.cancel_latency_ms);
    }
}

void MatchingEngine::run(const std::vector<Tick>& ticks) {
    for (const Tick& tk : ticks) {
        on_tick(tk);
        process_arrivals(tk.ts);
        apply_cancel_rules(tk.ts);
    }
    if (!ticks.empty()) cancel_all(ticks.back().ts);
}

}  // namespace fbt
