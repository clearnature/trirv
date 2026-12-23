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
**W3.8 13 回退归属**：`tests/matrix/float.c` 的 12 个全部在 FLOAT 34 内（10 形状 + `half`/`mix_args`
两个 gate，其中 28 目标含这 12 个）；`tests/matrix/c23.c:sh_bitint_small` 1 个归 **OTHER**，不归 FLOAT。
因此 S18 的 **FLOAT 目标 = 34 − 6 complex = 28**（不是 34）；S18 全翻转后的理论回退余数是
**119 − 28 = 91**（不是 79；6 complex 仍留在回退内，另见 §3 的 OTHER/S26）。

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
应明确排除在 S18 外（保留回退/另案）。**用户 2026-12-23 确认顺序**：
`S18 FLOAT 28 → S19 AGGINIT 43 → S20 STATIC 14 → S21 STMT 9 → S22 COMPLIT 8 → S23 VOLATILE 4 →
S24 VARARG(gate) 4 → S25 INCDEC 1 → S26/并入 OTHER 13`；S25 mul-lit-chain 取消。

**五处澄清（2026-12-23 用户要求，S18 启动前落盘）**：

1. **FLOAT 净目标 = 28**：FLOAT 34 − 6 `_Complex` 分量（`sh_static_complex_scalar/nested/array`、
   `sh_bnd_static_complex_sibling/union`、`sh_bnd_local_static_complex`）= **28**；不是 34。
   W3.8 新增的 13 个回退中，`tests/matrix/float.c` 的 12 个（10 形状 + `half`/`mix_args` 两 gate）
   都计入 28 目标；`tests/matrix/c23.c:sh_bitint_small` 1 个归 OTHER，归 S26/并入。S18 后理论剩余
   **119 − 28 = 91**（不是 79）；以全表复测为准。见 §1 归属段与 RFC-M4-05。
2. **AGGINIT 43 排在 FLOAT 之后的理由**：FLOAT 单独卡住 **33/34 = 97.1%**（仅 1 个非单独），且
   `float.c` 12 个是 W3.8 新形状、RFC-M4-05 已定稿（复用既有节点、0 新节点、硬边界清晰）；
   AGGINIT 虽总数最大 43（单独 37/43 = 86.0%），但与初始化落位引擎、聚合体拷贝/声明/参数等形态
   重叠，前置探针与逐数改造成本更高。所以先做完可独立验收的 FLOAT 28，再攻最大项 AGGINIT 43。
3. **OTHER 13 不是孤儿**：13 个 = 9 个单独卡住 + 4 个与其他类重叠；逐项为 `27_compound_scalar:main`
   （`MENTIONS-LV`/`ADDR:N_COMPOUND`）、`33_bool:main`（bool `++/--`）、`93_bitint:main` 与
   `c23.c:sh_bitint_small`（`_BitInt`）、`aggregate_init:sh_compound_literal`（`ADDR:N_COMPOUND`）、
   `aggregate_init:sh_static_designated`（`BASE:struct`）、`aggregate_init:sh_bnd_static_negative_zero`
   （`TERN-FLOAT-COND`）、`declarator:sh_multi_declarators`（`ADDR-LOCAL-ARRAY`）、
   `type_qualifier` 3 个（`volatile` 赋值 `T:int@hir_assign_stmt_ok#37`）、`cc/cc.c:hv_const_ok` 与
   `cc/hir.c:hv_const_ok`（`ADDR-MEMBER-BASE`）。处理：按形态并入相邻片（`_BitInt`/bool/复合字面量等）
   或单列 **S26**，在 **Stop B 之前**完成，不得留作无主尾项；每项同样红锁先行、四道门、堆实测。
4. **S19 AGGINIT 43 单列**：最大单项（37 单独，`hir_agg_copy_rhs_ok#3` 24 + `hir_decl_stmt_ok#8` 20）；
   本片只处理聚合体初始化/拷贝形态，不混 FLOAT；依赖 S18 后重算的 B0（届时回退 91）。
5. **S25 mul-lit-chain 已取消，不重新打开**：B0-2 实测当前 119 回退中 `bin:mul-lit-chain` **0 个**；
   `mul_chain_cost<=12` 在 legacy `eval_bin`/`eval_store` 与 HIR `hr_emit_expr` 同条件选路，
   `x*100` / `x*1000+x*4097` 实测 `HIRFN=1` 且 `TRV_HIR_EXPR=0/1` 的 `.trvo` 逐字节相同（624 B）。
   它是 codegen 选路策略，不是回退阻塞；原 S25 让位给 INCDEC（现 S25 只剩 INCDEC 1 个）。

| 新序号 | 片 | 当前函数数 | 说明 / 前置 | 估净增行 | 估堆 (+行×1,940) |
|---|---|---:|---|---:|---:|
| S18 | FLOAT（RFC-M4-05 已受理，条件绑定） | **28**（34 − 6 complex；26 准入 + 2 gate；6 complex 留回退） | 需先落地 RFC-M4-05 §七三处澄清（已落）；复用 `H_CONST/H_FBIN/H_FUN/H_FCMP/H_CONV`，0 新节点；红锁 `tests/hir_float.py` 改前必红 | +180–260 | +0.35–0.50M（目标 ≤33%） |
| S19 | AGGINIT（单列，最大项；2026-12-23 目标确认） | **36 solo**（原 43 = 36 solo 真 AGGINIT + 5 COMPLIT 归 S22 + 1 `cc/cc.c:main` STATIC 归 S20 + 1 `_Complex` 边界排除） | `hir_agg_copy_rhs_ok#3` + `hir_decl_stmt_ok#8`；S19-1 逐函数确认 36/36 无设计性回退；复用 `H_S_COPY`/`H_S_STORE` 既有节点（0 新节点，RFC-M4-07 不触发）；红锁 `tests/hir_agginit.py` 改前必红；S19 后 91→55（覆盖 2351/2406=97.7%） | +80–150 | +0.16–0.29M（目标 ≤33%） |
| S20 | STATIC（原 S19 顺延） | **15**（原 14 + `cc/cc.c:main` 由 AGGINIT 重叠划入） | static 聚合体/带初值/在实参位置等；注意与 AGGINIT/COMPLIT 重叠；`main` 的 AGGINIT 阻塞留待本片 | +40–80 | +0.08–0.16M |
| S21 | STMT（原 S20 顺延） | 9（9 单独） | goto/具名标签；`H_S_GOTO`/`H_S_TAG` 节点已有，补准入/降低/发射 | +25–35 | +0.05–0.07M |
| S22 | COMPLIT（原 S21 顺延；2026-12-23 目标更新） | **13**（原 8 + 5 个复合字面量函数由 AGGINIT 重叠划入） | 复合字面量表达式、声明/实参/下标等；5 个原 AGGINIT 函数（08/27/28/29/30）全部归本片；任意表达式级聚合体临时物化若需新节点，按 S22 时评估 RFC-M4-07（不提前并入 S19） | +20–60 | +0.04–0.12M |
| S23 | VOLATILE（原 S22 顺延） | 4（2 单独） | volatile 局部/聚合体读取；`H_LOAD.quals` 已有 | +20–40 | +0.04–0.08M |
| S24 | VARARG（原 S23 顺延） | 4（全为 gate） | `cx_errorf`/`printf`/`ir_emit_line`/`lo_printf` 变参定义；需 hbase 放开变参定义 + 变参序言/va 节点镜像；不阻塞别的片 | +60–120 | +0.12–0.23M |
| S25 | INCDEC（原 S24 顺延） | 1（1 单独） | `hirl_remap_slots` 成员基址 `++/--`（`hir_incdec_lv_ok#8`）；MULLIT 取消后此序号归 INCDEC | +5–15 | +0.01–0.03M |
| S26/并入 | OTHER 残余 | 13（9 单独） | 见 §3 澄清 3；不设孤儿；Stop B 前完成，可与相邻片合并 | +30–60 | +0.06–0.12M |

