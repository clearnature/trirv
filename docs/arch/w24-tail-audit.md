# W2.4 M3 尾账盘点（2026-12-22）

> 用户 2026-12-22 点名的 `w24-removal-inventory.md` 确认版见 [`w24-removal-inventory.md`](w24-removal-inventory.md)（以本页为源，含 1b/1c/3a/3b/3c/⑤/⑥ 已完成状态核对）。

基线：`cc/cc.c` 21,501 行 / 1,173,094 字节 / sha16 `b984d2260397f650`（W2.3 默认开闸 `e4fa42c` +
W4.1 堆修 `3789331`）；`cc/hir.c` 含 W2.4-F4。盘点为只读，不改源码。

## 已完成子项

- **F4 类型关口**：`cc/hir.c` 实现 T6/T7/T8/T12；红锁 `tests/cc_hir_f4_lock.py` 25/0（`a919c89` /
  `b9e4c92`）；`cpp_ir_dual` 2057/0、`cpp_ir_gate_negative` 110/0（XFAIL 1）、`cc_hir_verify_lock` 34/0、
  `selfhost_std_lock` 217/0。
- **F5 ABI 验收记账**：`tests/abi_lock.py` 2026-12-22 实测 40/0；表与三方对照锁已在 `abi/abi.json`。

## ① `expr_type_adt` / `Node*` 盘点

对去注释后的代码统计（`cc/cc.c` 当前源码；函数归属取最近前置函数，结构体字段与原型计入非 HIR 列）：

| 项 | 原始 grep | 去注释代码计数 | HIR 族（`hir_*`/`hr_*`/`hirl_*`） | 其余（parser / legacy / 声明） |
|---|---:|---:|---:|---:|
| `expr_type_adt(`（基线 `7748a06`） | 226 | **225 次**（65 个归属函数） | **16 函数 / 61 次**（`hr_lower` 21、`hir_expr_tree` 15、`hir_expr_chain_lower` 4、`hir_assign_stmt_ok` 3、`hir_assign_val_ok` 3、其余 15） | **49 函数 / 164 次** |
| `expr_type_adt(`（①b 后 `3b3d0c1`） | — | **165 次** | **0 函数 / 0 次**（只读 `ast_node_ty`） | **164 次 + 预标注 `ast_annot_expr` 1 次** |
| AST `Node *`（排除 `HirNode *`，基线） | 476（含注释） | **474 次**（`HirNode*` 另 128 次） | **31 函数定义 / 44 次 + 6 原型 = 50 次**（复核见下） | **424 次**（含结构体字段 / 原型）；①b 新助手签名 +2 → 476 |

更正前版口径：`expr_type_adt` 的「61」是次数不是函数数；`Node *` 前次只记了 266/359，漏计了大部分声明/字段。
结论方向不变：

- **HIR 家族**（`hir_*`/`hr_*`/`hirl_*`）里的 `expr_type_adt` 是 61 次、AST `Node*` 50 次，集中在
  `hr_lower`（21 次）、`hir_expr_tree`（15 次）、`hir_expr_chain_lower`、`hir_assign_stmt_ok`、`hir_assign_val_ok`
  与准入/降低助手；这些是「AST 准入 + AST→HirNode 降低」的边界，不是 HIR 发射器本体。
- **HIR 发射器本体**（`hr_emit_const` 至 `hr_lower` 之前，约 14765–15978 行；含 `hr_emit_*` / `hirl_sret_walk` /
  `hirl_mark_frames`）实测 **0 次 `expr_type_adt`、0 个 AST `Node *`**；HIR 装载/函数生成只剩两处
  `Node*` 容器接口（`hirl_endfunc` 的 `HirlRec.fnode`/`SYM.FNS`、`gen_func_hir(Node *f)`），不是表达式 AST 语义。
- 不能直接删 legacy/parser 的 164 次 `expr_type_adt` / 424 次 `Node*`：legacy fallback 仍被
  `TRV_HIR_EXPR=0` 与 107 个回退函数使用。W2.4-1b/1c 的机检锁应固定「HIR 发射器族 0 残留」，并把
  HIR 前端准入/降低族的迁移设成只降不升棘轮；触碰 HIR ABI/IR 契约的改动单列 RFC。


