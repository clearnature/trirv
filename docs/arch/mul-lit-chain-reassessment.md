# W2.2-B0-2：mul-lit-chain 重评（2026-12-23，当前树 `3d4cb58`，只读）

状态：只读复核；不改 `cc/cc.c`、不加测试。证据：`cc/cc.c` 21,915 行 / sha16 `b28453f47c9c14ab`；
`tmp/w24/b0_w38_survey.json`（全表 2401 函数）；宿主现场探针 `tmp/w24/mulprobe.c`（`build_host_cc` 现建，见下）。

## 1. 现状：准入层已经不再按链长拒收

- `hir_expr_tree`（`cc/cc.c:13642`）对 `N_BIN '*'` 仅保留 `num_fits_ll(nm)`（`cc/cc.c:13866`），
  **没有** `mul_chain_cost(c)<=12` 的准入拒绝；`DEF-HIR-STALE-01` ④ 已撤 0/±1、双字面量、cost>12
  三道设计性回退；`tests/hir_dual.py` 的 `mul_lit_*`（含 `mul_lit_one_fallback`、`mul_lit_chain_fallback`、
  `mul_lit_expr_side`）全部登记启用（True），本次重跑 `hir_dual` **1144/0**。
- `mul_chain_cost`（`cc/cc.c:10451`）现在只是**代码生成策略**：legacy `eval_bin`（`cc/cc.c:11647`，成本分支
  11696）、`eval_store`（11955 / 12053）与 HIR `hr_emit_compound_raw`（15046 / 15186）、`hr_emit_expr`
  （15596 / 15974）在同样的 `num_fits_ll + 非浮点 + c∉{0,1,-1} + cost<=12` 条件下选「加法链强度削减」，
  否则两路都走通用 `MUL`；不影响是否进入 HIR 路径。

## 2. legacy vs IR 生成代码实测（当前树）

- 宿主 `build_host_cc()` 编译 `int f(int x){ return x * 100; }`、`int h(int x){ return x * 1000 + x * 4097; }`：
  `TRV_HIR_EXPR=1` + `TRV_HIR_EXPR_STATS=1` 得 `HIRFN f 1` / `HIRFN h 1` / `HIRFN main 1`；
  `TRV_HIR_EXPR=0` 得三函数 `HIRFN 0`（旧路径）；两模式产出的 `.trvo` **逐字节相同**（624 B）。
- 全表核对：`tools/hir_fallback_survey.py --sites --out tmp/w24/b0_w38_survey.json` 的 119 个回退函数中
  **没有** `bin:mul-lit-chain` 类拒绝；`x1_preflight` 513/513（`x1_fallback_classify` 的旧阈值标签属 S3 前口径，
  不再产生当前回退）。
- 结论与旧 B0（`ee82401`）一致：legacy 与 IR 在 `<=12` 策略上同条件选路，IR 不引入额外回退；不能通过
  「恢复设计性回退」让 IR 更紧凑，也没有 legacy 独有优势。

## 3. 裁决

**MULLIT 关闭**：不立独立 RFC，不重新引入 `bin:mul-lit-chain` 设计性回退；`mul_chain_cost<=12` 作为
双轨一致的代码生成策略保留。**S25 mul-lit-chain 取消**；W2.2 S18–S25 不再以它作为阻塞项。
