# W2.2 剩余回退 B0：非早退重算 + mul-lit 重评 + S18–S25 重排（2026-12-23）

状态：只读盘点（不改 `cc/cc.c`、不加测试）。基线 `HEAD 3d4cb58`，`cc/cc.c` 21,915 行 / sha16
`b28453f47c9c14ab`。采集：`python3 tools/hir_fallback_survey.py --sites --out tmp/w24/b0_w38_survey.json`
（日志 `tmp/w24/b0_w38_survey.log`；工具 2401 函数、源码指纹 `54821ee9a6ad581a`、裁决不一致 0）。
**口径**：按仓库现有探针的非早退口径（`EXHAUST` 把块/if/while/for/switch 子检查逐个走完，
同一函数记录全部事件；同一表达式实例内仍按判据短序记首处，见 `m3-hir-fallback-survey.md` §十三）。

## 1. B0-1：当前回退分布（非早退，全部事件）

**总数**：函数 **2401**，IR 路径 **2282（95.0%）**，回退 **119** = 准入拒绝 **113** + 函数级闸门 **6**
（4 个变参定义 + `tests/matrix/float.c:half` / `mix_args` 两个 `double` 返回）；模式 0 不可编文件 14。

**与用户口径 105 的差异**：105 是 S17（`c283d0a`）快照；旧 B0（`ee82401`，62620eb）为 106；
当前全表多出 W3.8 新增矩阵的 48 个函数（196 - 148）与其中 **13 个回退**（`tests/matrix/float.c` 12 +
`tests/matrix/c23.c:sh_bitint_small` 1）：2401 - 60 = 2341 函数 / **2282 - 47 = 2235 IR / 119 - 13 = 106 回退**
（旧 106 函数集合无退化）。**排除 W3.8 矩阵增量后仍不是 105，而是 106。**

按组（回退 119）：`tests/corpus` 18、`tests/matrix` 48（旧 35 + 新 13）、`cc/*.c` 34、`cpp/c/*.c` 19。

| 形态类 | 任何事件命中 | 首阻塞 | 单独卡住 | 单独% | corpus / matrix / cc / cpp |
|---|---:|---:|---:|---:|---|
| AGGINIT | 43 | 43 | 37 | 86.0% | 12 / 2 / 18 / 11 |
| FLOAT | 34 | 34 | 33 | 97.1% | 2 / 32 / 0 / 0 |
| STATIC | 14 | 11 | 11 | 78.6% | 0 / 3 / 5 / 6 |
| OTHER | 13 | 12 | 9 | 69.2% | 3 / 8 / 2 / 0 |
| STMT | 9 | 9 | 9 | 100.0% | 1 / 1 / 7 / 0 |
| COMPLIT | 8 | 3 | 3 | 37.5% | 6 / 2 / 0 / 0 |
| VOLATILE | 4 | 2 | 2 | 50.0% | 0 / 4 / 0 / 0 |
| VARARG（闸门） | 4 | 4 | 4 | 100.0% | 0 / 0 / 2 / 2 |
| INCDEC | 1 | 1 | 1 | 100.0% | 0 / 0 / 1 / 0 |

（“任何事件命中”与“首阻塞”不同即非首条拦截：例如 STATIC 14/11、VOLATILE 4/2、
OTHER 13/12；多类可重叠，故合计大于 119。）闸门拒绝细分：`VARARG:函数本身是变参定义` 4；
`FLOAT:返回类型 double` 2。

**全部拒绝点（逐函数事件表，非只取第一条）**：113 个准入回退函数共记录 **358 条站点事件**、
去重后 **179 个 (函数,拒绝点) 对**；不同拒绝点数分布：68 函数 1 个、32 函数 2 个、5 函数 3 个、
8 函数 4 个（**45/113 有多于 1 个不同拒绝点**，最多 4 个）；原始事件最多 22 条/函数。
逐点 Top（出现函数数）：`hir_agg_copy_rhs_ok#3` 24、`hir_decl_stmt_ok#8` 20、`hir_decl_stmt_ok#9` 19、
`hir_expr_tree#8` 14、`hir_expr_tree#15` 13、`hir_call_fast_ok#12` 11、`hir_tree_ok#13` 9、
`hir_decl_stmt_ok#2` 9、`hir_expr_tree#63` 8、`hir_leaf_ok#2` 6、`hir_expr_tree#39` 6。
FLOAT 34 = 旧 22 + 新 `float.c` 12（含 2 gate）；旧 22 里 6 个是 `tests/matrix/aggregate_init.c`
的 `_Complex` 分量转 int（`expr_has_cx_part` 排除，不能在 S18 当作 TF45 直接放行）。

**贪心边际（上限，来自当前采集）**：AGGINIT +37 → FLOAT +31 → STATIC +13 → OTHER +10 → STMT +9 →
COMPLIT +8 → VOLATILE +4 → INCDEC +1（累计 113 = 准入拒绝总数；闸门 6 另计）。
**是否仍偏高**：模型是「一类全放行」排序值，不是承诺；历史实测 S1 模型 480/实测 386（高 24%）、
S2 76/76、S3/S4 模型偏低（+2%/+7%），因为首阻塞会掩盖同表达式后续阻塞，而多类重叠又会摊薄。
当前 45/113 函数有多个不同拒绝点，故必须逐片真变体实测，不能把 +37/+31 等当落地目标。

