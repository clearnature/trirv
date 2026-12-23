# S19-0 只读盘点：AGGINIT 43（2026-12-23；不改代码）

状态：**只读盘点完成，停在 S19 启动前**（按用户停点：发现设计边界/重叠类，先确认 S19 目标口径；
**不触发 RFC-M4-07**——36 个真实 solo AGGINIT 用既有 41 节点即可表达）。  
基线：S18 后 `cc/cc.c` 22,122 行 / sha16 `d620d3aaec65c2ca`；全表扫掠
`tmp/w24/s18_survey.json`：2,406 函数 / IR 2,315（96.2%）/ 回退 91。

## 一、43 的账：不是 43 个可独立翻转目标

`AGGINIT` 按 B0 的「任何事件命中」得 **43 函数**（52 条 AGGINIT 事件），拆开是：

| 桶 | 函数数 | 事件数 | 说明 |
|---|---:|---:|---|
| **真 solo AGGINIT** | **36** | 50 | 无其他阻塞类，S19 可独立翻转（目标） |
| `tests/corpus/c11_c23/90_reject_complex.c:main` | 1 | 1 | 唯一事件为 `struct` 分支下的 `N_NUM`；实为 P5 `_Complex` 标量初始化，正例期望 exit 18；**设计边界，排除出 S19**（不宣称 AGGINIT 全覆盖） |
| 5 个复合字面量 corpus 函数 | 5 | 7 AGGINIT（另 COMPLIT） | `08_compound_literal` / `27_compound_scalar` / `28_braces_addr` / `29_struct_subobj_copy` / `30_char_array_str_init`；同时有 COMPLIT 阻塞，S19 单独不能翻转，归 S22/COMPLIT 重叠面 |
| `cc/cc.c:main` | 1 | 1 AGGINIT（另 STATIC 2） | `SYM.GLOBS[...] = SYM.HGLOB[i]` 聚合拷贝赋值 + STATIC 阻塞；S19 单独不能翻转，归 S20/合并面 |

**S19 真实独立目标 = 36**；S19 后全表回退预期 **91 − 36 = 55**（不是 48 或「AGGINIT 43 全清」）。
36 个 solo 的分布：`cc/cc.c` 14、`cc/type.c` 3、`cpp/c/*.c` 11、`tests/corpus/type_whitebox.c` 6、
`tests/matrix/bool_conv.c:sh_member_half` 1、`tests/matrix/cond_expr.c:sh_struct_value` 1。

## 二、43 的形态分布（逐个分类）

### A. 聚合体拷贝赋值：RHS 不是局部变量/调用（24 函数 / 28 事件）
`hir_agg_copy_rhs_ok#3`（`rhs->k != N_VAR` 且非 `N_CALL`）挡住；RHS 只有两种地址形态：

| RHS 形态 | 函数 / 事件 | 代表 |
|---|---:|---|
| `N_INDEX`（数组/下标聚合体） | 14 函数 / 18 事件（另 1 函数混合） | `sd->fields[i] = fields[i]`（`type_struct`/`type_struct_complete` ×3 TU）、`SYM.VMT[w++] = SYM.VMT[i]`（`vmt_drop_fn`）、`CG.BLOCKS[...] = CG.FBLOCKS[i]`、`SYM.GLOBS[...] = SYM.HGLOB[i]`、`t_m1_class` 等白盒 `fld[1]=fld[0]` |
| `N_DEREF`（指针解引用聚合体） | 9 函数 / 10 事件（另 `gen_func_hir` 混合） | `*c = *t`（`type_qualified` ×3 TU）、`*n = *src`（`link_wrap`/`wrap_append`/`arg_wrap`）、`*c = *n`（`ast_deep_copy`）、`*head = *m`（`p_class_body`）、`ld = *lv`（`hr_emit_compound_raw`）、`svb = *vb`（`gen_func_hir`） |

（`gen_func_hir` 同时有 `N_DEREF` 与 `N_INDEX` 两条赋值；总 24 函数 = 14 + 9 + 1 混合，28 事件 = 18 + 10。）

### B. 聚合体声明初始化：源为可寻址聚合体（11 函数 / 14 事件）
`hir_decl_stmt_ok#8` 的 `struct_of` 分支只收 `N_CALL`/`N_VAR`。

