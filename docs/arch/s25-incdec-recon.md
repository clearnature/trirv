# S25-0 只读盘点：INCDEC 1（嵌套成员左值 `n->u.slot++`）（2026-12-23）

状态：**S25-0 只读盘点完成**（不改 `cc/cc.c`）。基线 HEAD `fcf38ee`（S24-4 收口；`cc/cc.c`
22,419 行 / sha16 `299b15ff687cb650`；全表 `tmp/w24/s24_survey_after.json` **2,412 函数 /
IR 2,391 = 99.1% / 回退 21**）。S23-5 已推 `9d476d1`，S24 待全量后推送。

## 一、目标

- **`cc/cc.c:hirl_remap_slots`**（`cc/cc.c:18704`）：`if((n->op == H_LOCAL || n->op == H_FRAME)
  && n->u.slot >= nparams) n->u.slot++;`。基线探针：`ir=0`、`hb=11111`、`rk=7`、
  **`ev=[[6,'hir_incdec_lv_ok',10]]`**（唯一卡点，`sites` 同）。
- **阻塞**：`hir_incdec_lv_ok`（`cc/cc.c:14244`）的 `N_MEMBER` 分支：
  - `lv->arrow` 形态走 `hir_expr_tree(lv->l)`；
  - **点号基址（`!lv->arrow`）硬要求 `lv->l->k==N_VAR`**（`hir_incdec_lv_ok#10`）。`n->u.slot++`
    的外层 `.slot` 基址是 `n->u`（`N_MEMBER`），被拒；这正是全表剩余 21 中唯一的 INCDEC。

## 二、既有能力与设计边界（0 新节点 / 0 新私有编码）

- 准入谓词 `hir_dot_chain_ok`（`cc/cc.c:13598`）已用于成员链（`hir_expr_tree` N_MEMBER /
  `hir_assign_stmt_ok` / `hir_assign_val_ok` 等）：处理 `n->u` 这类以 `N_MEMBER`/arrow 为基址的
  点号链（含指针形参、局部/全局结构体基址与成员存在性检查）；将其用于 `hir_incdec_lv_ok` 的
  成员点号基址与既有的成员值读/赋值链同一判据源，不扩语义。
- 降低：`hir_lvalue_addr`（`N_MEMBER` 现成支持 `lv->l->k==N_MEMBER` 递归与 arrow 分支）足以
  构造外层 `H_MEMBER`；`hr_lower` 的 `N_PREINC/N_POSTINC` 在既有值位置 `H_INCDEC` / 语句位置
  `H_S_EVAL` 上用该左值地址，无需新节点。
- 发射：`hr_emit_expr` 的 `H_MEMBER` 递归 `hr_emit_expr(n->a)` 已支持多层链；`hr_emit_incdec_val`
  的 `H_MEMBER` 分支按 `load_mem/store_mem` 发副作用，`H_S_EVAL` 同样走该分支；`H_INCDEC` 值
  位置步长与对象类型口径既有。
- **不改** `cc/hir.h`、`cc/hir.c`、无新 HIR 节点/子码/私有 sub；只改准入判据一行式条件与括起
  原基址校验块（不新增 `return` 站点，survey 序号守恒；`hir_incdec_lv_ok` 长度 49→51 ≤500）。
- **改动预测**：`cc/cc.c` 22,419→~22,421 行（+2 行，sha/bytes 以落地为准）。

## 三、验收与风险

- **预期**：`hirl_remap_slots` 翻转为 IR（HIRFN=1）；全表回退 **21→20**，IR **2,392/2,412 =
  99.17%**（总数不变，无新 helper）；`hir_dual` 1144/0 不变；无改判。
- **红锁计划**：`tests/hir_incdec_member.py`（1 目标 `cc/cc.c:hirl_remap_slots` HIRFN=1 + 8 形态：
  `dot_chain_postinc`/`dot_chain_preinc`/`local_dot_chain_post`/`global_dot_chain_post`/
  `dot_chain_incdec_loop`/`nested_post_used`/`dot_chain_three_level`/`dot_chain_prefix_used`；
  宿主 clang / 模式0 / IR 退出码 + 两轨 .trv 逐字节 + f HIRFN=1；改前基线预计 8 PASS / 9 FAIL；
  `--red` 准入条件退回 B 红 + H_MEMBER 偏移 +1 值变异 A 红）。
- **长门禁**：diffid 53/52/0 + 链接 4/4 + ASan 0；L3 固定点；selfhost_heap --tag s25（现 S24 峰值
  32.35% / 距 33% 余 0.65 点，须实测且不越 33.00%）；heap_phase_probe 75e9（现 61.18e9 步，未触
  100e9）；std_lock 217/0、purity、AST boundary、script paths。
- **停点**：本页落盘后进 S25-1 确认与红锁；本片只收这 1 个目标，不把 `arr[i].u.slot++` 等
  其他链形态扩进本片（honest scope）。
## 四、S25-1：目标确认（2026-12-23）

