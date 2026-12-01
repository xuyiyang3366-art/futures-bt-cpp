// 基础类型: 对应 Python 项目 fbt/core.py 的撮合相关部分。
// 时间统一为 int64 毫秒时间戳。
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
#include <map>

namespace fbt {

enum class Side : int { Buy = 1, Sell = -1 };
enum class OrderType { Limit, Market };
enum class TIF { GFD, FAK, FOK };
enum class Status { Pending, New, Partial, Filled, Cancelled, Rejected };

inline bool is_active(Status s) {
    return s == Status::Pending || s == Status::New || s == Status::Partial;
}
inline const char* status_name(Status s) {
    switch (s) {
        case Status::Pending: return "PENDING";
        case Status::New: return "NEW";
        case Status::Partial: return "PARTIAL";
        case Status::Filled: return "FILLED";
        case Status::Cancelled: return "CANCELLED";
        case Status::Rejected: return "REJECTED";
    }
    return "UNKNOWN";
}

struct Tick {
    int64_t ts = 0;
    double last = 0.0;
    double volume = 0.0;       // 当日累计成交量
    double turnover = 0.0;     // 当日累计成交额
    std::vector<double> bid_p, bid_v, ask_p, ask_v;

    double bid1() const { return bid_p.empty() ? 0.0 : bid_p.front(); }
    double ask1() const { return ask_p.empty() ? 0.0 : ask_p.front(); }
    double mid() const {
        if (!bid_p.empty() && !ask_p.empty()) return (bid_p[0] + ask_p[0]) / 2.0;
        return last;
    }
};

struct Order {
    uint64_t oid = 0;
    Side side = Side::Buy;
    double price = 0.0;
    int qty = 0;
    int filled = 0;
    OrderType otype = OrderType::Limit;
    TIF tif = TIF::GFD;
    Status status = Status::Pending;
    int64_t send_ts = 0;
    int64_t arrive_ts = 0;
    int eligible_idx = 1;          // 从第几个 tick 区间开始参与撮合(到达后下一区间)
    double queue_ahead = 0.0;      // 排在我们前面的量
    double avg_price = 0.0;
    std::string reason;

    int remaining() const { return qty - filled; }
    bool active() const { return is_active(status); }
};

struct Trade {
    uint64_t oid = 0;
    int64_t ts = 0;
    Side side = Side::Buy;
    double price = 0.0;
    int qty = 0;
    bool maker = false;
    double fee = 0.0;
};

// 撮合核参数: 字段名与 Python SimConfig 保持一致, 便于逐条核对。
struct SimConfig {
    double tick_size = 1.0;
    double multiplier = 1.0;
    // 延迟
    int submit_latency_ms = 5;
    int cancel_latency_ms = 5;
    int frame_delay = 0;          // 额外滞后几个 tick 区间
    // 均价
    std::string avg_source = "turnover";
    bool turnover_includes_multiplier = true;
    double turnover_scale = 1.0;
    double avg_outlier_ticks = 50.0;
    std::string book_ref = "prev";
    double exact_level_tol_ticks = 0.05;
    // 分配模式
    std::string inside_spread_mode = "last_anchored";
    std::string between_levels_mode = "linear_two";
    std::string deep_levels_mode = "tilt_depth";
    std::string beyond_depth_mode = "avg";
    std::string degrade_mode = "last";
    double alloc_beta = 1.0;
    std::string alloc_round = "none";
    // 队列
    std::string queue_pos_mode = "ratio";
    double queue_ratio = 1.0;
    std::string cancel_model = "prob";
    double cancel_ahead_ratio = 1.0;
    double queue_insert_ratio = 0.0;
    double queue_cancel_rate = 0.0;   // δ
    double queue_insert_lots = 0.0;   // ξ
    double implied_depth_ratio = 0.0;
    double implied_trade_ratio = 0.0;
    // 成交
    double through_fill_ratio = 1.0;
    std::string partial_interval_mode = "full";
    double fee_per_lot = 0.0;
    double fee_rate = 0.0;
};

// 准则化撤单: 只移植撮合侧需要的三种触发条件。
struct CancelRuleConfig {
    int timeout_ms = 0;                 // >0 开启: 挂单超过该毫秒数未成交则撤
    double max_queue_ahead = -1.0;      // >=0 开启: 前方排队量超过该值则撤
    double max_price_away_ticks = -1.0; // >=0 开启: 最新价离我方挂价超过该跳数则撤
    bool enabled() const {
        return timeout_ms > 0 || max_queue_ahead >= 0.0 || max_price_away_ticks >= 0.0;
    }
};

}  // namespace fbt
