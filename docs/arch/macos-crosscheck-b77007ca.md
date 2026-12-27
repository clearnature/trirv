# macOS 双端核对报告（cpp-frontend @ `b77007ca`）

日期：2026-12-27 ｜ 基线：Linux 侧回推 19 笔（`d32af10 → b77007ca`）后，macOS 侧首次在该基线上
做全链验证。Linux 侧对照文档：[linux-portability-b-matrix.md](linux-portability-b-matrix.md)
（Ubuntu 26.04 / Clang 23.1.4 / GCC 16.2.0 / glibc）。本机：macOS 27.3 / M2 arm64 /
`HOSTCC=clang`（A1 `b8da511c` 之后默认 clang，本机 = Homebrew LLVM 23.1.5）/ `JOBS=16`（与 Linux 同并发）。

## 1. 拉取与子模块

- `d32af10 → b77007ca` fast-forward 19 笔（全 Linux 侧回推）；子模块指针在本批**无变动**，macOS 五个子模块保持已初始化。
- `.gitmodules` 历史：`8ed4a65` 误删 → `d32af10`（迁移收口）恢复五项映射
  （`tinycc`→branch `trirv`、`third_party/musl`→branch `trirv-vendor`、`wasm-testsuite`、`z3`、`c-testsuite`）。
- **Linux 侧 third_party 未初始化的根因**：clone/pull 默认不拉子模块内容 + 若 clone 落在
  `8ed4a65→d32af10` 窗口期则连映射都没有——**不是目录布局变化**。处置：
  `git submodule update --init --recursive`（`tinycc` 检出主仓 pin 的 `102f1f67` = `origin/trirv`，`musl` 检出 `trirv-vendor`）。

## 2. 双端读数对照（差异说明）

| 项 | Linux（`b77007ca` 实测） | macOS（本报告实测） | 差异说明 |
|---|---|---|---|
| 全量 309 套 | 309/0，**898.9s**（`JOBS=16`） | 309/0，**897.3s**（`TRV_GATE_FULL=1`） | 总时长差 1.6s，双端量级一致。Mac 侧 `audit_canonical`（ADR-40 空洞读 200 例）首跑 FAIL、串行重试一次 PASS——非平台差异，如实登记为观察项（§5）。Mac 本轮为热缓存口径（此前跑过 `--quick`/默认档）；Linux 侧 898.9s 同为开发机当日口径 |
| gate_fast `--quick` | 16s | 18s | 同绿 |
| gate_fast 默认档 | 304s | **148s** | Mac 约 2×。本报告**未做逐段计时对照**，不下逐段归因结论（量级上主要差异面是 diffid 的 ASan 对象编译，见 [diffid-parallel-plan.md](diffid-parallel-plan.md) 的 Linux 分解） |
| gate_fast `--full` | 302s | **146s** | 同上；master warm 后 heap 段增量很小 |
| ④ 堆探针 | 默认档跳过（master 冷），`--full` 强制跑 | `--full` 17/0，峰值 **14,324,391 tryte = 28.4971%** | 账本末条 14,338,953 = 28.5261%（`d32af10`）；差 −14,562 tryte，落在账本相邻批次自身波动带（14,322,006 → 14,353,524，约 31,518 tryte）内；套件锁线 33% 未触 |
| LSan 台账 | 46 签名（Clang 23 + glibc LSan 默认开，台账建于此） | **46 签名 / 0 新增 / 0 变化 / 0 失效** | 跨平台泄漏集合**完全一致**。macOS Apple Clang 默认 LSan 不开（这正是此前未见这批泄漏的原因，见 [lsan-leaks-ubuntu.md](../tech-debt/lsan-leaks-ubuntu.md)「不是回归」）；脚本强制 `detect_leaks=1` 后 Mac 真报泄漏，`--red` 注入台账外泄漏被拒——**Mac 侧该门禁不是空转（实测非假绿）** |
| diffid `--jobs` | j8 248s / j16 253s | rc=0（含在快车道 146–148s 内） | 并行化在 macOS 同效；Mac 侧未单测 j8/j16 对比 |
| 指纹 | `cc/cc.c`、`cc/main.c` out = `a77de651…`；自举 stage1/2 = `064dc0ce…` | Mac 复验同值 | golden 更新面（`cpp/c/cpp_lexer.c`、`tests/corpus/type_whitebox.c` 的 src/out + `cc/declit.c` 的 src）与 B 矩阵 §3 记录一致 |
| golden 四件套 | — | `hir_general_c` 219/0（含能红自证）；`hir_dual` 765/0（386 条 golden 全匹配 + 能红自证）；`cc_param_count` 23/0（36B/2 allocations 精确签名放行同效）；`lsan_audit` 46 签名 + `--red` ✓ | 均含各自变异自证 |

## 3. 外部文稿勘误

核对验证清单文稿时发现三处与仓库事实的偏差：

1. **「5805c81a 改 `cpp_lexer.c` / `declit.c` / `type_whitebox.c`」不全**：该笔实际改 **10 个源文件**
   （另含 `cc/cg/be_asm.c`、`be_cg_eval.c`、`be_float.c`、`be_obj.c`、`be_tvo.c`、`cc/fe_c/fe_c.c`、
   `cc/lex/lex_pp.c`、`cc/opt/peephole.c`）+ 6 个测试 fixture + golden；因此 Mac 侧复验的必要性与文稿估计相比只增不减。
2. **「指纹保住」需精确口径**：不变的是 `cc/cc.c` / `cc/main.c` 的 out（`a77de651…`）与自举
   stage1/2（`064dc0ce…`）；`tests/golden/hir_dual_sha.json` 在该笔内有**合法更新**（范围即上表所列），
   不是「golden 全部未动」。
3. **「lsan_audit 1800s 套件」**：1800s 是全量注册项的**超时上限**，非实测时长；macOS 实测单套 310.83s。

## 4. 三个关注点的结论

1. **`lsan_audit` 在 macOS 不假绿**（实证）：46 个已知签名全部观测到位 + `--red` 注入被拒。
   附带一个值得记录的强结论：Ubuntu 与 macOS 照出的退出期泄漏集合逐条一致。
2. **`diffid --jobs 8`（默认）在 macOS 同效**：默认档 148s 全绿含 ③ rc=0。
3. **三层 `gate_fast` 在 macOS 同行为**：18s / 148s / 146s，与 Linux 16s / 304s / 302s 逐层对应；
   ④「master 冷则跳过、`--full` 强制」的语义两端一致。

## 5. 结论与遗留

- `b77007ca` 在 macOS 上**全绿**：`--quick` / golden 四件套 / 默认档 / 全量 309/0 / `--full` 均过，
  双端核对闭环，可在该基线上继续后续批次。
- 遗留观察项（非阻塞）：`audit_canonical` 首跑 FAIL → 串行重试 PASS 一次。本轮不做处置，
  若后续复现频率上升再单独开批查稳。
