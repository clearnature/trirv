# W2.2-B0 回退分布重算 + mul-lit-chain 重评（2026-12-22，只读）

状态：只读；不改 `cc/cc.c`、不加测试。探针 `python3 tools/hir_fallback_survey.py --sites
--out tmp/w24/b0_current_survey.json`（HEAD `62620eb`；`cc/cc.c` 21,880 行 / sha16
`9aaa59760007124b`）；采集 JSON 与日志在 `tmp/w24/b0_current_survey.json/.log`。

## 1. 当前 106 回退分布（重算）

函数 **2,341**，IR 路径 **2,235（95.5%）**，回退 **106** = 准入拒绝 102 + 函数级闸门 4（四个变参定义：
`cc/cc.c:cx_errorf`、`cc/stdio.c:printf`、`cpp/c/cpp_ir_emit.c:ir_emit_line`、
`cpp/c/cpp_lower_emit.c:lo_printf`）；模式 0 不可编文件 14，裁决不一致 0。

按组：`tests/corpus` 18、`tests/matrix` 35、`cc/*.c` 34、`cpp/c/*.c` 19。

| 形态类 | 合计 | 单独 | 单独% | corpus | matrix | cc/*.c | cpp/c/*.c |
|---|---:|---:|---:|---:|---:|---:|---:|
| AGGINIT | 43 | 37 | 86.0% | 12 | 2 | 18 | 11 |
| FLOAT | 22 | 21 | 95.5% | 2 | 20 | 0 | 0 |
| STATIC | 14 | 11 | 78.6% | 0 | 3 | 5 | 6 |
| OTHER | 12 | 8 | 66.7% | 3 | 7 | 2 | 0 |
| STMT | 9 | 9 | 100.0% | 1 | 1 | 7 | 0 |
| COMPLIT | 8 | 3 | 37.5% | 6 | 2 | 0 | 0 |
| VOLATILE | 4 | 2 | 50.0% | 0 | 4 | 0 | 0 |
| VARARG（闸门） | 4 | 4 | 100.0% | 0 | 0 | 2 | 2 |
| INCDEC | 1 | 1 | 100.0% | 0 | 0 | 1 | 0 |

（多类标签可重叠，故分类合计 > 106；OTHER 细分主要为 `T:int@hir_assign_stmt_ok#37` 3、
`ADDR:N_COMPOUND` 2、`ADDR-MEMBER-BASE` 2 等。）

**与文档 105 的差异**：`105` 是 S17（`c283d0a`）快照；W2.4-F4（`b9e4c92`）新增 `hv_const_ok`
（`cc/hir.c` 与 unity `cc/cc.c` 各计 1 个回退）使旧 B0 采集为 107（`tmp/w24/b0_survey.json` 另含
已退役的 `emitf`）；W2.4-3c 退役 `emitf` 后当前 107−1 = **106**。既有 102 个准入拒绝集合无退化。

## 2. mul-lit-chain 重评

- `hir_expr_tree`（`cc/cc.c:13624`）对 `N_BIN '*'` 仅保留 `num_fits_ll`（防 `(long long)` 截断误触削减），
  **没有** `mul_chain_cost(c)<=12` 的准入拒绝；`DEF-HIR-STALE-01` ④ 已撤 0/±1、双字面量、cost>12 三道
  设计性回退，`tests/hir_dual.py:682–687` 的 `mul_lit_one_fallback` / `mul_lit_chain_fallback` /
  `mul_lit_expr_side` 均登记为启用（True）。
- `mul_chain_cost(c)<=12` 现在只是**代码生成策略**：legacy `eval_bin`/`eval_store` 与 HIR `hr_emit_expr`
  （`cc/cc.c:15168`、`15956` 等）同条件在「加法链强度削减 / 通用 MUL」间选路，不影响是否走 IR。
- 实测（宿主构建 trirv_cc，`TRV_HIR_EXPR_STATS=1`）：`x*100`、`x*1000`、`x*4097`、`x*0`、`x*1`、
  `(2+3)*4`、`x*=100` 的 `HIRFN f/main` 全为 1；VM 退出码与手算一致（300/3000/12291 的 8 位视图
  44/184/3，0/3/20/300 对应值一致）。
- 当前 106 回退中没有 `bin:mul-lit-chain` 一类；`tools/x1_fallback_classify.py` 的旧阈值标签属 S3 前
  口径，当前 `x1_preflight` 513/513=100%／0 回退下不触发（如清理工具另立只读笔）。
- **结论：MULLIT 关闭**——不立独立 RFC，不重新打开设计性回退；`<=12` 作为双轨一致的代码生成策略保留；
  后续 W2.2 S18–S25 不再以 mul-lit-chain 为阻塞项。