## 2. B0-2：mul-lit-chain 重评

见 [`mul-lit-chain-reassessment.md`](mul-lit-chain-reassessment.md)（≤50 行，当前树重测）：
当前 119 回退中 **0 个** `bin:mul-lit-chain`；`hir_expr_tree#67` 只剩 `num_fits_ll`（`cc/cc.c:13866`），
`mul_chain_cost<=12` 在 legacy `eval_bin`/`eval_store` 与 HIR `hr_emit_expr` 同条件选路；
`x*100` / `x*1000+x*4097` 实测 `HIRFN=1` 且 `TRV_HIR_EXPR=0/1` 的 `.trvo` 逐字节相同（624 B）。
**结论：MULLIT 关闭，S25 mul-lit-chain 取消**；不重新打开设计性回退，不再作为阻塞项。

## 3. B0-3：S18–S25 重排（按 B0-1 实测）

原计划只列 FLOAT/STATIC/STMT/COMPLIT/VOLATILE/VARARG/INCDEC/MULLIT，**漏了 AGGINIT 43（37 单独）
与 OTHER 13（9 单独）**；且 FLOAT 34 是当前全表数（旧 22 口径已过时），其中 6 个 `_Complex` 分量函数
应明确排除在 S18 外（保留回退/另案）。重排建议（顺序按“可独立成片 + 边际/成本”）：

| 新序号 | 片 | 当前函数数 | 说明 / 前置 | 估净增行 | 估堆 (+行×1,940) |
|---|---|---:|---|---:|---:|
| S18 | FLOAT（RFC-M4-05 批准后） | 34（32 准入 + 2 gate；非 complex 目标 28，complex 6 留回退） | 需先批 `docs/rfc/rfc-m4-05-float-ir.md`；可拆 S18a 准入/降低、S18b 发射/搬运槽；先红锁 `tests/hir_float.py` | +180–260 | +0.35–0.50M |
| S19 | AGGINIT（新增，原表漏列） | 43（37 单独） | 最大单项；`hir_agg_copy_rhs_ok#3` 24 + `hir_decl_stmt_ok#8` 20；镜像初始化落位引擎，含 `H_S_COPY`/`H_S_STORE` 既有节点 | +80–150 | +0.16–0.29M |
| S20 | STATIC（原 S19 顺延） | 14（11 单独） | static 聚合体/带初值/在实参位置等；注意与 AGGINIT/COMPLIT 重叠 | +40–80 | +0.08–0.16M |
| S21 | STMT（原 S20 顺延） | 9（9 单独） | goto/具名标签；`H_S_GOTO`/`H_S_TAG` 节点已有，补准入/降低/发射 | +25–35 | +0.05–0.07M |
| S22 | COMPLIT（原 S21 顺延） | 8（3 单独） | 复合字面量表达式、声明/实参/下标等；与 AGGINIT 重叠 4 | +20–40 | +0.04–0.08M |
| S23 | VOLATILE（原 S22 顺延） | 4（2 单独） | volatile 局部/聚合体读取；`H_LOAD.quals` 已有 | +20–40 | +0.04–0.08M |
| S24 | VARARG（原 S23 顺延） | 4（全为 gate） | `cx_errorf`/`printf`/`ir_emit_line`/`lo_printf` 变参定义；需 hbase 放开变参定义 + 变参序言/va 节点镜像；不阻塞别的片 | +60–120 | +0.12–0.23M |
| S25 | INCDEC（原 S24 顺延） | 1（1 单独） | `hirl_remap_slots` 成员基址 `++/--`（`hir_incdec_lv_ok#8`） | +5–15 | +0.01–0.03M |
| S26/并入 | OTHER 残余 | 13（9 单独） | bitint 4、`ADDR:N_COMPOUND` 2、`ADDR-MEMBER-BASE` 2、volatile/复合字面量残项等；建议与相邻片合并或单列小批 | +30–60 | +0.06–0.12M |

**估计合计：净增约 460–800 行（中位约 630 行），按 1,940 tryte/行约 +0.89–1.55M tryte，
相对当前 15,959,997 = 31.75% 峰值约升至 33.5%–34.9%，距 48% 线余量仍 >13 点。**
（以上是估算，不是实测；每片仍按 S16 相同流程：只读盘点 → 红锁 → 实现 → 四道门 + 堆实测 → 账本 → 推送；
实测以 `selfhost_heap.py` 与 `heap_phase_probe.py` 为准，任何片堆增量超预算立即停并与 G-ALLOC-CLIFF 对齐。）

## 4. 停点与不做

- **停点 A**：B0-1/2/3 与 RFC-M4-05 起草完成；S18 实现须等用户批准 RFC 后再开，不先动 `cc/cc.c`。
- S25 mul-lit-chain 已取消；17 份 EH TU、W5.2/W5.3 不在本批（按 M5 决策排后）。
- 105/22 等旧口径只作历史；当前工作口径以本页 119 / 34（及去除 W3.8 矩阵增量后的 106 / 22）为准。