### ①b/①c 边界与迁移结果（2026-12-22 更新：①b/①c 均已完成）

- **已锁**：HIR 发射器族（`hr_emit_const`..`hr_lower` 前，含 `hr_emit_*` / `hirl_sret_walk` / `hirl_mark_frames`）
  0 个 AST `Node*`、0 个 `expr_type_adt`，由 `tests/hir_backend_purity_lock.py` 钉住（`--red` 注入必报）。
- **①b 已完成（`3b3d0c1` + 单写点修正 `efd6dfa` + 逗号链修正 `e09a60e`）**：AST 预标注阶段 `ast_annot_stmt`/`ast_annot_expr` 在 `gen_func` 进入 HIR 准入前、
  `CG.TY_ANNOT=1` 窗口内按块/switch/for 作用域填充既有 `Node.ty`；HIR 准入/降低 16 函数 61 次 `expr_type_adt`
  全部改为只读 `ast_node_ty`（null/int 毒化边界保持）。不触碰 HIR ABI（无字段/节点/协议变化），故无需 RFC-M4-04。
  锁 `tests/hir_type_annot_lock.py` 4/0（`--red` 6/0：源码 0 残留 + HIR/旧路径样例逐字节 + 2 例红自证）；回归 `hir_dual`
  1144/0、`hir_general_c` 231/0（IR 2,210/2,326 = 95.0%）、`cpp_ir_dual` 2057/0、`x1_preflight` 513/513。
  当前全文件代码 `expr_type_adt` 计数 225 → **165**（HIR 族 0；其余 legacy/parser 164 + 预标注阶段 1 个调用点）。
- **①c 已完成（RFC-M4-04，2026-12-22 用户批准；实现 `a943feb`）**：`cc/cc.c` 内部 `SYM.FNS` 从 `Node**` 迁为
  `SymFn` 表 + 访问器（HIR 条目按 `hr_ix` 索引，避免 `HIR_RECS` 扩容搬移指针）；`hirl_endfunc` 不再
  `nnew(N_FUNC)/N_BLOCK` 伪造假 AST；`gen_func_hir(HirlRec*)` 直接取记录、`HirlRec.fnode` 删除；
  `lower_function_now(int)` 按 kind 分派；不改 `cc/hir.h` / HIR 1 文本 / ABI。准入/降低 30 函数/42 次 + 6 原型
  保留为 AST→HIR 边界允许表（逐条 `RFC-M4-04 boundary:` 理由注释），`tests/hir_ast_boundary_lock.py` 3/0
  （`--red` 6/0）只减不增；`hir_backend_purity_lock`、`hir_type_annot_lock` 4/0；回归 `cpp_ir_dual` 2057/0、
  `hir_dual` 1144/0、`hir_general_c` 231/0（2,235/2,341=95.5%）、`x1_preflight` 513/513、`cpp_ir_gate_negative`
  110/0（XFAIL 1）、`selfhost_build` PASS。
- **剩余声明/legacy/parser**：`expr_type_adt` 164 次（49 函数）+ 预标注 1 次；AST `Node*` 含新助手签名后 476 次
  （基线 474；新增 2 个预标注签名参数），不能先删 legacy/parser。

## `CG.TY_ANNOT` memo 审计

全仓 6 处文本命中（`cc/cc.c`）：

| 行（基线） | 内容 | 作用 |
|---:|---|---|
| 10659 | 注释 | B6 设计说明：只在代码生成期缓存；解析期不缓存 |
| 10669 | `if(CG.TY_ANNOT) n->ty=t;` | 唯一读/写缓存点（`expr_type_adt`） |
| 16793 / 16830 | `gen_func` 置 1 / 清 0 | 函数体生成窗口；包住 legacy 与 HIR 两路 |
| 18210 / 18214 | `gen_func_hir` 置 1 / 清 0 | X1 `--hir` 模块生成窗口 |

审计结论：缓存值是 AST 节点的 `n->ty`（节点生命周期到 `cg_out_release`/函数结束），作用域在生成窗口内固定，
跨块时 `CG.CUR_SCOPE` 已由调用方同步，未发现跨函数复用；`gen_func_hir` 窗口内 `hr_emit_expr` 不调用
`expr_type_adt`，该对置/清疑为残留（W2.4 候选清理项，需用双轨字节恒等与 `TRV_HIR_EXPR=0/1` 对拍证明）。