**S19 目标/后续队列确认（2026-12-23 用户裁决）**：S19 目标 = **36** solo AGGINIT（S19-0/1 逐函数核对通过）；
S20 **15**（STATIC 14 + `cc/cc.c:main`）、S22 **13**（COMPLIT 8 + 5 复合字面量函数）；S24/S25 后 S26 OTHER 13，
S27 = 函数级闸门 6（4 变参定义 + 2 double 返回，需在 S24 或 S26 后专门批次处理；不混称形态类）。
S19 后预期回退 **91→55**，覆盖 **2351/2406 = 97.7%**（以实测为准）。

**S22 收口挂条（2026-12-23 用户确认）**：`tests/hir_default_gate.py` 的 C 回退探针在 S22 落地后会再次失效
（当前 S20 探针用 S22 复合字面量 `(int){7}`；S19 全量首跑曾因旧探针仍绑 S18 已改判形态而 287/288，修复见
`eecd282`）。**S22 收口时同步更新 `tests/hir_default_gate.py` 探针**：改绑永久边界
`tests/corpus/c11_c23/90_reject_complex.c:main`（`_Complex` 边界，永久回退），或换下一个未落形态；不得再选
会被后续切片翻转的形态。同时复核 `docs/arch/hir-private-conventions.md` 的永久边界说明。

**估计合计：净增约 460–800 行（中位约 630 行），按 1,940 tryte/行约 +0.89–1.55M tryte，
相对当前 15,959,997 = 31.75% 峰值约升至 33.5%–34.9%，距 48% 线余量仍 >13 点。**
（以上是估算，不是实测；每片仍按 S16 相同流程：只读盘点 → 红锁 → 实现 → 四道门 + 堆实测 → 账本 → 推送；
实测以 `selfhost_heap.py` 与 `heap_phase_probe.py` 为准，任何片堆增量超预算立即停并与 G-ALLOC-CLIFF 对齐。）

## 4. 停点与不做

- **停点 A（历史）**：B0-1/2/3 与 RFC-M4-05 起草已完成；2026-12-23 用户已批复 RFC-M4-05（§七三处澄清）并
  放行 S18，RFC-M4-06 转为阶段性计划（Phase 1/2/3）。
- **停点 B**：S18–S25 + S26/并入 OTHER 13 全部在 Stop B 前收口（含 6 个 gate）；之后按用户裁决再排
  W5.2/W5.3，不提前。
- S25 mul-lit-chain 已取消（现 S25 = INCDEC）；17 份 EH TU、W5.2/W5.3 不在本批（按 M5 决策排后）。
- 105/22 等旧口径只作历史；当前工作口径以本页 119 / 34（S18 目标 28、其余 6 complex 留回退；
  去除 W3.8 矩阵增量后的历史 106 / 22）为准。

## 5. S18 落地记录（2026-12-23；红锁与实现 `6c4ff1d`）

- **范围与结果**：RFC-M4-05 三处澄清落盘后按 28 目标实现（0 新节点；复用 `H_CONST` TF45 raw /
  `H_FBIN` / `H_FUN` / `H_FCMP` / `H_CONV`；6 个 `_Complex` 分量函数继续 HIRFN=0 留回退）。
  `tests/hir_float.py` 改前基线 **32 PASS / 28 FAIL**（B 段 28 个目标全 HIRFN=0、complex 6 个排除钉已绿），
  实现后 **60 PASS / 0 FAIL**；`--red` 两组变异 4/0（准入退回 → B 红；`H_FBIN` FMUL→FADD 值变异 → A 红）。
- **覆盖复测**：B0 旧 2401 函数中原 119 回退 → **91**（28 个目标全翻转；6 complex 留回退）；另有 5 个新编译器
  助手函数进全表扫掠（分母 2406），全表 IR **2315 / 2406 = 96.2% / 回退 91**。`hir_dual` 1144/0（8 个旧浮点回退
  对照改判启用、两轨字节相同），`hir_general_c` 237/0，`cc_matrix` 167/0，浮点专项套件（含 `cc_f2bool` 17/0、
  `cc_fcmp_emit` 39/0、`cc_float_*`/`float_*`/`guest_float_const`/`cc_fstatic_init`）全绿；`x1_preflight` 513/513、
  `routeb_golden` 20/0、`cpp_ir_dual` 2095/0、`cpp_byte_identity_wl` 2/0。
- **四道门**：`diffid` 输入 53 / 基线接受 52（拒 `declit_whitebox.c`）/ 目标对象 52 同 0 异 / 链接 4/4 / ASan·UBSan 0；
  `L3` 固定点 PASS（stage2≡stage1、电池 29/0 ×2）；`hir_dual` 1144/0；`selfhost_std_lock` 217/0（含账本）。
  L3 阶段二因源码 21,915→22,122 行（+207 行）在旧默认 60e9 步耗尽（rc=124，非固定点差异），
  实测 75e9 步固定点通过；`selfhost_l3.py`/`selfhost_heap.py`/`tools/heap_phase_probe.py` 默认步数同步为 75e9
  （运行预算调整，不是正确性门槛放宽；固定点仍要求逐字节相同）。
- **堆实测**：`selfhost_heap` 17/0 峰值 **15,969,069 / 50,266,112 = 31.77%**（较 W3.8 的 15,959,997 **+9,072 tryte**，
  +0.02 点；远低于估算 +0.35–0.50M，也低于 S18 ≤33% 硬约束与 48% 停线）；`heap_phase_probe`（`--steps 75000000000 --tag s18`）
  base 16,777,216 → 峰值 brk 32,746,240 = 15,969,024（31.77%）；parse/lower 后已到顶、release 后 maxhole 824,679；
  大请求 15 个站点 / 95 次（48 次 grow，合计 12,859,335 tryte），无新增悬崖事件；日志 `tmp/s18/phase_probe.log`。
- **下一步**：按确认顺序进入 S19 AGGINIT 43；Stop B 前完成 S18–S25 + S26/并入 OTHER 13；未启动 W5.2/W5.3。
  S18 的 `hir_dual` 8 个旧浮点回退对照改判启用均属 S18 支持面（非设计性回退），逐例判据已记入账本
  `s18_reclassified_float_fallbacks`；S19-0 只读盘点见 [`s19-agginit-recon.md`](s19-agginit-recon.md)
  （36 solo 真 AGGINIT + 5 COMPLIT 重叠 + 1 STATIC 重叠 + 1 `_Complex` 边界；等确认口径后开红锁）。

## 6. S19 落地记录（2026-12-23；红锁 `765fdf0` / 实现 `4e0910f`）

- **范围与结果**：按用户批准只做 36 个 solo 真 AGGINIT（0 新节点、0 新辅助函数；不改
  `cc/hir.h`/`cc/hir.c`、不改 HIR 文本/ABI/legacy 语义）：
  · 聚合体拷贝赋值 RHS `N_INDEX`/`N_DEREF`（`H_S_COPY` + `H_INDEX`/`H_BIN -2` 地址镜像 `addr_of`）；
  · 聚合体声明拷贝源 `N_DEREF`/`N_INDEX`（`H_S_COPY` 的 `u.slot=1` 私有声明标记：镜像 legacy
    `N_DECL` 先源后目标、无结果临时）；
  · 初始化列表叶子浮点→`_Bool`（`H_CONV TRUTH` marker=1，镜像 `gen_init_at` 后置水位）；
  · 聚合体三目声明（复用 `N_IF`/`H_BIN -1`）。
  排除保持 HIRFN=0：5 个复合字面量（另 COMPLIT，S22）、`cc/cc.c:main`（另 STATIC，S20）、
  `90_reject_complex.c:main`（`_Complex` 边界）。`tests/hir_agginit.py` 改前 **28 PASS / 45 FAIL**
  （36 目标 + 9 形态 B 段必红）→ 落地 **73 / 0**；`--red` 4/0（准入退回 B 红；`H_S_COPY` 整块长度
  置 0 A 红）。