| 源形态 | 函数 / 事件 | 代表 |
|---|---:|---|
| `N_DEREF` | 6 函数 / 9 事件 | `cpp_lower_eh_stmt`（`eh_try`/`l_eh_stmt`）、`cpp_lower_stmt`（`l_body_scope`/`l_stmt`/`l_stmt1`）、`cpp_lower_switch:l_switch_stmt`：`LowerCtx x = *c;` |
| `N_INDEX` | 5 函数 / 5 事件 | `cc/cc.c` 的 `gen_init_list_node`/`hir_init_list_ok`/`ast_depth_ok`/`init_encode`/`hr_init_build`：`InitStep st = SYM.ISTEPS[i];` |

### C. 声明初始化列表的标量叶子转换（1 函数 / 1 事件）
`tests/matrix/bool_conv.c:sh_member_half`：`struct S { _Bool b; }; struct S s = { 0.5 };` ——
`hir_init_list_ok` 的浮点 item 拒绝挡住；需要 `float→_Bool`（H_CONV TRUTH）与既有 init 引擎配合。

### D. 聚合体三目声明初始化（1 函数 / 1 事件）
`tests/matrix/cond_expr.c:sh_struct_value`：`struct S z = c ? x : y;` —— 结果类型为 struct
（`hir_expr_tree N_IF` 仍限 `hir_scalar_word`）；两臂是局部聚合体地址。

### E. 复合字面量声明初始化（5 函数 / 7 AGGINIT 事件，全部另含 COMPLIT）
`08_compound_literal`、`27_compound_scalar`、`28_braces_addr`、`29_struct_subobj_copy`、`30_char_array_str_init`：
AGGINIT 事件是 `N_COMPOUND` 作声明初始化器（如 `struct P p = (struct P){3,4}`、`struct Q q = (struct Q){...}`）；
它们同时被 COMPLIT 阻塞（`sum((struct P){5,6})`、`&(int){7}`、`(struct P[2]){...}` 等），S19 单独不清零。
### F. `_Complex` 标量初始化（1 函数 / 1 事件）
`tests/corpus/c11_c23/90_reject_complex.c:main`（`_Complex double z = 0;`）：P5 复数载体（期望 exit 18），
非聚合体初始化；`struct_of` 误归类进入本桶。S18 FLOAT 硬排除 `_Complex`；S19 继续排除。

## 三、IR 节点需求：不需要新节点（对 36 个 solo 真 AGGINIT）

| 形态 | 既有节点 / 机制 | 是否新节点 |
|---|---|---|
| A 拷贝赋值（RHS `N_INDEX`/`N_DEREF`） | `H_S_COPY` + 既有地址节点（`H_FRAME`/`H_INDEX`/`H_MEMBER`/`H_BIN -2`）+ `hir_expr_chain_lower` 扩展源地址 lowering；`H_S_COPY` 已发 `copy_words` | **否** |
| B 声明聚壳拷贝（`N_DEREF`/`N_INDEX`） | `H_S_STORE sub=5`（S17 既有私有编码：b=源地址，整块拷入帧偏移）或 `H_S_COPY` + `H_FRAME`；S17 `hr_init_build` 已实现 sub=5 | **否** |
| C 初始化列表/标量叶子（`sh_member_half`） | 既有 `hr_init_build`/`H_S_STORE sub=2/3/4/5` + 末尾 `H_CONV TRUTH`（浮点→_Bool） | **否** |
| D 聚合体三目 | `H_BIN sub=-1`（返回选中臂地址，现有三目发射器对指针值已工作）+ `H_S_STORE sub=5`；需放开 `N_IF` 的聚合结果准入/核验 | **否** |
| E 复合字面量声明初始化（5 个重叠函数） | 可把 `N_COMPOUND` 的初值展平到声明目标 init list，再用既有 `H_S_STORE sub=2/3/4/5`；但**任意表达式位置的复合字面量**（COMPLIT/S22，例如调用实参/取地址/数组字面量）现有 41 节点没有「表达式级物化临时并返回地址」节点（`H_S_*` 是语句、`H_FRAME` 只有地址无初始化、无序列表达式），若 S19 要吞下这类形态则需新节点/RFC-M4-07 | AGGINIT 事件：否；表达式 COMPLIT：另案（建议 S22 评估） |
| F `_Complex` | 维持 S18/FLOAT 排除（`expr_has_cx_part`/复合类型），不纳入 S19 | 否（设计边界） |

