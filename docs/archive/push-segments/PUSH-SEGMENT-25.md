# 第二十五段推送记录（2026-12-17，X1-T0a `--hir` 唯一入口 + `hir_verify` 最小真实现 + T0a 楔子；G-NOT-VACUOUS `--red` 锚点修复）

本段从第二十四段之后的远端头 `b6c0e62` 起，推出 X1-T0a（RFC-M4-02 首批：M4 生产者 + M3 消费者同批）
与既有缺陷 `tests/cc_hir_verify_lock.py --red` D 变异锚点假绿的独立修复。**推送后只修不回滚。**

## 一、边界

| 项 | 值 |
|---|---|
| 起点（远端头 `b6c0e62`，第二十四段回填 + RFC-M4-02 复审受理） | `b6c0e62` |
| 代码终点 | `2eded27`（X1-T0a `4eb4f94` + D `--red` 修复 `2eded27`；`cc/cc.c` 18,861 行 / sha16 `958023a287696548`；`cc/hir.c` 444 行；`cpp/c/cpp_ir_emit.c` 118 行） |
| 提交数 | 2 笔（`b6c0e62..2eded27`）+ 本回填笔 1 笔 |

## 二、提交清单

| 提交 | 主题 |
|---|---|
| `4eb4f94` | X1-T0a: --hir 唯一入口 + hir_verify 最小真实现 + T0a 楔子 (RFC-M4-02) |
| `2eded27` | fix: cc_hir_verify_lock --red D mutation anchor was vacuous (G-NOT-VACUOUS) |
| 本回填笔 | docs: record push segment 25（含全量门禁重生成的 `cpp/c/SELFHOST-GAP-MATRIX.md` 与行数口径核正） |

## 三、本段关键数字

- **X1-T0a**（`4eb4f94`，RFC-M4-02 首批，生产者 M4 + 消费者 M3 同一提交）：
  - 生产者：`cpp/c/cpp_ir_emit.c`（新，118 行；`TRV_CPP_IR=1` 时由 `tricpp` 调用，写规范文本 `HIR 1`；
    楔子 `test48_div_zero` 的 main 体 = `int` 局部 ← 非负整数字面量 + `return` 二元表达式，操作数限
    非负字面量或该局部、运算符 `+ - * / %`；其余形态非零拒绝、不写 `.c` 也不写 `.hir`，禁止静默回退）；
    `cpp/c/tricpp.c`（+2）/ `cpp/c/cpp_lower.h`（+1）开关接线，缺省 0 保持 C 文本路径不变。
  - 消费者：`cc/cc.c`（`--hir` 唯一入口；`hirl_boot` 逐行解析 `HIR 1`、校验节点次序/槽界、调
    `hir_verify`、打印 `HIRCONS fns=1 nodes=8`；`gen_func_hir` 复用 `pp_set`/寄存器池/帧布局/序言尾声
    与既有 `hr_emit_expr`；+361/-1）+ `cc/hir.c`（`hir_verify` 最小真实现 T1–T5/T9/T10，返回违规条数
    而非 `-1`；+172/-4）。
  - 构建列：`cc/hir.c` 链进 `tricpp`（`tests/_build_cache.py` `SHARED_SRCS`、`tests/selfhost_build.py`、
    `tests/selfhost_l2_tcc.py`、`tools/gate_diff.sh`、`tests/cpp_byvalue_guard.py`）。
  - 测试：`tests/cpp_ir_dual.py` 19/0（两轨 `.trv` 逐字节相同 + `CPPIR`/`HIRCONS` 防真空断言 +
    mode 0 无 `CPPIR` / mode 1 不写 `.c` + 5 类负例 + 变异红）；`cc_hir_verify_lock` G 组（verify 33/0）。
  - 回归：`hir_dual` 829/0；`x1_preflight` 491/513 = 95.7%（无回归）；diffid 目标层 49/49 + 链接 4/4 +
    ASan/UBSan 0；L3 stage1/2 各 29/0 + 固定点 PASS；`std_lock` 215/0；spec 14/0、ownership 22/0；
    `selfhost_build` PASS；`routeb_golden` 20/0。未扩 `HirStmtOp`、未新增构造器函数符号。