- **覆盖复测**：全表 **2406 函数 / IR 2351 = 97.7% / 回退 55**（S18 91 − 36；36 目标全翻，0 新
  助手、分母不变）；`hir_dual` **1144/0**（`agg_assign_deref_rhs_fallback` 1 例改判启用，两轨逐字节
  相同；≤5 停止线内）、`hir_general_c` **237/0**（文件 131 / 模式0可编 117 / 两轨逐字节相同 117 /
  HIRFB 0；`cc/cc.c` 两轨字节同）、`hir_survey_tool` **20/0**（小扫掠 1389 函数 / IR 1348 / 回退 41 /
  拒绝点 21；锚点与 MIN 阈值同步）、`hir_float` 60/0、`hir_local_init` 98/0、`hir_agg_array` 77/0、
  `hir_fallback` 439/0、`cc_matrix` 167/0、`cc_type_unit` 16/0（495 项）。
- **四道门 / 实测**：`diffid` 输入 53 / 基线接受 52（拒 `declit_whitebox.c`）/ 目标文件相同 52 /
  不同 0 / 最终链接接受 4，相同 4 / 不同 0 / ASan·UBSan 0（自编译输入 1,260,137 B sha256
  `7fb5bdd11f604ab8…`）；`L3` 固定点 PASS（stage2≡stage1 + 电池 29/0×2；默认 75e9；hermetic 默认关
  未跑）；`selfhost_heap --tag s19` 17/0 峰值 **16,007,094 / 50,266,112 = 31.84%**（较 S18 +38,025 tryte /
  +0.08 点；≤33% 硬约束；解析完成 15,298,308 = 30.43%）；`heap_phase_probe --steps 75000000000 --tag s19`
  完成：**60,319,834,098 步 / 547.14 s / 110.25 MIPS**（并行三 VM 时测）/ halted=1，75e9 余量
  14,680,165,902 步（19.57%），未触 100e9 评审线；阶段 brk 峰值 32,784,310 − base 16,777,216 =
  16,007,094 = 31.84%，大请求站点 15 / 事件 96 / grew 47 / 合计 12,784,527 tryte / maxhole 710,694，
  无新增悬崖站点；`selfhost_std_lock` 217/0、`unsafe_block_lock` BASE-A2 31/0。
- **隔离全量**：worktree `tmp/routeb/step10/s19 @ eecd282`（`--jobs 4`）**288 / 288 PASS**，818.5 s，
  0 FAIL / XFAIL / XPASS / TIMEOUT / MISS（日志 `tmp/w24/s19_full2.log`；首跑 287/288 唯一失败为
  `tests/hir_default_gate.py` 的旧回退探针仍用 S18 已改判的 `member_dot_double` 形态，换为仍属 S22 边界的
  复合字面量 `(int){7}` 后重跑全绿）。全量内 `hir_agginit` 73/0、`selfhost_heap` 17/0（16,007,067）、
  `W4.1` 17/0、`L3` 固定点 PASS。
- **下一步**：按队列 S20 STATIC 15 → S21 STMT 9 → S22 COMPLIT 13 → S23 VOLATILE 4 → S24 VARARG 4 →
  S25 INCDEC 1 → S26/OTHER 13 → S27 gate 6；Stop B 前收口；不启动 W5.2/W5.3；`RFC-M4-07` 未触发。

### 6.1 S20-0 复核：55 互斥去重表（2026-12-23；`tmp/w24/s20_survey.json`）

S19 后全表 2,406 函数 / IR 2,351（97.7%）/ 回退 **55**（准入 51 + 闸门 4）。按「每个函数只登记
一个归属桶」拆开（**合计 55**；不再用任何事件可重叠的 14/13 类计数）：

| 归属桶 | 互斥函数数 | 代表函数（完整清单见 `s20-static-recon.md` §一） |
|---|---:|---|
| S20 真 static（含 `cc/cc.c:main`） | **7** | `sh_static_designated`、`sh_uchar_member`、`regname`、`tok_desc`、`lower_function_now`、`tfparse_selftest`、`main` |
| STATIC 桶内 enum-VLA（非 static，待定） | **6** | cpp/c：`ir_call`、`ir_ctor_after_new`、`ir_hoist_one`、`ir_stmt1`、`ir_emit_thunks`、`ir_emit_ctors`（`args[IR_MAXARGS]`） |
| S21 STMT | **9** | `parse_suffixes`×3、`rl_fc`、`pp_process`、`parse_decl`、`parse_decl_simple_adt`、`struct_def_semi`、`parse_program` |
| S22 COMPLIT | **9** | 6 个 corpus 复合字面量函数 + `sh_compound_literal` + `sh_static_param` + `sh_qualified_array_param` |
| S23 VOLATILE | **5** | `type_qualifier` 的 4 个 VOLATILE 事件函数 + `addv`（同一 `hir_assign_stmt_ok#37` 耦合） |
| S24 VARARG（gate） | **4** | `cx_errorf`、`printf`、`ir_emit_line`、`lo_printf` |
| S25 INCDEC | **1** | `cc/cc.c:hirl_remap_slots` |
| S26 OTHER | **7** | `33_bool`、`93_bitint`、`sh_bnd_static_negative_zero`、`sh_bitint_small`、`sh_multi_declarators`、`cc/cc.c:hv_const_ok`、`cc/hir.c:hv_const_ok` |
| S27 gate | **0** | S18 已清 2 个 double 返回 gate；现存 4 个 gate 全在 S24 |
| `_Complex` 边界 | **7** | 5 个 FLOAT complex + `sh_bnd_local_static_complex` + `90_reject_complex.c:main` |

**口径更正值**：`STATIC 14` 是 survey 形态桶，不是 14 个可独立目标——它已含 `main`（不是额外第 15
个）、含 1 个 complex 边界、含 6 个 enum 维度 VLA 误归；`COMPLIT 13` 的 5 个 AGGINIT 重叠已在 8 内，
互斥为 **9**；`VOLATILE 4` 与 `addv` 同点耦合，互斥为 **5**；`mul-lit-chain 9` 属旧 `x1_preflight`
513 函数口径（6 mul-only + test66/67/73），当前 55 里 **0** 个 `bin:mul-lit-chain` 事件，MULLIT 已
关闭、S25 取消，不计入本表。故 S20 若只做真 static（含 main）为 **7 目标（55→48，98.00%）**；若
另外立项 enum-VLA 6 才是 **13（55→42，98.25%）**——后者需单独的 parser/VLA 决策，不与 S20 混。详见
[`s20-static-recon.md`](s20-static-recon.md)（S20-0 停点）。

## 7. S20 落地记录（2026-12-23；确认 `36c8db8` / 红锁 `50a343a` / 实现 `b440153`）

- **目标口径（用户确认）**：S20 = **7 个真 static（含 `cc/cc.c:main`）**；`_Complex` 边界 1
  （`sh_bnd_local_static_complex`）永久保留；enum-VLA 6 另立 **S28** 专项；`mul-lit-chain 9` 已关闭
  不计入。7/7 全翻（HIRFN=1），无设计性回退；**0 新节点、0 新 sub、0 `cc/hir.c` 改动**。`cc/cc.c`
  22,199→22,231 行（+32），sha16 `201eca4fb54ce5f7`。`tests/hir_static.py` 改前 **13 PASS / 12 FAIL**
  → **25/0**；`--red` **6/0**（3 准入退回 + 成员偏移值变异）。
