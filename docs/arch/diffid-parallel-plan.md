# diffid 并行化设计稿与实测

状态：**已实现并实测（2026-12-27）；2–3 分钟目标未达，下界见 §7**。日期：2026-12-26/27。基线：`0d4d428`（`origin/cpp-frontend`）。

## 1. 现状与瓶颈

`tools/diffid.py` 当前按输入串行执行：

- 输入 42 例：`self`（`cc/cc.c`）+ `tests/corpus/*.c` + `cpp/c/*.c`；基线接受 41 例
  （拒绝 `tests/corpus/declit_whitebox.c`），最终链接接受 4 例。
- 每个输入依次跑：base 对象层 → new 对象层 → ASan/UBSan 对象层 → base 链接层 →
  new 链接层 → ASan/UBSan 链接层；base 拒绝时提前跳过后续层。
- 实际运行数：对象层 42 base + 41 new + 41 asan = 124；链接层 41 base + 4 new + 4 asan = 49；
  合计 **173 次编译器调用**，其中 **45 次 ASan/UBSan**（41 对象 + 4 链接）。
- `gate_fast` 默认实测 **499s**；`--quick` 16s（跳过 diffid/heap）；heap warm 0.27s。
  因此 diffid 约 **480s**，是默认门禁的唯一大瓶颈。
- 45 次 ASan 运行全部是 LeakSanitizer 泄漏（`gate_fast` 已局部 `detect_leaks=0`）；
  泄漏另由 `tests/lsan_audit.py` 审计，不在 diffid 判定内。

## 2. 可并行阶段

| 阶段 | 当前 | 可并行性 | 说明 |
|---|---|---|---|
| 输入发现 | 42 例 | 否 | 纯 glob，毫秒级 |
| 基线重建 `build_base()` | 1 次 | 否 | 内容寻址缓存；必须在并行前完成 |
| 运行库单元 `runtime_units(new)` | 3 个 `.trvo` | 可并行但收益小 | 建议仍在并行前串行建一次，避免共享 `OUT/unit_*.trvo` 竞态 |
| 对象层（每输入 base/new/asan） | 124 次 | **是** | 输入之间完全独立；ASan 是主要耗时 |
| 链接层（每输入 base/new/asan） | 49 次 | **是** | 输入之间独立；依赖已建好的运行库单元 |
| 汇总/判定 | 1 次 | 否 | 必须在全部任务结束后按输入顺序聚合 |

**建议并行粒度**：以“输入”为任务（每个任务内部按现有顺序跑该输入的 3 个对象层 + 链接层），
而不是把 173 次调用全部打散。这样：

- 保留“base 拒绝则跳过 new/asan”的现有语义；
- 每个任务只写自己的输出目录，隔离简单；
- 汇总时按输入顺序输出，`**DIFF`/`**ASAN` 行顺序稳定。

## 3. 竞态与隔离方案

当前共享点与处置：

| 共享点 | 风险 | 处置 |
|---|---|---|
| `OUT/b.trvo`、`n.trvo`、`a.trvo`、`b.trv`、`n.trv`、`a.trv` | 并行任务互相覆盖 | 每输入独立子目录 `OUT/<idx>/`（或唯一前缀）；`run()` 只删自己的输出 |
| `OUT/unit_*.trvo` | `runtime_units()` 并发写 | 并行前串行建一次；任务只读 `-l` 路径 |
| `CACHE/diffid-base-*` | `build_base()` 并发写 | 并行前调用一次；跨进程并发仍沿用现有缓存/锁语义，本设计不改 |
| `st` 计数器 | 多线程写 | 每个任务返回结果 dict；主线程按输入顺序聚合 |
| `print` 输出 | 行交错 | 任务只返回消息列表；主线程按输入顺序打印 |
| `self` 链接行 | 只应打印一次 | 作为 `self` 任务结果的一部分，主线程打印 |
| `run()` 的 `os.remove(out)` | 共享路径竞态 | 唯一输出路径后无竞态 |
| `same()` 读取 | 共享路径竞态 | 唯一输出路径后无竞态 |
| `git` 调用（`base_files`/`build_base`） | 并发 git 子进程 | 全部在并行前完成 |
| `TRV_DIFFID_LIBS` / `TRV_DIFFID_SELF` / `--base` | 只读输入 | 并行前后均只读，安全 |
| `--expect` / `--expect-link` | 依赖最终计数 | 聚合后判定，不变 |

