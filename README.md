# futures-bt-cpp — 撮合核（C++）

这是 Python 项目 `futures-bt` 的**并列项目**，单独作为一个 GitHub 仓库推送。

## 范围（这次统一修改后的口径）

**只做撮合核**：把 Python 侧决定回测结果的撮合假设，用 C++ 实现一遍，便于后续做性能对照和规则一致性核对。

明确**不做**的部分（避免范围失控、也避免在交易员定稿前写死细节）：
- 策略层（Strategy 回调、示例做市策略）
- 数据层（csv/xlsx/parquet 读取、snap 适配、逐笔对齐）
- 完整事件堆引擎（多类事件、回报延迟、定时器）
- 参数矩阵 / 按日并行调度（留在 Python 侧）
- 50ms 子盘口重建（老师已否决，不移植）
- 股票逐笔 → 期货成交档位映射（前期探索代码，暂不移植）

撮合核包含：
- `allocator` — VWAP 反推、5 个落点族、越界模式、λ 指数倾斜、最大余数取整
- `queue` — 到达前队列折算、插单前移、撤单前移
- `engine` — 主动吃单、被动成交、队列推进、穿价、FOK/FAK/GFD、准则化撤单
- `types` — 与 Python `SimConfig` 字段名一致的配置结构

## 编译运行

有 cmake：
```bash
cmake -S . -B build && cmake --build build
ctest --test-dir build --output-on-failure
./build/fbt_demo
```

无 cmake（本项目已验证）：
```bash
sh build.sh
```

`tests/test_matching.cpp` 覆盖：exact / inside_spread 分档、tilt 加权均价守恒、最大余数取整、主动逐档吃单、队列前方量阻止成交、超时准则撤单、队列位移函数。
`examples/main.cpp` 演示主动 5 手 @3300 + 被动 10 手 @3299 的完整流程。

## 与 Python 的对应关系

| C++ | Python | 说明 |
|---|---|---|
| `SimConfig` | `fbt/core.py::SimConfig` | 只保留撮合相关字段，字段名一致 |
| `trade_avg_price` / `allocate` | `fbt/allocator.py` | 逐函数对译 |
| `insert_ahead` / `cancel_ahead` / `arrival_queue` | `fbt/queue_flow.py` | 逐函数对译 |
| `MatchingEngine` | `fbt/matching.py::SimExchange` | 去掉策略交互与事件堆 |
| `CancelRuleConfig` | `fbt/cancel_rules.py` | timeout / 前方量 / 价格偏离三种触发 |

同一时刻的顺序固定为：`tick → 订单到达 → 撤单评估`，与 Python 引擎的时序铁律一致。

## 使用方式

```cpp
fbt::SimConfig cfg;
fbt::MatchingEngine eng(cfg, /*cancel_rule=*/{});
for (const fbt::Tick& tk : ticks) {
    eng.on_tick(tk);                    // 区间成交 + 队列推进
    eng.process_arrivals(tk.ts);        // 按延迟到达, 主动吃单/挂入队列
    eng.apply_cancel_rules(tk.ts);      // 准则化撤单
}
eng.cancel_all(ticks.back().ts);
```

## 与规则文档的关系

`futures-bt/docs/撮合规则与回测规则说明.md` 是定稿依据。交易员逐条确认后，C++ 侧逐条对齐；
规则未定的部分（如越界模式、穿价比例、初始排队位置）在 `SimConfig` 里都做成了参数，不写死。

## 与 Python 结果核对的建议

用同一份快照数据，在两边都关闭逐笔映射与 50ms 展开，对比：
- 总成交量 / 主动被动成交量占比
- 各落点族出现次数（`case_count`）
- 逐笔成交序列（价格、手数、时间）

差异优先排查：延迟口径、队列初始位置、均价异常回退、越界处理。