- **覆盖与回归**：全表 **2,406 函数 / IR 2,358 = 98.00% / 回退 48**（55−7；S20 桶已清零；剩余 48 =
  enum-VLA 6 + S21 9 + S22 9 + S23 5 + S24 4 + S25 1 + S26 7 + `_Complex` 7 = 48）。`hir_general_c`
  237/0（117 文件两轨字节相同 / HIRFB 0）、`hir_dual` 1144/0（0 改判）、`hir_survey_tool` 20/0
  （小扫掠 1,389 / IR 1,350 / 回退 39 / 拒绝点 20）、`hir_agginit` 72/0（`main` 排除钉移交 S20）、
  `hir_float` 60/0、`hir_local_init` 98/0、`hir_fallback` 439/0、`cc_matrix` 167/0。
- **门禁 / 实测**：`diffid` 53/基线接受 52（拒 `declit_whitebox.c`）/目标 52 同 0 异/链接 4/4/
  ASan·UBSan 0（自编译输入 1,261,837 B sha256 `b946e51a922438b6…`）；`L3` 固定点 PASS（stage2≡stage1 +
  电池 29/0×2；75e9）；`selfhost_heap --tag s20` 17/0 峰值 **16,092,270 / 50,266,112 = 32.01%**
  （+85,176 tryte / +0.17 点；≤33% 余 495,546 / 0.99 点；解析 15,605,424 = 31.05%）；`heap_phase_probe
  --steps 75000000000 --tag s20` **61,040,923,444 步 / 554.85 s / 110.01 MIPS**（并行时测）/ halted=1，
  75e9 余 13,959,076,556 步（18.61%，+1.20% vs S19），未触 100e9；阶段 brk 峰值 32,868,406 − base
  16,777,216 = 16,091,190（32.01%），大请求站点 15 / 事件 96 / grew 46 / 合计 12,558,987 tryte /
  maxhole 486,954，无新增悬崖；`selfhost_std_lock` 217/0、`unsafe_block_lock` BASE-A2 31/0。
  `main` 纳入成功，无 `add_label` 台阶，未回滚。
- **隔离全量（S20-5）**：worktree `tmp/routeb/step10/s20 @ c21edeb`（`--jobs 4`）**289/289 PASS**，990.3 s，0 FAIL/XFAIL/XPASS/TIMEOUT/MISS（日志 `tmp/w24/s20_full.log`；worktree 自举堆峰值 16,052,733 = 31.94%；主树 `--tag s20` 实测 16,092,270 = 32.01%）。
- **下一步**：S21 STMT 9（B0 9 个 `hir_tree_ok#13`；S21-0 先盘点是否更少/复合类）；S22 9；S23 5；S24 4；
  S25 1；S26 7；S28 enum-VLA 6；`_Complex` 7 永久边界；不启动 W5.2/W5.3。

## 8. S21 落地记录（2026-12-23；红锁 `c4a4b82` / 实现 `c874254`）

- **范围与结果**：STMT 9 目标（3 个 `parse_suffixes` TU 副本 + `rl_fc`/`pp_process`/`parse_decl`/
  `parse_decl_simple_adt`/`struct_def_semi`/`parse_program`）全翻（HIRFN=1）；0 新节点/0 新私有 sub/
  0 `cc/hir.c` 改动；复用既有 `H_S_GOTO`/`H_S_TAG`（标签为 `H_S_SEQ` 链叶节点 `b=NULL`，发射/结构校验
  支持可选 `b` 链）。`cc/cc.c` 22,231→22,254 行（+23），sha16 `b939a66cbc9d2b8e`。`tests/hir_stmt.py`
  改前 **11 PASS / 17 FAIL** → 落地 **28/0**；`--red` **6/0**（准入/降低 B 红 + 跳转漏发/重发 A 红）。
- **覆盖复测**：全表 **2,406 函数 / IR 2,367 = 98.4% / 回退 39**（剩余 = enum-VLA 6 + S22 COMPLIT 9 +
  S23 VOLATILE 5 + S24 VARARG 4 + S25 INCDEC 1 + S26 OTHER 7 + `_Complex` 7）；`hir_general_c` 237/0
  （131 文件 / 模式0可编 117 / 两轨逐字节相同 117 / HIRFB 0）、`hir_dual` 1144/0（0 改判）、`hir_survey_tool`
  20/0（小扫掠 1,389 / IR 1,353 / 回退 36 / 19 拒绝点；MIN 31/16）、`hir_agginit` 72/0、`hir_static` 25/0、
  `hir_float` 60/0、`hir_local_init` 98/0、`hir_agg_array` 77/0、`hir_fallback` 439/0、`cc_matrix` 167/0、
  `cc_type_unit` 16/0、`cc_vmt_param` 36/0、`hir_word_scalar` 806/0、`hir_cond_unsigned` 608/0、
  `hir_arr_2d` 120/0、`hir_str_literal` 132/0、`hir_cmpnd_bitop` 186/0、`hir_variadic_call` 157/0、
  `hir_implicit_call` 112/0、`hir_ptrarith` 273/0、`hir_char_cast` 106/0、`hir_arr_member` 96/0。
- **门禁 / 实测**：`diffid` 53/基线 52（拒 `declit_whitebox.c`）/目标 52 同 0 异/链接 4 同 4/ASan·UBSan 0
  （自编译输入 1,263,629 B sha256 `9fb9676277b0f23a…`）；`L3` 固定点 PASS（stage2≡stage1 + 电池 29/0×2；
  hermetic 未跑）；`selfhost_heap --tag s21` 17/0 峰值 **16,155,072 / 50,266,112 = 32.14%**（较 S20
  +62,802 tryte / +0.12 点；≤33% 余 432,744 / 0.86 点；解析 15,635,331 = 31.11%）；`heap_phase_probe
  --steps 75000000000 --tag s21` **61,788,234,443 步 / 564.47 s / 109.46 MIPS** / halted=1，75e9 余
  13,211,765,557 步（17.62%），较 S20 +747,310,999（+1.22%），未触 100e9；阶段 brk 峰值 32,932,252 −
  base 16,777,216 = 16,155,036（32.14%），大请求 15 / 96 / grew 43 / 合计 12,140,955 / maxhole 519,849，
  无新增悬崖；`selfhost_std_lock` 217/0、`unsafe_block_lock` BASE-A2 31/0、`test_script_paths` 18/0、
  `hir_default_gate` 13/0。
- **隔离全量（S21-5）**：worktree `tmp/routeb/step10/s21 @ d2062c2`（`--jobs 4`）**290/290 PASS**，966.1 s，
  0 FAIL/XFAIL/XPASS/TIMEOUT/MISS（日志 `tmp/w24/s21_full.log`；worktree 自举堆峰值 16,155,045；主树
  `--tag s21` 实测 16,155,072 = 32.14%）。
- **下一步**：S22 COMPLIT 9（先 S22-0 盘点；若表达式级临时物化需新 HIR 节点，按 RFC-M4-07 硬停机评估/回滚）。

## 9. S22 落地记录（2026-12-23；红锁 `b017a05` / 实现 `16a5960`）

