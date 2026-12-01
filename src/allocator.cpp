#include "fbt/allocator.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace fbt {
namespace {

constexpr double EPS = 1e-12;

bool nan_p(double x) { return std::isnan(x); }

std::vector<std::pair<double, double>> linear2(double p_a, double p_b, double avg, double dv) {
    double lo = std::min(p_a, p_b), hi = std::max(p_a, p_b);
    if (hi - lo < EPS) return {{lo, dv}};
    double w = std::clamp((avg - lo) / (hi - lo), 0.0, 1.0);
    return {{lo, dv * (1.0 - w)}, {hi, dv * w}};
}

std::vector<std::pair<double, double>> anchored(double p_a, double p_b, double avg,
                                                double dv, double last, double tol) {
    double lo = std::min(p_a, p_b), hi = std::max(p_a, p_b);
    if (lo + tol < last && last < hi - tol)
        return avg <= last ? linear2(lo, last, avg, dv) : linear2(last, hi, avg, dv);
    return linear2(lo, hi, avg, dv);
}

// w_i ∝ q_i^β · exp(λ p_i), 二分求 λ 使加权均价 = avg。
std::vector<std::pair<double, double>> tilt(const std::vector<double>& prices,
                                            const std::vector<double>& weights,
                                            double avg, double dv, double beta) {
    if (prices.empty()) return {};
    double x0 = prices.front();
    double scale = std::max(std::abs(prices.front() - prices.back()), 1e-9);
    std::vector<double> xs, q;
    for (size_t i = 0; i < prices.size(); ++i) {
        xs.push_back((prices[i] - x0) / scale);
        q.push_back(std::pow(std::max(weights[i], 1e-9), beta));
    }
    double target = (avg - x0) / scale;
    auto calc = [&](double lam, std::vector<double>& e, double& s) {
        double m = -std::numeric_limits<double>::infinity();
        for (double x : xs) m = std::max(m, lam * x);
        e.resize(xs.size());
        s = 0.0;
        for (size_t i = 0; i < xs.size(); ++i) {
            e[i] = q[i] * std::exp(lam * xs[i] - m);
            s += e[i];
        }
        double mean = 0.0;
        for (size_t i = 0; i < xs.size(); ++i) mean += e[i] * xs[i] / s;
        return mean;
    };
    double lo = -200.0, hi = 200.0;
    std::vector<double> e;
    double s = 0.0;
    for (int k = 0; k < 80; ++k) {
        double mid = (lo + hi) / 2.0;
        if (calc(mid, e, s) < target) lo = mid; else hi = mid;
    }
    calc((lo + hi) / 2.0, e, s);
    std::vector<std::pair<double, double>> out;
    for (size_t i = 0; i < prices.size(); ++i) out.emplace_back(prices[i], dv * e[i] / s);
    return out;
}

Allocation degraded(const Tick& prev, const Tick& tick, double dv, const SimConfig& cfg) {
    if (cfg.degrade_mode == "mid" && !prev.bid_p.empty() && !prev.ask_p.empty() &&
        !tick.bid_p.empty() && !tick.ask_p.empty()) {
        return {{{(prev.mid() + tick.mid()) / 2.0, dv}}, "degraded"};
    }
    return {{{tick.last, dv}}, "degraded"};
}

Allocation bracket(const std::vector<std::pair<double, double>>& levels,
                   const std::vector<double>& xs, double target, double avg, double dv,
                   double last, const SimConfig& cfg, double tol) {
    int k = 0;
    for (int i = 0; i < static_cast<int>(xs.size()) - 1; ++i)
        if (xs[i] < target) k = i;
    double p_in = levels[k].first, p_out = levels[k + 1].first;
    if (k == 0) {
        const auto& m = cfg.between_levels_mode;
        if (m == "at_inner") return {{{p_in, dv}}, "between_l1_l2"};
        if (m == "at_outer") return {{{p_out, dv}}, "between_l1_l2"};
        if (m == "at_last")
            return {{{std::clamp(last, std::min(p_in, p_out), std::max(p_in, p_out)), dv}}, "between_l1_l2"};
        if (m == "with_last")
            return {anchored(p_in, p_out, avg, dv, last, tol), "between_l1_l2"};
        return {linear2(p_in, p_out, avg, dv), "between_l1_l2"};
    }
    const auto& m = cfg.deep_levels_mode;
    if (m == "linear_two") return {linear2(p_in, p_out, avg, dv), "deep"};
    if (m == "with_last") return {anchored(p_in, p_out, avg, dv, last, tol), "deep"};
    std::vector<double> ps, qs;
    for (int i = 0; i <= k + 1; ++i) { ps.push_back(levels[i].first); qs.push_back(levels[i].second); }
    double beta = (m == "tilt_uniform") ? 0.0 : (m == "tilt_depth") ? 1.0 : cfg.alloc_beta;
    return {tilt(ps, qs, avg, dv, beta), "deep"};
}

Allocation beyond(const std::vector<std::pair<double, double>>& levels, int side,
                  double avg, double dv, const Tick& prev, const Tick& tick,
                  const SimConfig& cfg, double tol, double last) {
    const auto& m = cfg.beyond_depth_mode;
    if (m == "skip") return {{}, "beyond_depth"};
    if (m == "deepest") return {{{levels.back().first, dv}}, "beyond_depth"};
    if (m == "last" || m == "mid") {
        SimConfig c = cfg; c.degrade_mode = m;
        return degraded(prev, tick, dv, c);
    }
    if (m == "depth_weighted") {
        double tot = 0.0;
        for (const auto& lv : levels) tot += lv.second;
        std::vector<std::pair<double, double>> out;
        if (tot > EPS)
            for (const auto& lv : levels) out.emplace_back(lv.first, dv * lv.second / tot);
        return {out, "beyond_depth"};
    }
    if (m == "sweep") {
        std::vector<std::pair<double, double>> out;
        double left = dv;
        for (const auto& lv : levels) {
            double take = std::min(lv.second, left);
            if (take > 0) { out.emplace_back(lv.first, take); left -= take; }
            if (left <= EPS) break;
        }
        if (left > EPS) out.emplace_back(levels.back().first, left);
        return {out, "beyond_depth"};
    }
    // avg: 按均价本身成交(与 Python 默认一致)
    return {{{avg, dv}}, "beyond_depth"};
}

}  // namespace