实现建议：

- 用 `concurrent.futures.ThreadPoolExecutor`（任务主体是外部 `subprocess.run`，线程足够；
  无需把 Python 对象跨进程序列化）。
- 新增 `--jobs N`（默认 8，环境变量 `TRV_DIFFID_JOBS` 可覆盖，范围 1..32）。
  `gate_fast` 默认传 `--jobs 8` 或设 `TRV_DIFFID_JOBS=8`；`--quick` 不跑 diffid。
- 任务函数返回 `(input_index, result_dict, messages)`；主线程按 `input_index` 排序聚合。
- 任务内异常/超时：捕获后标记该输入失败，最终按现有语义返回 2（没跑成），不打印半截汇总。
- `--jobs 1` 必须与当前串行实现输出/退出码逐行等价，作为回归基线。

## 4. 预计收益

45 次 ASan 运行是主耗时；当前 480s / 45 ≈ 10.7s/次（含 base/new 与链接层摊销）。

| 并行度 | 粗略估算 | 说明 |
|---|---|---|
| 1（现状） | 480s | 串行 |
| 8 | **90–150s** | 45/8 ≈ 6 波 ASan；base/new 与链接层并行摊薄 |
| 16 | **60–120s** | 45/16 ≈ 3 波；受 ASan 内存/CPU 与 36 线程环境限制 |

若 8 路达到 ~120s，`gate_fast` 默认 = quick 16s + diffid ~120s + heap 0.27s ≈ **2.3 分钟**，
达到 2–3 分钟目标；`--full` 同量级。`--quick` 保持 16s。全量 `ci_local.sh` 不跑 diffid，
不受影响。

**保守口径**：以上是估算，不是实测；下一批实现后必须用 `--jobs 1/8/16` 实测并记录。
若 8 路仍 >3 分钟，再评估 16 路或把默认切 `--quick`（见 §6）。

## 5. 验收判据（下一批）

1. `python3 tools/diffid.py ... --jobs 1` 与当前串行输出、退出码、`**` 行、`self` 链接行逐行一致。
2. `--jobs 8` 与 `--jobs 1` 的汇总数字一致：输入 42、基线接受 41、对象相同 41/不同 0、
   链接接受 4/相同 4/不同 0、ASan/UBSan 报错 0。
3. 不缩输入集；不关闭 ASan/UBSan；`ASAN_OPTIONS=detect_leaks=0` 仍只在 `gate_fast` 的
   diffid 单条命令 scope 内。
4. `gate_fast` 默认耗时实测并记录；目标 ≤2–3 分钟；`--quick` 仍 ≤30s；`--full` 同量级。
5. 零 `cc/` / `cpp/c/` 改动；`a77de651…` / `064dc0ce…` / 408 指纹不变。
6. `lsan_audit` 仍 PASS 46/0；`--red` 仍 PASS。

## 6. 风险与待决

- **内存/CPU**：ASan 编译器单进程内存较高；8 路在 61GiB/36 线程机器上预计可行，需实测；
  16 路可能触发内存或调度抖动。
- **跨进程并发**：本设计只并行单次 diffid 进程内的输入；两个 diffid 同时跑仍共享
  `CACHE`/`OUT` 的现有语义，不在本批扩大范围。
- **输出顺序**：必须按输入顺序聚合，避免 `gate_fast` 的 `grep '^\*\*'` 与人工阅读顺序漂移。
- **超时**：单次 `run()` 仍 600s；并行后总墙钟下降，但单任务超时语义不变。
- **默认切 `--quick`**：若下一批并行化后默认仍 >3 分钟，可考虑把默认切 `--quick`、
  完整检查走 `--full`；这是独立的一行决策，需用户批准，不与并行化捆绑。