- **`hirl_remap_slots` 的 `n->u.slot++` 是合法 C 左值自增**（C11 6.5.2.4：后缀 ++ 操作数为可修改
  左值；`n` 为 `HirNode *` 形参，`u` 为联合体成员，`slot` 为其中 int 成员），无设计性禁止。
- **阻塞只在准入**：`hir_incdec_lv_ok` 的点号成员基址条件 `lv->l->k!=N_VAR`（site #10）拒绝
  `n->u` 这类 `N_MEMBER` 基址；改判据为 `N_MEMBER 且 hir_dot_chain_ok(lv->l)`（与成员值读/赋值
  同一 `hir_dot_chain_ok`），既有原 `N_VAR` 局部/全局结构体校验块保持原样。
- **0 新 HIR 节点 / 0 新私有编码 / 不改 `cc/hir.h`、`cc/hir.c`、发射器**：`hir_lvalue_addr` 的
  `N_MEMBER` 递归分支、`hr_lower` 的 `H_INCDEC`/`H_S_EVAL`、`hr_emit_expr` 的 `H_MEMBER`
  递归发射和 `hr_emit_incdec_val` 的 `H_MEMBER` 分支均已存在并覆盖嵌套链。
- **改动面**：`cc/cc.c` 22,419→约 22,421 行（+2 行，仅准入条件与基址校验块缩进；不新增 return
  站点，survey 锚只改 `hir_incdec_lv_ok#10` 原文；无新 helper）。预期回退 21→20、IR
  2,392/2,412 = 99.17%；`hir_dual` 1144/0、0 改判。
- **红锁**：`tests/hir_incdec_member.py`（1 目标 + 8 形态）改前 8 PASS / 9 FAIL → 落地 17/0；
  `--red` 准入退回 B 红 + H_MEMBER 偏移 +1 A 红。

## 五、S25 落地结果（2026-12-23；红锁 `24734d0`+`1f0cadd` / 实现 `3698a4b`）

- **1/1 翻转**：`cc/cc.c:hirl_remap_slots` HIRFN=1；`tests/hir_incdec_member.py` 改前
  **8 PASS / 9 FAIL** → 落地 **17 / 0**；`--red` **4 / 0**（准入退回 B 红 + H_MEMBER 偏移恒 +9
  值变异 A 红 + 2 原样重编参照）。`cc/cc.c` 22,419→**22,421 行**（+2 行，仅准入条件与基址校验块
  包裹），bytes 1,218,947，sha16 `2a6602a232b5ef73`；0 新节点/0 新私有编码/0 新函数/不改
  `cc/hir.h`/`cc/hir.c`（复用 `hir_dot_chain_ok` + 既有 `H_MEMBER`/`H_INCDEC`/`H_S_EVAL` 发射）。
- **覆盖/回归**：全表 **2,412 函数 / IR 2,392 = 99.2% / 回退 20**（21−1）；`hir_general_c` **237/0**
  （2392/2412 IR，HIRFB 0）、`hir_dual` **1144/0**（0 改判）、`hir_survey_tool` **20/0**（小扫掠
  1,389 / IR 1,370 / 回退 19 / 13；MIN 15/11 不变；锚仅 `hir_incdec_lv_ok#10` 更新）、
  `hir_backend_purity_lock` PASS、`hir_ast_boundary_lock` 3/0、`cc_ownership_lock` 22/0、
  `test_script_paths` 18/0。
- **门禁/实测**：`diffid` 输入 53 / 基线接受 52（拒 `declit_whitebox.c`）/ 目标文件相同 52 / 不同 0 /
  最终链接 4/4 / ASan·UBSan 0（自编译输入 **1,277,032 B** sha256 `ad83219866d0217f…`）；
  `selfhost_l3.py` 固定点 PASS（stage2≡stage1 + 电池 29/0×2；hermetic 未跑）；`selfhost_heap --tag s25`
  17/0 峰值 **16,219,107 / 50,266,112 = 32.27%**（较 S24 −44,226 tryte / −0.09 点；≤33% 余
  **368,709 tryte / 0.73 点**；解析完成 15,646,734 = 31.1%）；`heap_phase_probe --steps 75000000000
  --tag s25` **61,192,054,849 步 / 532.70 s / 114.87 MIPS** / halted=1，75e9 余 **13,807,945,151 步
  （18.41%）**，较 S24 +7,910,229 步（+0.01%），未触 100e9；阶段 brk 峰值 32,996,287 − base
  16,777,216 = 16,219,071（32.27%），大请求站点 16 / 事件 98 / grew 44 / 合计 12,340,386 tryte /
  maxhole 572,481。
- **隔离全量（S25-5）**：`tmp/routeb/step10/s25 @ a17663f`（`--jobs 4`）**294/294 PASS / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS，962.2 s**（日志 `tmp/w24/s25_full.log`；含新增 `hir_incdec_member.py` 17/0；worktree 内 L3 固定点 541.31 s / 自举堆峰值 517.96 s / W4.1 512.33 s；无源码变化）。
