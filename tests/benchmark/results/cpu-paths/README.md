# CPU 容器路径优化实验（2026-11-13）

## 方法与范围

Windows、clang-cl Release `/O2 /Ob2 /DNDEBUG`，Google Benchmark 1.9.5，20 逻辑 CPU。使用 `ui_cpu_paths_benchmark`，每个场景重复 7 次。以下采用 JSON 的 **real_time 中位数**，不用 Windows 分辨率较粗的 CPU 时间作为主要结论。基线包含此前的锚点崩溃修复，不是 Git HEAD 中仍有问题的求解器。

`Solve/N/chain` 测量实际求解器；`Index/N/chain` 测量实际索引 Rebuild；chain=0 为共同父目标，chain=1 为兄弟链。Batch/B/Q/cold 中 B 是批次数，Q 是每批四边形数，cold=0 复用 manager 并 clear，cold=1 每轮重新构造。初始化场景不计入 Solve/Index 循环。

新增入口位于 `tests/benchmark/cpu_paths_benchmark.cpp`。配置 `ENABLE_BUILD_BENCHMARKS=ON` 后构建 `ui_cpu_paths_benchmark`；运行参数可使用 `--benchmark_repetitions=7 --benchmark_report_aggregates_only=true --benchmark_out=<path> --benchmark_out_format=json`。保存的 JSON 只有聚合值，无逐轮样本，因此不能计算配对置信区间；结果表示本机微基准，不代表完整应用 FPS。

## 最终组合：baseline.json → final.json

单位 µs；收益为耗时降低比例，负数表示变慢。CV 是最终实耗时间变异系数。

| 场景 | 基线 | 最终 | 收益 | 最终 CV |
|---|---:|---:|---:|---:|
| Solve/32/0 | 23.863 | 20.445 | 14.3% | 3.3% |
| Solve/32/1 | 25.574 | 22.164 | 13.3% | 2.1% |
| Solve/2048/0 | 1473.334 | 1214.522 | 17.6% | 11.3% |
| Solve/2048/1 | 1611.328 | 1407.606 | 12.6% | 3.3% |
| Index/32/0 | 2.413 | 2.358 | 2.3% | 1.4% |
| Index/32/1 | 3.520 | 3.519 | 约 0% | 0.9% |
| Index/2048/0 | 2657.194 | 2144.393 | 19.3% | 1.1% |
| Index/2048/1 | 748.813 | 219.666 | 70.7% | 0.6% |
| Batch/1/16/0 | 0.836 | 0.852 | -1.9% | 1.5% |
| Batch/1/4096/0 | 1216.054 | 1198.015 | 1.5% | 2.2% |
| Batch/256/16/0 | 2565.740 | 2411.963 | 6.0% | 2.5% |
| Batch/1/16/1 | 0.860 | 0.853 | 0.8% | 0.7% |
| Batch/1/4096/1 | 1234.622 | 1135.061 | 8.1% | 1.1% |
| Batch/256/16/1 | 2524.446 | 2404.448 | 4.8% | 1.7% |

## 决策

1. **保留固定依赖数组**：最多 4 个目标，去重与排序保留；不改变拓扑节点集合。独立实验见 array.json。主要收益为消除每实体临时 vector 的堆分配；大场景波动较高，不承诺精确百分比。
2. **保留 root 分组直接追加**：ECS view 每个源仅出现一次，原 pushUnique 扫描多余；target 分组仍需要去重。独立实验见 root-append.json。dense.json 对应 dense 容器候选在小规模/共同父目标场景未一致胜出，已回退，继续使用 unordered_map。
3. **回退 arena 调整，保留 addRect 的范围 insert**：arena.json 的内存资源实验部分场景明显变慢。最终仍保留原单调资源生命周期，不缓存历史峰值容量。顶点/索引由逐元素 push 改为整段 insert，独立实验见 range-insert.json；最终大批次约 5–8% 收益，小场景无明确收益。没有证据支持“所有场景更快”。

PMR counters 仅统计上游分配，不等于进程内存或 vector 分配次数。稳态 monotonic arena 的增长取决于迭代历史，不能把单轮 peak 差异当作确定内存收益；最终不宣称降低内存占用。

## 正确性

- anchor-tests.json：38 项 Debug 锚点及契约测试，0 失败。
- batch-tests.json：4 项当时的 Debug 批次测试，0 失败。
- release-contract-tests.json：7 项 Release 契约/批次测试，0 失败；最终再次执行同一目标，7 项通过。
- 新增覆盖最大四个依赖、root 成员唯一、查询稳定期、批次扩容后顶点索引及跨帧清空。

本轮没有回退用户已有修改或前一轮正确性修复，没有新增容器依赖。