- **RFC-M4-02 条件 4 修订**（`4eb4f94` 同批入文档）：原「首批增量 ≤200k tryte」与 §五
  「300–600 行 × 720–1,940 = +0.43M…+1.16M」自相矛盾 → 改为「`净增源码行 × 1,940 tryte/行` 估算上界；
  实测不得超上界 × 1.2（超 = 非线性隐性成本，停下按 G-ALLOC-CLIFF 排查）；且绝对峰值 ≤48.5%」，
  红线 48.5/49/50 不动；`docs/arch/x1-t0-plan.md` §五 加注原 ≤200k 作废。
- **堆**：峰值 **22,162,347 = 44.09%**（片前 21,518,982 = 42.81%，Δ **+643,365** = 1.28 点）；
  49% 暂停带余量 2,468,047，50% 红线余量 2,970,709，48.5% 余量 2,216,717；`heap_phase_probe.py`：
  大请求站点 18 个（上一轮 19，无新增 `grew_n>0` 站点）、事件 114 次、brk 增长 69 次 → 源码行量
  线性成本，非 G-ALLOC-CLIFF 悬崖；自举 16/0。
- **行数口径核正（回填时实测 `git diff --numstat b6c0e62..2eded27`）**：源码净增 **649 行**
  （654 增 / 5 删：`cc/cc.c` 361/1、`cc/hir.c` 172/4、`cpp/c/cpp_ir_emit.c` 118/0、`cpp/c/cpp_lower.h` 1/0、
  `cpp/c/tricpp.c` 2/0）。此前正文写的 538 = 消费侧 `cc.c+hir.c` 增删合计（362+176）、528 = 消费侧净增
  （360+168）、538/1,196 与 528/1,218 是两个口径的 tryte/行。统一按**总源码净增 649 行**：
  Δ/649 = **991 tryte/行**；条件 4 上界 649 × 1,940 = 1,259,060 × 1.2 = **1,510,872** ≥ 643,365（即使取
  最窄消费侧净 528：528 × 1,940 × 1.2 = 1,229,184 ≥ 643,365）；绝对峰值 44.09% ≤48.5%。三种口径均通过。
- **G-NOT-VACUOUS `--red` D 锚点失效修复**（`2eded27`，独立成笔不混 X1-T0a）：原 D 层 1 红自证只把
  `if(ts==TY_SRC_NONE) why=` 改成 `if(0) why=`，但 ts=0 仍被 `ts<sp->ts_lo`（`TS_OK_LO=TY_SRC_ADT=1`）
  兜住 → 变异未生效、层 1 自检仍 25/25 过，clean `b6c0e62` 上 `--red` 41 PASS / 1 FAIL（假绿潜伏）。
  修法：D 变异同时关两道守卫（NONE 分支 + `TS_OK_LO` → `TY_SRC_NONE`），并加「锚在当前源码恰 1 处 /
  变异体与工作树不同」两条生效断言（D 层 2 帧下界同理加锚计数与生效断言）；双关后
  `HIR_L1_SELFTEST` **19/25 FAIL**，`--red` **50 PASS / 0 FAIL**。`docs/hard-gates.md` G-NOT-VACUOUS
  补充「--red 三核：变异真生效（变异体≠工作树、噪声不能是静默 no-op）/ 命中被判条件 / 单关一道守卫不算生效」。
- **文档产物**：全量门禁 `tests/selfhost_compile.py` 重生成 `cpp/c/SELFHOST-GAP-MATRIX.md`——新增
  `cpp_ir_emit.c | LINK | link error: undefined reference to 'strcmp' (in ir_streq)` 行，合计
  语法/代码面 44 → **45 / RED 0**；随本回填笔入库。

## 四、推送结果

| 项 | 值 |
|---|---|
| pre-push 全量 | **242 套，896.7s：PASS 242 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0**（日志 `tmp/x1t0a_push.log`；新增 `cpp_ir_dual` 使 241 → 242） |
| 远端更新 | `b6c0e62..2eded27  cpp-frontend -> cpp-frontend` |
| 推送后状态 | 远端与本地齐平于 `2eded27`；本页回填笔在推送后追加，docs-only 跳过门禁后推 |
| 回填时点 | 2026-12-17；`selfhost_compile` 产物 `cpp/c/SELFHOST-GAP-MATRIX.md`（45 / RED 0）与本页、账本第 203 条、线程/看板/合同/plan 指针同笔 |