**结论**：`H_S_INIT` / `H_S_INITLIST` **不新增**；`H_S_COPY`、`H_S_STORE`（S17 私有 sub 编码）、
`H_FRAME`、`H_CONV`、`H_BIN`（三目）已足以表达 **36 个 solo 真 AGGINIT**。不改变 41 节点表/ABI/文本。

## 四、准入与 lowering 改动面（只读预估，未动手）

- `hir_agg_copy_rhs_ok`：接受地址可寻址的非 volatile 聚合体源 `N_INDEX`/`N_DEREF`/`N_MEMBER`（类型兼容），
  替换 #3 的「必须 N_VAR」限制；`hir_expr_chain_lower` 聚合分支按源形态构造源地址节点（`H_FRAME`/`H_INDEX`/`H_BIN -2` 等）。
- `hir_decl_stmt_ok`：`struct_of` 分支接受 `N_DEREF`/`N_INDEX`/`N_MEMBER` 源（兼容类型）；`N_IF` 聚合结果
  仅在两臂为可寻址聚合体且同型时放行（`sh_struct_value`）；`hir_init_list_ok` 放行浮点→_Bool 的叶项（`sh_member_half`）。
- 降低：`hir_expr_chain_lower` 聚合赋值源地址扩展；`hir_tree_lower N_DECL` 对聚合拷贝源走既有 sub=5/`H_S_COPY`；
  `hr_init_build` 叶项对浮点→_Bool 插 `H_CONV TRUTH`；`hr_lower N_IF` 聚合三目复用 `H_BIN -1`（返回地址）。
- **保持排除**：`expr_has_cx_part`/`TY_COMPLEX`（90_reject_complex 留旧路径）、`N_COMPOUND` 表达式（留 S22 COMPLIT）、
  其余 S20 STATIC 阻塞（`cc/cc.c:main` 仍待 S20）。
- 不改 `cc/hir.h`/`cc/hir.c`、不加 `HirOp`/节点字段/ABI/HIR 1 文本；`tests/hir_dual.py` 现有聚合体回退期望
  （如 `agg_assign_deref_rhs_fallback`、`local_static_struct_fallback` 等）须在实现批逐条核对改判依据
  （若转 IR，需账本记录，不得无解释改期望）。

## 五、堆与 RFC 裁决

- **估算**：准入/降低/发射净增约 +80–150 行；无新节点/无 `HirNode` 字段变化，预估堆增量
  +0.16–0.29M tryte（当前 15,969,069 = 31.77% → 约 32.1–32.3%），低于 33% 硬约束；以 S19-4
  `selfhost_heap` + `heap_phase_probe` 实测为准，撞 33% 停。
- **需要 RFC-M4-07 吗**：**对 S19 的 36 个 solo 真 AGGINIT：不需要**（不新建节点，不改契约；
  不按 RFC 受理阈值触发）。**若把 5 个复合字面量表达式（S22 COMPLIT）并入 S19**：则现有节点不足以
  表达任意表达式级聚合体临时物化，**需先立 RFC-M4-07 并停下等批准**（方案候选：新 `H_COMPOUND`
  值节点 / `H_S_INIT` 表达式化 / 仅限可前置形态的显式支持边界）。
- **停点请求**：按用户「发现设计性回退先逐个确认」停在这里，请确认 S19 口径：
  **(推荐) S19 目标 = 36 个 solo 真 AGGINIT**（5 compound 归 S22/COMPLIT、`cc/cc.c:main` 归 S20/STATIC、
  `90_reject_complex` 保留 `_Complex` 边界）；确认后按红锁先行（`tests/hir_agginit.py`）→ 实现 →
  四道门 + 堆实测推进。若要求 S19 同时处理 5 个复合字面量表达式，则先走 RFC-M4-07。

## 六、S19-1：36 solo 非设计性回退确认（2026-12-23，只读；36/36 通过）