- **范围与结果**：COMPLIT 9 目标全翻（6 corpus 复合字面量函数 + `sh_compound_literal`/`sh_static_param`/
  `sh_qualified_array_param`）；0 新 HIR 节点、不改 `cc/hir.h`/`cc/hir.c`；2 个私有编码登记
  （`H_BIN sub=-9` 复合字面量值包装、`H_S_STORE sub=6` 直接 char 数组串声明）；修复 HIR 语句间 TDN
  水位传递（嵌套串 `gen_init_at` 泄漏 vs 直接串归零的分叉）。`cc/cc.c` 22,254→22,327 行（+73），
  sha16 `f812e2b4491ac620`。`tests/hir_complit.py` 改前 **17 PASS / 19 FAIL** → 落地 **36/0**，
  `--red` **6/0**。
- **覆盖/改判**：全表 **2,406 函数 / IR 2,376 = 98.8% / 回退 30**（原 39−9；边界内联重构不新增边界外函数）；
  `hir_dual` **1144/0**，`sret_compound` 1 例改判启用（sret 返回复合字面量；1/5 上限内）；
  `hir_general_c` 237/0（131 文件 / 模式0可编 117 / 两轨逐字节相同 117 / HIRFB 0）；`hir_survey_tool`
  20/0（小扫掠 1,389 / IR 1,362 / 回退 27 / 16 拒绝点；MIN 23/13）；`hir_agginit` 67/0；`hir_default_gate`
  13/0（永久 `_Complex` 边界）；`hir_stmt` 28/0、`cc_matrix` 167/0、`hir_fallback` 439/0、`hir_static`
  25/0、`hir_float` 60/0、`hir_local_init` 98/0、`cc_type_unit` 16/0、`cc_vmt_param` 36/0、
  `hir_word_scalar` 806/0、`hir_cond_unsigned` 608/0、`hir_arr_2d` 120/0、`hir_str_literal` 132/0、
  `hir_cmpnd_bitop` 186/0。
- **门禁/实测**：`diffid` 53/基线 52（拒 `declit_whitebox.c`）/目标 52 同 0 异/链接 4/4/ASan·UBSan 0
  （自编译输入 1,271,822 B sha256 `316789d733b0592d…`）；`L3` 固定点 PASS（stage2≡stage1 + 电池
  29/0×2）；`selfhost_heap --tag s22c` 17/0 峰值 **16,219,575 / 50,266,112 = 32.27%**（较 S21 +64,503
  tryte / +0.13 点；≤33% 余 368,241 / 0.73 点；解析 15,614,307 = 31.06%）；`heap_phase_probe
  --steps 75000000000 --tag s22c` **60,751,399,054 步 / 533.49 s / 113.88 MIPS** / halted=1，75e9 余
  14,248,600,946 步（19.00%），较 S21 −1,036,835,389（−1.68%），未触 100e9；阶段 brk 峰值 32,996,755 −
  16,777,216 = 16,219,539（32.27%），大请求 15/97/grew 43/合计 12,149,226 / maxhole 605,376，无新增
  悬崖；`selfhost_std_lock` 217/0、`unsafe_block_lock` BASE-A2 31/0、`test_script_paths` 18/0。
- **隔离全量（S22-5）**：worktree `tmp/routeb/step10/s22 @ 02df835`（`--jobs 4`）**291/291 PASS**，943.9 s，
  0 FAIL/XFAIL/XPASS/TIMEOUT/MISS（日志 `tmp/w24/s22_full.log`；worktree 自举堆峰值 16,219,548；主树
  `--tag s22c` 实测 16,219,575 = 32.27%）。
- **下一步**：S23 VOLATILE 5 → S24 VARARG 4 → S25 INCDEC 1 → S26 OTHER 7 → S27 gate 0 → S28 enum-VLA 6。

## 10. S23 落地记录（2026-12-23；红锁 `408def5` / 实现 `4b40ecf`）

- **范围与结果**：VOLATILE 5（全部在 `tests/matrix/type_qualifier.c`：`sh_volatile_local`/
  `sh_volatile_struct`/`addv`/`sh_const_volatile_ptr`/`sh_volatile_agg_read`）全翻；0 新节点/0 新私有
  编码/不改 `cc/hir.h`/`cc/hir.c`/发射器；仅三处准入判据放开 volatile（decl 无初值/带初值、局部赋值），
  `cc/cc.c` 22,327 行（不变，+29 B），sha16 `eca353ad230a7e9c`。`tests/hir_volatile.py` 改前 10/14 →
  落地 24/0，`--red` 6/0。
- **覆盖/回归**：全表 **2,406 函数 / IR 2,381 = 99.0% / 回退 25**（30−5）；`hir_general_c` 237/0、
  `hir_dual` 1144/0、`hir_survey_tool` 20/0（小扫掠 1,389 / IR 1,367 / 回退 22 / 13；MIN 18/11；
  锚 #3/#5/#37 更新）、`hir_complit` 36/0、`hir_stmt` 28/0、`hir_static` 25/0、`hir_agginit` 67/0、
  `hir_default_gate` 13/0、`hir_float` 60/0、`hir_local_init` 98/0、`hir_fallback` 439/0、`cc_matrix`
  167/0、`cc_type_unit` 16/0、`cc_vmt_param` 36/0。
- **门禁/实测**：`diffid` 53/基线 52（拒 `declit_whitebox.c`）/目标 52 同 0 异/链接 4/4/ASan·UBSan 0
  （自编译输入 1,271,898 B sha256 `a2fc29bc8088ac94…`）；`L3` 固定点 PASS；`selfhost_heap --tag s23`
  17/0 峰值 **16,166,781 / 50,266,112 = 32.16%**（较 S22 −52,794 tryte / −0.11 点；≤33% 余 421,035 /
  0.84 点；解析 15,614,145 = 31.06%）；`heap_phase_probe --steps 75000000000 --tag s23`
  **60,753,092,342 步 / 543.48 s / 111.79 MIPS** / halted=1，75e9 余 14,246,907,658 步（19.00%），
  较 S22 +1,693,288 步（+0.003%），未触 100e9；阶段 brk 峰值 32,943,961 − 16,777,216 = 16,166,745
  （32.16%），大请求 15/97/grew 43/合计 12,149,298 / maxhole 552,744，无新增悬崖；`selfhost_std_lock`
  217/0、`hir_backend_purity_lock` PASS、`hir_ast_boundary_lock` 3/0、`unsafe_block_lock` 31/0、
  `test_script_paths` 18/0。
- **下一步**：S24 VARARG 4 → S25 INCDEC 1 → S26 OTHER 7 → S27 gate 0 → S28 enum-VLA 6。
- **隔离全量（S23-5）**：`tmp/routeb/step10/s23 @ 439053f`（`--jobs 4`）**292/292 PASS / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS，978.4 s**（日志 `tmp/w24/s23_full.log`；worktree 内 L3 547.06 s / 自举堆峰值 522.16 s / W4.1 516.00 s；无源码变化）。

## 11. S24 落地记录（2026-12-23；红锁 `a022a16` / 实现 `76a95bd`）

- **范围与结果**：VARARG 变参定义 4（`cc/cc.c:cx_errorf`、`cc/stdio.c:printf`、
  `cpp/c/cpp_ir_emit.c:ir_emit_line`、`cpp/c/cpp_lower_emit.c:lo_printf`）全翻；0 新 HIR 节点/0 新私有编码，
  复用既有 `H_VAARG`/`H_S_VASTART`/`H_S_VAEND`，不改 `cc/hir.h`/`cc/hir.c`；`cc/cc.c` 22,327→22,419 行
  （+92 净；+3,296 B），sha16 `299b15ff687cb650`；6 个内部辅助函数（2 准入谓词 / 2 降低 / 2 发射）；
  `tests/hir_variadic_def.py` 改前 13/14 → 落地 27/0，`--red` 7/0。
