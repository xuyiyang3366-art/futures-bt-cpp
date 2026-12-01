// 队列位移。对译 Python 项目 fbt/queue_flow.py。
#pragma once
#include "types.h"

namespace fbt {

// 到达前按尚未观测的时间折算: 撤掉一部分、插入一部分。
double arrival_queue(double initial, double elapsed_ms, int reference_ms,
                     double insert_lots, double cancel_fraction);

// 盘口显示量净增加: 假定其中 share 比例的新单插到我方前面。
double insert_ahead(double net_added, double share, double fraction = 1.0);

// 盘口显示量减少: 按模型推算我方前方队列被撤掉多少。
// model: none / min / prob; prob 下 share = cancel_ahead_ratio。
double cancel_ahead(double ahead, double remaining, double displayed,
                    const std::string& model, double share, double fraction = 1.0);

}  // namespace fbt