判据：逐函数核对唯一/全部 AGGINIT 站点均是**合法 C11 聚合体赋值或初始化**（C99 6.7.8 / C11 6.5.16.1）；
无 `_Complex`、无位域、无 mul-lit-chain 类 codegen 策略、无未支持节点设计边界；不是「设计上不该支持」。
**类 1 · 聚合体拷贝赋值（RHS `N_INDEX`，14 函数）**：`cc/cc.c`：`type_struct`（`sd->fields[i]=fields[i]`）、
`type_struct_complete`（同）、`pp_undef`（`PP.PMACROS[i]=PP.PMACROS[--PP.NPMAC]`）、`vmt_drop_fn`（`SYM.VMT[w++]=SYM.VMT[i]`）、
`volp_drop_fn`（同 VOLP）、`rec_block_append_fblocks`（`CG.BLOCKS[...] = CG.FBLOCKS[i]`）、`gen_func_hir`（兼 `N_DEREF`：`svb=*vb` / `CG.LOC[i]=CG.LOC[i-1]`）；
`cc/type.c`：`type_struct`、`type_struct_complete`；`tests/corpus/type_whitebox.c`：`type_struct`、`type_struct_complete`（含于 type.c）、`t_m1_memptr`（`f2[0]=fld[0]`）、`t_m1_class`（`fld[1]=fld[0]`）、`t_arena_ctx`（同 `fld[1]=fld[0]`）。
**类 2 · 聚合体拷贝赋值（RHS `N_DEREF`，9 函数）**：`cc/cc.c:type_qualified`（`*c=*t`）、`hr_emit_compound_raw`（`ld=*lv`）；
`cc/type.c:type_qualified`；`tests/corpus/type_whitebox.c:type_qualified`；`cpp/c/cpp_ast.c:ast_deep_copy`（`*c=*n`）、
`cpp/c/cpp_parser_class.c:p_class_body`（`*head=*m`）、`cpp/c/cpp_sema_build.c:link_wrap`（`*n=*src`）、
`cpp/c/cpp_sema_clcheck.c:wrap_append`（`*n=*src`）、`cpp/c/cpp_sema_special.c:arg_wrap`（`*n=*src`）。
**类 3 · 声明拷贝（`N_DEREF`，6 函数）**：`cpp/c/cpp_lower_eh_stmt.c:eh_try`/`l_eh_stmt`、`cpp/c/cpp_lower_stmt.c:l_body_scope`/`l_stmt`/`l_stmt1`、
`cpp/c/cpp_lower_switch.c:l_switch_stmt`——均 `LowerCtx x = *c;`（C 聚合体拷贝初始化）。
**类 3′ · 声明拷贝（`N_INDEX`，5 函数）**：`cc/cc.c:gen_init_list_node`、`hir_init_list_ok`、`ast_depth_ok`、`init_encode`、`hr_init_build`——均 `InitStep st = SYM.ISTEPS[i];`。
**类 4 · 初始化列表 + 浮点→`_Bool`（1 函数）**：`tests/matrix/bool_conv.c:sh_member_half`（`struct S { _Bool b; } s = { 0.5 }`；C 标量转换合法）。
**类 4′ · 聚合体三目声明初始化（1 函数）**：`tests/matrix/cond_expr.c:sh_struct_value`（`struct S z = c ? x : y;`；C11 6.5.15 同型聚合体条件表达式合法）。
**逐个核对结论**：36 个函数全部为上述合法 C 形态，36/36 无设计性回退；`90_reject_complex`（`_Complex` 边界）、
5 个复合字面量函数（另 COMPLIT，S22）、`cc/cc.c:main`（另 STATIC，S20）按批准范围排除。S19 目标保持 **36**。

## 七、S19 落地结果（2026-12-23；红锁 `765fdf0` / 实现 `4e0910f`）

36 个 solo 目标全部 HIRFN=1；`tests/hir_agginit.py` 改前 **28 PASS / 45 FAIL** → 落地 **73 / 0**，
`--red` 4/0。全表 **2406 函数 / IR 2351 = 97.7% / 回退 55**（S18 91 − 36）；7 个排除钉全保持
HIRFN=0。**0 新节点 / 0 新辅助函数**，不改 `cc/hir.h`/`cc/hir.c`、不触发 RFC-M4-07。实测门禁、
堆峰值与 L3 步数见 [`w22-remaining-reorder.md`](w22-remaining-reorder.md) §6 与
`docs/progress-ledger.json` 末条。