- **覆盖/回归**：全表 **2,412 函数 / IR 2,391 = 99.1% / 回退 21**（25−4；总数含 6 新 helper）；
  `hir_general_c` 237/0（HIRFB 0）、`hir_dual` 1144/0（0 改判）、`hir_survey_tool` 20/0（小扫掠
  1,389 / IR 1,370 / 回退 19 / 13；MIN 15/11；锚 #4/#10/#17/#63 更新）、`hir_variadic_call` 157/0、
  `hir_complit` 36/0、`hir_stmt` 28/0、`hir_static` 25/0、`hir_agginit` 67/0、`hir_default_gate` 13/0、
  `hir_float` 60/0、`hir_local_init` 98/0、`hir_fallback` 439/0、purity PASS、boundary 3/0。
- **门禁/实测**：`diffid` 53/52/0 + 链接 4/4 + ASan·UBSan 0（自编译输入 1,276,860 B sha256
  `251df24e0b1e4e98…`）；`L3` 固定点 PASS；`selfhost_heap --tag s24` 17/0 峰值 **16,263,333 / 50,266,112 =
  32.35%**（较 S23 +96,552 tryte / +0.19 点；≤33% 余 324,483 / 0.65 点；解析 15,644,907 = 31.1%）；
  `heap_phase_probe --steps 75000000000 --tag s24` **61,184,144,620 步 / 548.03 s / 111.64 MIPS** /
  halted=1，75e9 余 13,815,855,380 步（18.42%），较 S23 +431,052,278 步（+0.71%），未触 100e9；阶段
  brk 峰值 33,040,513 − 16,777,216 = 16,263,297（32.35%），大请求站点 16/98/grew 44/合计 12,340,170 /
  maxhole 618,534。
- **下一步**：S25 INCDEC 1（`hirl_remap_slots`）→ S26 OTHER 7 → S27 gate 0 → S28 enum-VLA 6。
- **隔离全量（S24-5）**：`tmp/routeb/step10/s24 @ d3804cf`（`--jobs 4`）**293/293 PASS / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS，955.0 s**（`tmp/w24/s24_full.log`；含 ownership 登记修复 `d3804cf`；worktree 内 L3 540.91 s / 自举堆 518.07 s / W4.1 511.52 s；无源码变化）。

## 12. S25 落地记录（2026-12-23；红锁 `24734d0`+`1f0cadd` / 实现 `3698a4b`）

- **范围与结果**：INCDEC 1（`cc/cc.c:hirl_remap_slots` 的 `n->u.slot++`）翻；阻塞仅准入
  `hir_incdec_lv_ok` 点号成员基址只认 N_VAR（site #10）；改为 `N_MEMBER` 走既有 `hir_dot_chain_ok`
  并保留原 N_VAR 局部/全局结构体校验；0 新节点/0 新私有编码/0 新函数/不改 `cc/hir.h`/`cc/hir.c`；
  `cc/cc.c` 22,419→22,421 行（+2 行；bytes 1,218,947），sha16 `2a6602a232b5ef73`；
  `tests/hir_incdec_member.py` 改前 8/9 → 落地 17/0，`--red` 4/0。
- **覆盖/回归**：全表 **2,412 函数 / IR 2,392 = 99.2% / 回退 20**（21−1）；`hir_general_c` 237/0
  （2392/2412、HIRFB 0）、`hir_dual` 1144/0（0 改判）、`hir_survey_tool` 20/0（小扫掠 1,389 /
  IR 1,370 / 回退 19 / 13；MIN 15/11 不变；锚仅 `hir_incdec_lv_ok#10` 更新）、purity PASS、
  boundary 3/0、ownership 22/0、script_paths 18/0。
- **门禁/实测**：`diffid` 53/52/0 + 链接 4/4 + ASan·UBSan 0（自编译输入 1,277,032 B sha256
  `ad83219866d0217f…`）；`L3` 固定点 PASS；`selfhost_heap --tag s25` 17/0 峰值 **16,219,107 /
  50,266,112 = 32.27%**（较 S24 −44,226 tryte / −0.09 点；≤33% 余 368,709 / 0.73 点；解析 15,646,734 =
  31.1%）；`heap_phase_probe --steps 75000000000 --tag s25` **61,192,054,849 步 / 532.70 s /
  114.87 MIPS** / halted=1，75e9 余 13,807,945,151 步（18.41%），较 S24 +7,910,229 步（+0.01%），
  未触 100e9；阶段 brk 峰值 32,996,287 − 16,777,216 = 16,219,071（32.27%），大请求站点 16/98/grew 44 /
  合计 12,340,386 / maxhole 572,481。
- **下一步**：S26 OTHER 7 → S27 gate 0 → S28 enum-VLA 6。
- **隔离全量（S25-5）**：`tmp/routeb/step10/s25 @ a17663f`（`--jobs 4`）**294/294 PASS / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS，962.2 s**（`tmp/w24/s25_full.log`；worktree 内 L3 541.31 s / 自举堆 517.96 s / W4.1 512.33 s；无源码变化）。

## 13. S26 落地记录（2026-12-23；红锁 `8706d0c`+`ae4f1d3` / 实现 `1b9bbd4`）

- **范围与结果**：OTHER 7 全翻（`33_bool.c:main`、`93_bitint.c:main`、`sh_bnd_static_negative_zero`、
  `sh_bitint_small`、`sh_multi_declarators`、`cc/cc.c:hv_const_ok`、`cc/hir.c:hv_const_ok`）；0 新 HIR
  节点/0 新私有编码/0 新函数/不改 `cc/hir.h`/`cc/hir.c`；`cc/cc.c` 22,421→22,435 行（+14 净；bytes
  1,219,823），sha16 `da11ffff46764cdb`；`tests/hir_other.py` 改前 23/22 → 落地 45/0，`--red` 10/0
  （首轮 9/1，浮点真值值变异改分支方向反转为 BNE 后全绿）。要点：`_Bool` ++/-- 准入 + H_LOCAL
  前缀 `bitint_canon_t`/`bool_canon_value`；`_BitInt` 入 `hir_scalar_word` + 成员赋值表达式值
  `bitint_canon_t`；N_IF 三元浮点真值准入 + `hr_brfalse/brtrue` 镜像 `emit_ftruth`；N_ADDR 允许
  局部数组与 N_MEMBER/union 嵌套成员基址。
- **覆盖/回归**：全表 **2,412 函数 / IR 2,399 = 99.5% / 回退 13**（20−7；剩余 `_Complex` 7 +
  enum-VLA 6）；`hir_general_c` 237/0（2399/2412、HIRFB 0）、`hir_dual` 1144/0（**1 例改判**：
  `ternary_float_cond_fallback` 改启用）、`hir_survey_tool` 20/0（小扫掠 1,389 / IR 1,376 / 回退 13 /
  6；MIN 15/11→9/4；锚 `hir_expr_tree#21/#24/#60`、`hir_incdec_lv_ok#5` 更新）；定向 `abi_lock` /
  `cc_float_convert` / `cc_compound_lit` / `cc_type_matrix` 0 FAIL；purity PASS、boundary 3/0、
  ownership 22/0。
- **门禁/实测**：`diffid` 53/52/0 + 链接 4/4 + ASan·UBSan 0（自编译输入 1,278,404 B sha256
  `77368f57907ca8c7…`）；`L3` 固定点 PASS；`selfhost_heap --tag s26` 17/0 峰值 **16,305,714 /
  50,266,112 = 32.44%**（较 S25 +86,607 tryte / +0.17 点；≤33% 余 282,103 / 0.56 点；解析 15,654,393 =
  31.1%）；`heap_phase_probe --steps 75000000000 --tag s26` **59,196,966,996 步 / 542.90 s /
  109.04 MIPS**，75e9 余 15,803,033,004 步（21.07%），较 S25 −1,995,087,853 步（−3.26%），未触
  100e9；阶段 brk 峰值 33,082,894 − 16,777,216 = 16,305,678（32.44%），大请求站点 16/98/grew 43 /
  合计 12,157,803 / maxhole 651,429。