## ③ / ⑤ / ⑥ 更新

- **⑤ G-M3-1 已落地（2026-12-22）**：`rec_concat_blocks` 后 `hir_pass_gate` pre→空 `hir_pass_chain`→post，
  两遍独立 S2-CONCAT 校验，非 CLOSED 中止不写产物；`tests/hir_pass_gate_lock.py` 7/0（`--red` 8/0，假 Pass
  改坏首记录被 post 拒绝且无产物）；`cc_hir_verify_lock.py` 34/0；diffid 52/52 + 最终链接 4/4、ASan/UBSan 0；
  L3 固定点 PASS（stage2≡stage1）。记录待随推送入账本。
- **③c 0.4% emitf 已收口**：10 处 `emitf("JALR ...")` / `emitf("LIT%d ...")` 全转 `emit_jalr0`/`emit_tlit`
  直发 typed record（显式 `TY_SRC_NA`，与文本路逐字段同构），`emitf` 函数退役；`tests/emitf_text_lock.py` 5/0；
  旧/新编译器对 `__builtin_tri_lit` + 间接调用样例 `.trvo`/`.trv` 逐字节相同。
- **G-M3-1 首拍全量暴露的 TRVO 标签缺陷（162477f 根修）**：全量门禁 272/277，5 FAIL 中 4 个为 TRVO 链接类：
  (a) 转发闭包再导入时 `_X<n>_<m>` 局部标签未再次换前缀，与本次函数的 `_X<seq>_<n>` 撞名；
  (b) 用户源 `goto` 标签（musl memccpy/stpncpy 的 `tail:`）按单元链接时未改名，tail S2 报同一标签定义两次。
  修在 `tvo_relabel` 增加 `_X` 重前缀与 `tvo_ulabel_rename`（预扫本单元 LINE 用户标签，只改定义与分支/JAL zero 目标，
  不碰 `&` 取址与函数调用）；1 个为账本过期（补 ledger 后 std_lock 217/0）。这些是 gate 强制前被 ignored-return
  掩盖的既有缺陷，不是本轮语义回归。
- **③a/③b 已收口（2026-12-22 后批）**：两个独立函数 `farith_slot_walk` / `sret_slot_walk` 撤除，未改名保留：
  - ③a：节点判据搬进 `float_slot_node_need`，由既有 `collect_fn_consts` 唯一 AST 遍调用（VLA 维度以
    `collect_consts=0` 只扫槽需求、不收集常量），`gen_func` 的 `fspill` 由该遍返回值决定；`fslot` 与常量收集
    同序，帧布局/常量池逐字节不变。
  - ③b：sret 缓冲编号并入既有 `untyped_agg_walk` 同一遍历（顺序与原 walker 一致），`N_CALL`/`N_COMPOUND`
    分配 `sret_off` 并累计 `sret_bytes`；`call_untyped_fnptr` 对 `cx->fty` 惰性补算以保持原「先建签名缓存再验证」
    语义（修复合并顺序下 cast typedef 正例的 25 个假拒收，`cc_fnptr_agg_ret` 94/0）。
  - 锁：`tests/slot_walk_merge_lock.py`（含 `--red` 恢复旧名必报）；`cc_f2i_contract` 16/0、`cc_fcmp_emit` 39/0、
    `cc_fcompound` 116/0、`cc_fneg` 24/0、`cc_float_convert` 58/0、`cc_float_guard` 60/60、`cc_b4e_contract` 43/0、
    `cc_fnptr_agg_ret` 94/0、`cc_compound_agg` 19/0、`cc_compound_lit` 23/0。
- **①b/①c**：`tests/hir_backend_purity_lock.py` 锁 HIR 发射器本体（`hr_emit_const`..`hr_lower` 前）0 `expr_type_adt`、
  0 AST `Node*`，`--red` 注入必报；①b 已完成 AST 预标注；①c 已完成 `SymFn` 函数表 + 装载器/容器去假 AST；
  准入/降低 30 函数/42 次 + 6 原型是 C 前端 AST→HIR 边界允许表（逐条理由 + `hir_ast_boundary_lock.py` 棘轮），
  `LinkState.REL_Q` 属 parser/legacy 释放队列，legacy/parser 仍保留（`TRV_HIR_EXPR=0` 与 107 回退函数使用）。
