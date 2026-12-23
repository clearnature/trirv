# S26-0 只读盘点：OTHER 7 残余回退（2026-12-23）

状态：**S26-0 只读盘点完成**（不改 `cc/cc.c`）。基线 HEAD `3698a4b`（S25-3 实现；`cc/cc.c`
22,421 行 / sha16 `2a6602a232b5ef73`；全表 `tmp/w24/s25_survey_after.json` **2,412 函数 /
IR 2,392 = 99.2% / 回退 20**）。S24-5 已推 `2c6bc8e`。

## 一、目标与阻塞（7 个函数，全部可复用既有 HIR 节点）

| # | 目标 | 基线事件 | 阻塞/拟改 |
|---|---|---|---|
| 1 | `33_bool.c:main` | `hir_incdec_lv_ok#5`×2（ty kind 1 = TY_BOOL） | `_Bool` 局部 `x++`/`++x` 被局部自增准入拒（`_Bool 仍拒`）；拟收 TY_BOOL 并给 `hr_emit_incdec_val` 的 H_LOCAL 前缀补 `bitint_canon_t`/`bool_canon_value`（镜像 legacy N_PREINC 末尾；后缀 legacy 仍返回旧值）。目标内的 `_Bool x=2; x+=3;` 已可降/已走旧字节口径（补测）。 |
| 2 | `93_bitint.c:main` | `hir_decl_stmt_ok#17`×3、`hir_assign_stmt_ok#2`、`hir_expr_tree#15`×3/#51（extra 22 = TY_BITINT） | `_BitInt` 未入字标量口径（`hir_scalar_word` 无 TY_BITINT），且成员赋值表达式值缺 `bitint_canon_t`（`hr_emit_store_stmt` 成员分支）；`H_LOAD`/`H_S_STORE`/`H_CONV`/`blood` 已按 `set_mem/load_mem` 的 TY_BITINT 规范化。拟把 TY_BITINT 纳入 `hir_scalar_word`，并在 H_S_STORE 成员分支镜像 legacy `eval_store` 底部对 `!n->c` 的 `bitint_canon_t`。 |
| 3 | `sh_bitint_small`（`c23.c`） | `hir_decl_stmt_ok#17`、`hir_expr_tree#15`（extra 22） | 同上：`_BitInt(8) v=9; return (int)v;`，仅需 bitint 标量准入（声明的 `store_mem` 与读装载 `load_mem` 已有符号扩展）。 |
| 4 | `sh_bnd_static_negative_zero`（`aggregate_init.c`） | `hir_expr_tree#60`（N_IF 三元条件） | `return *q ? 1 : 0;` 条件为 `volatile double`（`float_truth_ok` 真）：N_IF 准入一律拒浮点真值，`hr_brfalse`/`hr_brtrue` 无 legacy `gen_brfalse`/`gen_brtrue` 的 `emit_ftruth` 分支。拟放开 N_IF 浮点标量条件（仍拒复数分量），并在 `hr_brfalse`/`hr_brtrue` 对浮点标量条件镜像 `emit_ftruth(v,base)` + BEQ/BNE。 |
| 5 | `sh_multi_declarators`（`declarator.c`） | `hir_expr_tree#21`（N_ADDR N_VAR） | `int x=5,arr[2]={6,7},*p=&x,(*pa)[2]=&arr;` 中 `&arr`（局部数组取地址）被 N_ADDR 的 `type_kind(v->adt)!=TY_ARRAY` 拒；拟放开局部数组地址（H_FRAME 的 ty=ptr(array) 已由 `hr_lower`/T11 支持；`(*pa)[1]` 既有指针到数组/下标路径已有）。 |
| 6/7 | `cc/cc.c:hv_const_ok`、`cc/hir.c:hv_const_ok` | `hir_expr_tree#24`（N_ADDR 点号成员基址） | `const HirWord *w = &n->u.w;`：外层 `.w` 基址 `n->u` 是 `N_MEMBER`（且 `u` 为 union）被 N_ADDR `m->l->k!=N_VAR` 与 `bt!=TY_STRUCT` 拒；拟允许点号基址 `N_MEMBER` 走既有 `hir_dot_chain_ok`，并允许 union 成员取址（镜像 legacy `addr_of` 的 `type_struct_info`）。同一份 `hir.c` 同时被 `cc/cc.c` unity 与 `cc/hir.c` 单编覆盖。 |

## 二、既有节点与边界（0 新节点 / 0 新私有编码）

- 复用 `H_INCDEC`/`H_S_EVAL`/`H_MEMBER`/`H_S_STORE`/`H_FRAME`/`H_LOAD`/`H_BIN`（三目）/既有
  `H_CONV`；**不改 `cc/hir.h`/`cc/hir.c`**；无新 HIR 节点/sub；无新辅助函数（`hir_*` 只读入参集合
  不变，ownership 登记不需新增；零 AST 边界变化；零发射器 AST `Node*`/`expr_type_adt`）。
- 发射/语义变更均在既有函数内镜像 legacy：
  - `hr_emit_incdec_val` H_LOCAL 前缀末尾 `bitint_canon_t`/`bool_canon_value`（与 legacy N_PREINC
    逐条同序；后缀保持 legacy 返回旧值）；
  - `hr_emit_store_stmt` 成员分支 `!n->c` 时 `bitint_canon_t(sty,v)`（legacy eval_store 底部同形；
    先 `CG.TDN=d1`，再 canon，再 bool）；
  - `hr_brfalse`/`hr_brtrue` 非 H_ICMP 分支：`c->ty` 浮点标量且非复数时 `d=emit_ftruth(v,base)`
    + `BEQ/BNE d,ZERO,lbl`；
  - `hir_expr_tree` N_ADDR 成员分支：`m->l->k!=N_VAR&&!(m->l->k==N_MEMBER&&hir_dot_chain_ok(m->l))`
    拒，N_VAR 原局部/全局校验保留并扩 union；N_ADDR N_VAR 允许局部/静态数组（去掉数组排除）；
  - `hir_scalar_word` 加 `TY_BITINT`（其余调用面按现有字标量口径；抽样回归覆盖 bitint 临时探针）。