- **下一步**：S27 gate 0 → S28 enum-VLA 6（先低风险/diffid0 评估，否则停/草案）。
- **隔离全量（S26-5）**：`tmp/routeb/step10/s26 @ 21c6da4`（`--jobs 4`）**295/295 PASS / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS，869.5 s**（`tmp/w24/s26_full.log`；首跑 `7119c8c` 1 FAIL：C++ 门禁未镜像 `_Bool` ++，`21c6da4` 修正并迁正例/DEAD 登记后重跑；worktree 内 L3 固定点 523.30 s / 自举堆峰值 502.37 s / W4.1 494.35 s；`cc/cc.c` 无变化）。

## 14. S27 gate 0 收口与 S28 enum-VLA 6 停点（2026-12-23）

- **S27（gate 0）**：残余 13 逐条核对 = `_Complex` 7 + enum-VLA 6；`gate` 桶 0（S18 清 2 个 double 返回、S24 清 4 个变参定义）；无代码改动、无新增测试，只读收口见 [`s27-gate-closure.md`](s27-gate-closure.md)。
- **S28（enum-VLA 6）**：`int args[IR_MAXARGS]`（`cpp/c/cpp_ir.h:22` 枚举常量 64）的 6 个函数被 `is_vla_decl_ahead`/`parse_vla_decl` 误标 VLA；方案 A parser 定长化会改模式 0 输出 → diffid 差异 ≠0（触冻结基线红线）；方案 B 补 VLA-HIR（`H_S_ALLOCA` 接线/块 mark/T11 校验）体量超低风险口径。按红线停手不改码，出 [`RFC-M4-07`](../rfc/RFC-M4-07-VLA与枚举常量数组边界.md) 草案（未受理，待产品裁决）。
- **最终边界**：全表 **2,412 函数 / IR 2,399 = 99.5% / 回退 13**（`_Complex` 7 + enum-VLA 6）；S28 未进入 S28-1/2/3，不以“完成”粉饰。

## 15. 复核修正、堆临界与 Day1 预告（2026-12-23，用户 4 处核账修正）

- **翻转总数修正**：S20–S26 实际翻转为 **42**（7+9+9+5+4+1+7），不是 33；连同 S18 FLOAT 28、
  S19 AGGINIT 36，S18–S26 合计 **106 = 119 − 13**，与账本逐批一致（S20–S26 42 与 `55 − 13 = 42` 一致）。
- **分母留注**：S20–S23 分母 2,406；S24 新增 6 个 helper 函数后分母 **2,406→2,412（+6）**，
  来自 `cc/cc.c` 新增 helper，**不是语料扩充/新目标**；S24 起覆盖率以 2,412 为分母。当前
  **2,399 / 2,412 = 99.5% / 回退 13**（`_Complex` 7 + enum-VLA 6；0 gate）。
- **堆已临界**：S26 自举堆峰值 **16,305,714 / 50,266,112 = 32.44%**（本轮复核口径 16,306,327，
  差 613 tryte，同属 32.44%）；33% 硬线 16,587,817，距线 **281,490–282,103 tryte（0.56 点）**；
  **小于单次 `add_label` 标签表倍增 294,912 tryte（0.59 点）**。S19→S26 平均约 1,268 tryte/行，
  约 **220 行 `cc/cc.c`** 即可能击穿 33%。**W5.2 会动 `cc/cc.c`（统一词法/预处理/诊断层，预估
  加几百行）——必须先腾堆至 ≤31%（留 ≥2 点余量）再启动 W5.2**。
- **S28 / RFC-M4-07 裁决（2026-12-23）**：方案 B（补 VLA-HIR `H_S_ALLOCA`）**否决**（堆临界，
  会直接击穿 33%；且是迁就 parser 误判，投入产出比倒挂）；方案 A（parser 常量维度 + diffid
  冻结基线迁移）**暂缓至 RFC-M4-06 Phase 2 裁决后**（若决定退役 legacy，现在迁一次冻结基线
  是重复劳作）；**当前维持 13 边界**（`_Complex` 7 + enum-VLA 6），不宣称 100%。
- **私有编码集中登记**：S19 `H_S_COPY.u.slot=1`、`H_BIN.sub=-1/-2`（F3-a-21/31 既有）、
  S22 `H_BIN.sub=-9`、`H_S_STORE.sub=6`；已在 `docs/arch/hir-private-conventions.md` 登记，并在
  `docs/arch/hir-dialect.md` §七列 W5.2/W5.3 禁止复用清单（不改 `cc/hir.h`/`cc/hir.c`，避免堆漂移）。
- **下一步（用户裁决）**：立即 Day1 文档刷新 + RFC-M4-06 Phase 2/3 只读堆释放评估
  （[`s29-phase2-heap-eval.md`](s29-phase2-heap-eval.md)）；若 Phase 2/3 可释放 ≥1.5 点（堆 ≤31%）
  则执行 Phase 2/3 删 legacy；否则做 W4.1b（atom 哈希/标签表细块）直至堆 ≤31%，再启动 W5.2。
- **Phase 2/3 只读评估结果（2026-12-23）**：只读变体 `tmp/s29_phase3_probe2`（仅 15 个纯
  legacy 函数体存根，保留 `gen_func` HIR 分派/`fsem`/`s_static`/parser）自编译峰值
  **15,537,546 / 50,266,112 = 30.91%**，相对基线 32.44% 释放 **768,168 tryte = 1.528 点**
  （数值过 ≥1.5、≤31%，距 30% 还差 458,700 tryte）；但该 15 函数是 `TRV_HIR_EXPR=0` 旧路径与
  **13 边界**的唯一后端实现，生产删除会导致 13 边界/双轨 oracle/全量门禁失败，且完整 Phase 3
  还要 parser→Typed-AST 重写（165 `expr_type_adt`/476 `Node*`）——**按硬红线不执行 Phase 2/3**。
  决定转 **W4.1b**（atom 哈希/名字表、标签序表细块；保 13 边界与 mode 0 oracle，目标 ≤31%）。

## 16. W4.1b 堆治理落地（2026-12-23）

- **实现**（`cc/cc.c` 22,435→22,502 行 / +67；bytes 1,219,823→1,223,085；sha16
  `e3f2c4e01c54d462`）：① atom 哈希槽表与名字表固定块视图（块长 3^6=729），`atom_rehash`
  增长倍数 2→1.5、负载阈值 0.7→0.8（自举 52,488→33,211 槽）；② 标签序表
  `LBL_SEQ_FN/ATOM` 固定块视图（729/块，惰性扩块），`newlbl` 已 intern 时直接复用
  `atom_name(id)` 指针（不再 `strdup` 双份）；③ RECF 视图改壳/片分离（`rec_view_new` 只分配
  指针表，`rec_view_slab` 写入时惰性分配），`rec_concat_blocks` 边拷贝边释放旧函数块，消除
  拼接期“全部新 slab 先分配、旧块后释放”的双重驻留；未改 `cc/hir.h`/`cc/hir.c`/HIR 节点/
  私有编码/产物格式/13 边界。
- **过程补充**：拼接峰前 `atom_hash_clear()`（函数/TVO/relabel 完成后、`rec_concat_blocks` 前；汇编期
  `atom_intern` 按 `CG.NATOM*4/3+1` 重建）再释放约 30 万 tryte；为修 unsafe 面锁把 5 处
  `sizeof(int*/char*/char**)` 改成等价 `sizeof(*p)`/`sizeof(**p)`（`unsafe_block_lock --red` 33/0，
  `raw_ptr_cast` 138/140、合计 351/353）。首轮隔离全量（@4774957）因此只报 BASE-A2 1 FAIL，已根修。