double trade_avg_price(const Tick& prev, const Tick& tick, double dv, bool reset,
                       const SimConfig& cfg, bool& used_turnover) {
    used_turnover = false;
    if (cfg.avg_source != "turnover" || dv <= 0.0) return tick.last;
    if (nan_p(tick.turnover) || (!reset && nan_p(prev.turnover))) return tick.last;
    double dt = reset ? tick.turnover : tick.turnover - prev.turnover;
    if (dt <= 0.0) return tick.last;
    double mult = cfg.turnover_includes_multiplier ? cfg.multiplier : 1.0;
    double avg = dt / (dv * mult * cfg.turnover_scale);
    if (std::abs(avg - tick.last) <= cfg.avg_outlier_ticks * cfg.tick_size) {
        used_turnover = true;
        return avg;
    }
    return tick.last;
}

Allocation allocate(const Tick& prev, const Tick& tick, double dv, double avg, const SimConfig& cfg) {
    const Tick& book = (cfg.book_ref == "new") ? tick : prev;
    double tol = cfg.exact_level_tol_ticks * cfg.tick_size;
    std::vector<std::pair<double, double>> bids, asks;
    for (size_t i = 0; i < book.bid_p.size() && i < book.bid_v.size(); ++i)
        if (book.bid_p[i] > 0 && book.bid_v[i] > 0) bids.emplace_back(book.bid_p[i], book.bid_v[i]);
    for (size_t i = 0; i < book.ask_p.size() && i < book.ask_v.size(); ++i)
        if (book.ask_p[i] > 0 && book.ask_v[i] > 0) asks.emplace_back(book.ask_p[i], book.ask_v[i]);

    for (const auto& lv : bids)
        if (std::abs(avg - lv.first) <= tol) return {{{lv.first, dv}}, "exact"};
    for (const auto& lv : asks)
        if (std::abs(avg - lv.first) <= tol) return {{{lv.first, dv}}, "exact"};

    if (!bids.empty() && !asks.empty() && bids[0].first < avg && avg < asks[0].first) {
        double b1 = bids[0].first, a1 = asks[0].first;
        const auto& m = cfg.inside_spread_mode;
        if (m == "linear_bid_ask") return {linear2(b1, a1, avg, dv), "inside_spread"};
        if (m == "at_last") return {{{std::clamp(tick.last, b1, a1), dv}}, "inside_spread"};
        if (m == "nearest") return {{{(avg - b1 <= a1 - avg) ? b1 : a1, dv}}, "inside_spread"};
        return {anchored(b1, a1, avg, dv, tick.last, tol), "inside_spread"};
    }

    for (auto* levels : {&bids, &asks}) {
        if (levels->empty()) continue;
        int side = (levels == &bids) ? -1 : 1;
        std::vector<double> xs;
        for (const auto& lv : *levels) xs.push_back(side * lv.first);
        double target = side * avg;
        if (target <= xs.front()) continue;
        if (target > xs.back()) return beyond(*levels, side, avg, dv, prev, tick, cfg, tol, tick.last);
        return bracket(*levels, xs, target, avg, dv, tick.last, cfg, tol);
    }
    return {{{avg, dv}}, "no_book"};
}

std::vector<std::pair<double, double>> round_largest_remainder(
    const std::vector<std::pair<double, double>>& alloc, double total) {
    if (alloc.empty()) return {};
    long long n = static_cast<long long>(std::llround(total));
    std::vector<long long> fl;
    std::vector<double> rem;
    long long sum = 0;
    for (const auto& kv : alloc) {
        long long f = static_cast<long long>(std::floor(kv.second + 1e-9));
        fl.push_back(f); sum += f;
    }
    for (size_t i = 0; i < alloc.size(); ++i) rem.push_back(alloc[i].second - fl[i]);
    long long R = std::max(0LL, n - sum);
    std::vector<int> idx(alloc.size());
    for (int i = 0; i < static_cast<int>(idx.size()); ++i) idx[i] = i;
    std::sort(idx.begin(), idx.end(), [&](int a, int b) { return rem[a] > rem[b]; });
    for (int i = 0; i < R && i < static_cast<int>(idx.size()); ++i) fl[idx[i]] += 1;
    std::vector<std::pair<double, double>> out;
    for (size_t i = 0; i < alloc.size(); ++i)
        if (fl[i] > 0) out.emplace_back(alloc[i].first, static_cast<double>(fl[i]));
    return out;
}

}  // namespace fbt
