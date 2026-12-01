// 成交均价 -> 成交价位分配。逐函数对译 Python 项目 fbt/allocator.py。
// 落点族: exact / inside_spread / between_l1_l2 / deep / beyond_depth, 外加 degraded / no_book。
#pragma once
#include "types.h"
#include <vector>
#include <utility>

namespace fbt {

struct Allocation {
    std::vector<std::pair<double, double>> levels;  // (价格, 成交量)
    std::string case_name;
};

// 区间成交均价 = 成交额增量 / (成交量增量 × 乘数 × scale); 异常时退回最新价。
double trade_avg_price(const Tick& prev, const Tick& tick, double dv, bool reset,
                       const SimConfig& cfg, bool& used_turnover);

// 把区间成交量 dv 按均价相对盘口的位置分配到各价位。
Allocation allocate(const Tick& prev, const Tick& tick, double dv, double avg, const SimConfig& cfg);

// 最大余数法取整, 总手数守恒。
std::vector<std::pair<double, double>> round_largest_remainder(
    const std::vector<std::pair<double, double>>& alloc, double total);

}  // namespace fbt