- **预计改动**：`cc/cc.c` 22,421→约 22,435 行（+14 净；无新函数）；`tools/hir_fallback_survey.py`
  锚点更新 `hir_expr_tree#21/#24/#60` 与 `hir_incdec_lv_ok#5` 等（以 `--list-sites` 实为准）。

## 三、验收口径与风险

- **预期**：7/7 目标 HIRFN=1，全表回退 **20→13**、IR **2,399/2,412 = 99.46%**；剩余 13 =
  enum-VLA 6 + `_Complex` 7（不含 `90_reject_complex.c:main` 的 1 个永久边界 + 5 个 complex 矩阵
  + `sh_bnd_local_static_complex` 合计 7；与 S23 互斥表一致）；`hir_dual` 1144/0（0 改判）。
- **红锁计划**：`tests/hir_other.py`（7 目标 HIRFN=1 + 16 形态 5 类：bool 自增 5 / bitint 4 /
  negzero 2 / 数组取址 2 / 嵌套成员取址 3；宿主/模式0/IR 三列退出码 + 两轨 .trv 逐字节 + f
  HIRFN=1；改前基线预计 **23 PASS / 22 FAIL**；`--red` 5 准入退回 + 3 值变异，B/A 段各必抓）。
- **兼容风险**：`hir_scalar_word` 纳 bitint 可能让其他临时 `_BitInt` 形状（浮点转换/复合字面量）
  首次进 IR；全量前用 `cc_float_convert`/`cc_compound_lit`/`c23_features_diff`/`cc_type_matrix`
  定向核，需 byte/值一致；若有差即回收窄口径或补镜像。heap 在 S24 32.35% 已接近 33% 线，S26
  须实测不复越线（否则停步）。
- **停点**：本页落盘后按 S26-1 确认继续；不在本页改码。

## 四、S26-1：7/7 无设计性回退确认（2026-12-23）

判据：7 个目标都是合法 C11/C23 形态（C23 `_BitInt(N)` 是目标模型已支持的位精度整数，宿主
`clang -std=c11` 以扩展接受，`93_bitint.c`/`c23.c` 为例行语料；`_Bool` ++/-- 为 C11 6.5.2.4；
浮点真值三目为 C11 6.5.15；`&局部数组`/`&嵌套成员`/union 成员取址为 6.5.3.2 合法左值地址），
阻塞在 HIR 准入/发射镜像缺口，不是设计性禁止；无新语义、无新节点。
1. **`33_bool.c:main`**：`_Bool` 局部自增/自减；阻塞 `hir_incdec_lv_ok#5` 拒 TY_BOOL + 前缀
               `bool_canon_value` 缺失；改本地准入 + 镜像 legacy N_PREINC 末尾归一，非新语义。
2. **`93_bitint.c:main`**：`_BitInt(5)/(4)` 与 `unsigned _BitInt(4)` 局部初始化、成员 `s.v=7`、
               `(int)` 强制与 `sizeof(_BitInt(5))`；阻塞 `hir_scalar_word` 未收 TY_BITINT 与成员赋值
               表达式值缺 `bitint_canon_t`；复用既有 `load_mem`/`store_mem` bitint 规范化与 `H_CONV`。
3. **`sh_bitint_small`（`c23.c`）**：`_BitInt(8) v=9; return (int)v;` 同上，仅需标量面准入。
4. **`sh_bnd_static_negative_zero`（`aggregate_init.c`）**：`*q ? 1 : 0`（`volatile double *q`）；
               阻塞 N_IF 三元浮点真值拒绝 + `hr_brfalse/brtrue` 无 `emit_ftruth` 分支；镜像 legacy
               `gen_brfalse/gen_brtrue` 的浮点真值路径（-0.0 假）。
5. **`sh_multi_declarators`（`declarator.c`）**：`&arr`（局部 `int arr[2]`）与 `(*pa)[1]`；
               阻塞 N_ADDR N_VAR 的 `type_kind!=TY_ARRAY` 排除；去除后 H_FRAME 指向数组槽与
               既有指针到数组/下标路径已能逐字节镜像 legacy。
6/7. **`cc/cc.c:hv_const_ok` / `cc/hir.c:hv_const_ok`**：`const HirWord *w = &n->u.w;`；
               阻塞 N_ADDR 点号成员基址只认 N_VAR（`n->u` 是 N_MEMBER 且为 union）与 `bt!=TY_STRUCT`；
               允许 N_MEMBER 基址走 `hir_dot_chain_ok`、允许 union 成员取址。
- **零新节点/零新私有编码/零新函数**：复用 H_INCDEC/H_S_EVAL/H_MEMBER/H_S_STORE/H_FRAME/H_LOAD/
  H_BIN/H_CONV；不改 `cc/hir.h`/`cc/hir.c`；AST 边界 30 函数/42 次/6 原型不变；发射器无 AST；
  `hir_*` 只读入参集合不变（ownership 22/0 预期无需登记）。
- **预期**：7/7 翻转、回退 **20→13**、IR **2,399/2,412 = 99.46%**；`cc/cc.c` 约 22,435 行（+14 净；
  sha/bytes 以落地为准）；`hir_dual` 1144/0。红锁 `tests/hir_other.py` 改前预计 **23 PASS/22 FAIL**。