- **实测（`tests/selfhost_heap.py --tag s29f`，日志 `tmp/w24/s29f_heap.log`）**：17/0 PASS；
  峰值 **14,984,109 / 50,266,112 = 29.81%**（解析 14,767,236 = 29.4%；自编译 531 s）。
  较 S26 基线 16,305,714（32.44%）释放 **1,321,605 tryte / 2.63 点**；33% 线余 1,603,708 /
  3.19 点；距 30% 线余 95,725 tryte / **0.19 点**（≤30% 达标，余量很窄，W5.2 须带预算护栏）。
  中途相位（`tmp/w24/s29_w41b_phase.log`，streaming/atom 增长前）峰值在 **concat**
  （parse/lower 14,938,560 → concat 15,655,671，assembly 增量 0），故优化点在拼接双驻留与
  atom 哈希，而非 assembly 期标签哈希/表释放。
- **被否变体（G-ALLOC-CLIFF 实证）**：在 `rec_concat_blocks` 开头提前释放空的 `CG.REC_SLABS`
  （14 块，约 9.2 万 tryte）后 `--tag s29d` 峰值反升到 **15,118,155 = 30.08%**（碎片形状改变
  使后续分配更多次顶高）；按实测撤回。另 4774957 初版（s29c）29.96%、cast 清理后（s29e）30.08%
  的漂移也属形状效应，最终 s29f 29.81% 为落盘版本。
- **分母与覆盖率**：W4.1b 新增 8 个实现 helper（`atom_h_get`/`atom_h_put`/`atom_name_cell`/
  `atom_hash_clear`/`atom_table_free`/`atom_name_grow`/`lblseq_grow`/`rec_view_slab`）使全表
  分母 **2,412→2,420（+8 helper，非语料扩充/非新目标）**；`hir_general_c` 237/0：
  2,407 / 2,420 = **99.5% / 回退 13**（`_Complex` 7 + enum-VLA 6，0 新增回退）。
- **验证**：`diffid` 53/52/0 + 链接 4/4 + ASan·UBSan 0；`hir_dual` 1144/0（0 改判）、
  `hir_general_c` 237/0、`cpp_ir_dual` 2100/0；`w41b_hash_slabs --red` 10/0、
  `w41_streaming_memory --red` 5/0、`w51b_postasm_reclaim` 6/0、`cc_trvo_link` 57/0、
  `cc_relax_fixpoint` 80/0、`unsafe_block_lock --red` 33/0；L3 固定点 PASS（`tmp/w24/s29f_l3.log`）；
  `diffid` 自编译输入 1,280,467 B sha `2b9798265eb5ce64…`（`tmp/w24/s29f_diffid.log`）；明细与最终
  全量读数见 [`s29-w41b-heap-result.md`](s29-w41b-heap-result.md)。
- **下一步（2026-12-24 更新）**：字面 ≤30% 达标（29.81%），但用户裁定 W5.2 实质启动线 = **≤28%**
  （0.19 点不够）；不执行 Phase 2/3 删 legacy（Day1 只读 0.96 点且被 13 边界/oracle 阻断）；
  首选 W4.1c 分步实现（已测 OFF_CHK32+标签哈希0.75 −0.36 点；待做 atom 名块池/3-tryte 索引/
  token 段，组合估 1.76–1.96 点），每片重跑 `selfhost_heap`，达标 ≤28% 后再启动 W5.2；
  13 边界维持。

## 17. Day1 三核对补正 + 双路径只读评估（2026-12-24）

- **核对 1（atom 时序）**：`cc/cc.c` 调用点注释同字节/同行补正（sha16 `460d40a053938c44`）；
  拼接期 `rec_concat_blocks`/`hir_pass_gate`/`rec_finalize` 无 atom 查找，默认汇编期
  `add_label` 首次 `atom_intern` 按 NATOM 重建；可选 `TRV_PEEP=1` 的 peephole 重建在拼接后、
  走同一重建路径。`tests/w41b_hash_slabs.py` 增 3 条静态断言/红变异（重建公式/clear 紧邻
  concat/concat 体无 atom 哈希查找）→ `--red` 10/0。
- **核对 2（分母）**：旧 `2,399/2,412 = 99.5%` → `2,407/2,420 = 99.5%`（+8 实现 helper，
  分子分母同增，非覆盖下降；非语料扩充/新目标）。
- **核对 3（atom 1.5×/0.8）**：阈值触发放大 1.5× 后负载 <0.533 无边界抖动；自举序列
  6561→9841→14761→22141→33211，NATOM=26,372 负载 79.4%（距阈值 196 atom）。
- **只读评估**：[`s29-day1-phase23-eval.md`](s29-day1-phase23-eval.md)（Phase2/3 变体
  14,499,873 = 28.85%，−0.96 点，<2 且 13 边界/oracle 阻断→不删 legacy）；
  [`s29-day1-w41c-eval.md`](s29-day1-w41c-eval.md)（峰值在 end `write_trv2` / parse-lower
  14.766M；OFF_CHK32+标签哈希 0.75 实测 14,803,263=29.45%，−0.36 点；机会清单原子块池/
  3-tryte 索引/token 段等组合估 1.76–1.96 点；TypeCtx 早释放仅 −0.093 点；目标 ≤28% 需
  W4.1c 分步实测）。
- **验证**：`selfhost_heap --tag s29_day1_comment` 17/0 峰值 14,984,136=29.81%（+27 tryte）；
  diffid 53/52/0 + 链接 4/4 + ASan·UBSan 0；unsafe_block_lock --red 33/0；std_lock 217/0；
  L3 固定点 PASS（Day1 注释后复跑 `tmp/w24/s29_day1_l3.log`）；full_gate 前序 `ffc3be3` 296/296 PASS。

## 18. W4.1c-1/2/3 已落与统一视图只读盘点（2026-12-24）

- **已落**：W4.1c-1 `caa4442`（OFF_CHK 16→32 + 标签哈希 0.7→0.75，heap 29.81%→29.45%）；
  W4.1c-2/3 `ddb1548`（atom 名块池 8192 + 3-tryte base-243 索引，heap →**28.33%**，
  14,240,493；距 ≤28% 差 165,982/0.33 点；隔离全量 298/298 PASS 2782.6s；分母 2,420→2,423）。
  W4.1c-4 试验按统一视图决策撤回，未落盘。
- **Day1–2 只读统一视图**：[`memory-table-registry.md`](memory-table-registry.md)（表/生命周期/
  T_peak 同时 live/空洞窗口/第6行 legacy0.96；固定 W4.1b 代码哈希 **`ffc3be3`**，初版 `4774957`，
  `f4f62d7` 为文档收口非代码）、[`heap-phase-probe-trace-design.md`](heap-phase-probe-trace-design.md)
  （Phase Arena 分阶段非统一物理 arena；`(live, high_water, frag_gap)` 三元组 + 轻量 trace +
  离线重放器设计，实现在 W4.1c 后/W4.1d）、[`hir-private-conventions.md`](hir-private-conventions.md)
  原地升级为唯一权威表（生产者/消费者/边界/断言列；`cc/hir.h` 单行指向；hir_dual/cpp_ir_dual
  约束锁）。
- **归属**：S28 enum-VLA = `parser × sema` 符号表视图不一致，归 **W5.3 / Phase2 后**，不塞 W5.2。
- **决策预置**：**硬卡 28.00%**；不含 token 备选的主项不达 28%（当前 28.33%，token T_peak=0）；
  W4.1d Phase Arena/离线重放先找 0.33 点；legacy 0.963 不标「不做」，留 W5.3 清理批保险。