- **⑥ 本批终验（2026-12-22）**：隔离 worktree `push_w24b @7fdd65e` 全量 **277/277 PASS（865.9s）**，日志 `tmp/push-full-20261222-w24b.log`；selfhost_heap 17/0 峰值 **19,520,730 = 38.84%**；W4.1 16/0；L3 stage2 固定点 PASS（hermetic 默认关）；账本已补至 256 条。M3 整体仍余 ①b/①c AST 准入/降低边界与符号容器迁移，不宣称 M3 全清。
- **⑥′ W2.4-①b 终验（2026-12-22）**：隔离 worktree `push_w24c @ce3325e` 全量 **278/278 PASS（917.6s）**，日志 `tmp/push-full-20261222-w24c.log`；selfhost_heap 17/0 峰值 **19,458,837 = 38.71%**；W4.1 16/0；L3 stage2 固定点 PASS（hermetic 默认关）；账本 257 条；diffid（`e09a60e`）自编译输入 1,232,755 B sha256 `ea7f5d4c…`：解析 53 / 基线接受 52（拒绝 1）、目标对象相同 52 / 不同 0、最终链接 4/4、ASan/UBSan 0。M3 ①c 已于后续本批完成（RFC-M4-04 批准并实现，见上）。
- **⑥″ W2.4-①c 终验（2026-12-22）**：隔离 worktree `push_w24d @a943feb` 全量 **280/280 PASS（903.0s）**，日志 `tmp/push-full-20261222-w24d.log`；selfhost_heap 17/0 峰值 **19,745,505 = 39.28%**（较 ①b 19,458,837 +286,668，仍 <60% 红线）；W4.1 16/0；L3 stage2 固定点 PASS（hermetic 默认关）；账本 259 条；diffid（`a943feb`）自编译输入 1,235,247 B sha256 `b1bd3703cf9315fb…`：解析 53 / 基线接受 52（拒绝 1）、目标对象相同 52 / 不同 0、最终链接 4/4、ASan/UBSan 0。M3 尾账 ①a/①b/①c 与门禁锁均已落地。

## W2.2-B0 实测（`tmp/w24/b0_survey.json`）

全表（含 `cc/cc.c`）：函数 **2,318**，IR 路径 **2,211（95.4%）**，回退 **107**（准入拒绝 102 + 函数级闸门 5），
模式 0 编不了文件 14，裁决不一致文件 0，源码指纹 `b9b9d36fb44088f3`。回退按组：tests/corpus 18、tests/matrix 35、
cc/*.c 35、cpp/c/*.c 19。

| 形态类 | 合计 | 单独卡住 | 单独% |
|---|---:|---:|---:|
| AGGINIT | 43 | 37 | 86.0% |
| FLOAT | 22 | 21 | 95.5% |
| STATIC | 14 | 11 | 78.6% |
| OTHER | 12 | 8 | 66.7% |
| STMT | 9 | 9 | 100.0% |
| COMPLIT | 8 | 3 | 37.5% |
| VARARG（闸门） | 5 | 5 | 100.0% |
| VOLATILE | 4 | 2 | 50.0% |
| INCDEC | 1 | 1 | 100.0% |

贪心排序：AGGINIT +37 → FLOAT +21 → STATIC +13 → OTHER +9 → STMT +9 → COMPLIT +8 → VOLATILE +4 → INCDEC +1
（累计覆盖准入拒绝 102）。用户清单里的「FLOAT 22」是单类上限而非当前首阻塞数；AGGINIT 才是最大首阻塞类；
「mul-lit-chain 9」在 B0 的 107 里没有独立类，需在 OTHER/FLOAT/STATIC 细分中重评（W2.2-S25 前置）。
工具登记表补上了此前只在 `cc.c` 全表触发的 `hir_expr_tree#24`（`&非变量.成员` 的拒绝点）；全表已自检通过。

## 并行只读探针（同日）

- `tools/x1_preflight.py`：77 个降级 C / 513 函数 / **IR 513 = 100.0%**，两轨不等 0。
- `tools/hir_fallback_survey.py --sites`：成功落 `tmp/w24/b0_survey.json`（见上节）。