- **不缩输入集**：红线；不得为提速删 corpus/链接层。

## 7. 实施后实测（2026-12-27）

实现：

- `tools/diffid.py` 新增 `--jobs N`（默认 8，`TRV_DIFFID_JOBS` 可覆盖，1..32）；每输入独立输出目录；
  第一波并行跑 base/new/asan 对象层 + base 链接，第二波并行跑 new/asan 链接；`--jobs 1` 保持
  inner=1 串行路径；结果按输入顺序聚合；`gate_fast` 的 diffid 调用传 `--jobs "${TRV_DIFFID_JOBS:-8}"`。
- 输入集与判定语义不变：42 例、基线接受 41、链接接受 4、ASan/UBSan 仍开、`detect_leaks=0` 仍只
  在 `gate_fast` 的 diffid 单条命令 scope 内。

输出等价：

- v1 输入级并行的 `--jobs 1` 输出与旧串行基线逐行相同；v2 `--jobs 8/16` 的 4 行输出与 v1 `--jobs 1`
  完全相同：`输入 42；基线接受 41（拒绝 declit_whitebox.c）；对象 41/0；链接 4/4/0；ASan/UBSan 0`。

实测（本机 36 线程；v1 的 j1/j8 曾与 M1 scratch 构建并发，带负载；v2 的 j8/j16 为空闲机）：

| 形态 | 耗时 | 说明 |
|---|---:|---|
| v1 `--jobs 1` | 459s | 输入级串行（带 M1 负载） |
| v1 `--jobs 8` | 401s | 仅输入间并行；self 单输入仍是长杆 |
| v2 `--jobs 8` | **248s** | 输入内第一波 4 路 + 第二波 2 路；**现行默认** |
| v2 `--jobs 16` | 253s | 无额外收益，确认 self 单输入下界 |
| `gate_fast` 默认 | **304s** | 含快速层 + build + diffid（v2 j8）+ heap warm |
| `gate_fast --full` | 302s | 同量级；heap warm |
| `gate_fast --quick` | 16s | 不跑 diffid；保持 ≤30s |

self 输入关键路径（预优化实测；**2026-12-27 ASan 优化批已消除该下界，见 §8**）：

- host base object 69s；host new object 69s；**ASan object 241s（-O1）**；ASan link 10s。
- 试 `-O2` 构建 ASan 编译器：self ASan object **229s**，仍 >180s；`--jobs 16` 对单进程 ASan object 无效。
- **下界结论**：当前 ASan 编译器 + 不缩输入集的前提下，diffid 至少受 self 的 ASan 对象 ~241s 限制；
  2–3 分钟（≤180s）目标不可达。`--jobs 8` 的 248s / `gate_fast` 304s 已较原 499s 约 1.6–2× 提速。

建议：

- 接受当前默认 ~5 分钟（仍为“提交前完整快检”）；`--quick` 16s 继续承担日常快速反馈；
  **不把默认切 `--quick`**（否则默认丢失 diffid/heap；见 §6）。
- 2–3 分钟目标另立独立优化：需改 ASan 编译器构建/运行时或重新评估 self 输入口径；不得缩 diffid
  输入集、不得关 ASan/UBSan、不得全局 `detect_leaks=0`。
- `--jobs 8` 为默认；`--jobs 16` 无收益，不建议默认提高。

## 8. ASan 优化批后实测（2026-12-27）

`cc/driver/cc_driver.c` TRVO 导出单遍索引落地（见 [asan-optimization-plan.md](asan-optimization-plan.md) §8）后：

| 项 | 优化前 | 优化后 |
|---|---:|---:|
| self ASan `.trvo` 对象 | 241–258s | **~9s**（host 77s → 4s） |
| `gate_fast` 默认 | 304s | **148s**（①–⑥ 全绿；2–3 分钟目标达成） |
| `gate_fast --quick` | 16s | 16s |

§7 的「241s 下界」已被消除；`--jobs` 默认维持 8。
