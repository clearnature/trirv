# X1-T0c 只读盘点（2026-12-18，Phase 1-M4；不写代码）

口径：`tools/x1_preflight.py` 491/513 = 95.7%（两轨不等 0）与 `tools/x1_fallback_classify.py`
（`rows_mdl.json`，**回退 22、UNKNOWN 0**）在 DEF-HIR-NEGCASE-01（`d7ad8f2`）后的当前树实测；
T0 文件集 = [`x1-t0-plan.md`](x1-t0-plan.md) §1.2 的 42 文件口径。

## 一、T0c 现状版图（ABI-1a 之后）

原口径 15 文件 / 82 函数（64 IR + 18 回退）；ABI-1a 解锁 test23_ops_ptr（7/7）与
test29_copy（8/8）后——**T0c = 13 文件 / 67 函数（51 IR + 16 回退）**：

| 文件 | ir/total | 回退函数：标签 |
|---|---|---|
| test02_vector | 4/5 | main: `call-param:agg` |
| test07_overload | 4/5 | main: `bin:mul-lit-chain` |
| test16_operators | 8/9 | main: `bin:mul-lit-chain` |
| test17_ctor_expr | 4/6 | Vecpl×1: `fn:return-type:agg`+`fn:sret`+`var-local:agg`；main: `call-ret:agg` |
| test18_struct_assign | 4/6 | 同 test17 形态 |
| test57_fwd_method | 4/5 | main: `call-param:agg` |
| test59_class_byvalue | 3/5 | makei: `fn:return-type:agg`+`fn:sret`+`var-local:agg`；main: `call-param:agg`+`call-ret:agg`+`var-local:agg` |
| test66_compound_assign | 3/4 | main: `assign-expr:*`×2 + `assign:self-mention` + `bin:mul-lit-chain` + `bin:ptr-arith` |
| test67_incdec | 4/5 | main: `bin:mul-lit-chain` + `incdec` |
| test68_ternary | 3/4 | main: `bin:mul-lit-chain` |
| test73_loop_ctrl | 2/3 | main: `bin:mul-lit-chain` + `incdec` |
| test75_switch_raii | 2/3 | A_dtor: `bin:mul-lit-chain` |
| test77_member_init | 6/7 | main: `call-arg-expr:bin` + `member:agg` + `member:dot-base` + `var-local:agg` |

全语料（77 个降级 C）层面 22 回退的切片表与贪心放开模拟见
[`x1-fallback-classify.md`](x1-fallback-classify.md) §三十/三十一/三十二 与
`tmp/x1_classify/rows_mdl.json`（SMALL 11 函数含 solo 8；AGG-ABI 8 含 solo 4；
AGG-LOCAL 6；SELF 5 含 solo 3；PTR-ARITH 1；CALL-ARG-EXPR 1）。

## 二、负 case 标签扫描（② 修复前后的风险面）

对全部 130 份语料源文件扫 `case <负数>` / `case <数-数>`：**0 命中**。DEF-HIR-NEGCASE-01
（②，`d7ad8f2`）是**潜在风险**不是现役阻断——T0c 的逐字节对拍不因它失效；且发射侧
已修（`hir_dual` 844/0），后续任何带负 case 的语料进入也不再有假绿通道。X1 生产者门禁
`ir_gate_case` 的负 case 拒收条款维持（纯保守，撤与 ④ 同批再议）。

## 三、组归属与处置（对齐用户四层裁决）

| 组 | T0 函数 | 处置 |
|---|---|---|
| 聚合体 ABI（`call-param/ret:agg`、`fn:return-type:agg`、`fn:sret`、`var-local:agg`） | 8（test02/57/17/18/59）+ test77 main（聚合体纠缠） | **层 3，排除出 X1**（用户裁决：X1 之后独立 RFC/milestone；`H_S_COPY` 与 `HirCall.sret_buf` 已在 HIR，缺的是调用约定实现） |
| 纯 `mul-lit-chain`（设计性回退，`mul_chain_cost>12`） | 4（test07/16/68/75） | **MULLIT 待用户单独裁决**——只读确认无堆悬崖依据（[`x1-fallback-classify.md`](x1-fallback-classify.md) §三十），撤回即解锁 |
| 快收敛标签（`incdec`、`assign-expr:*`、`assign:self-mention`、`bin:ptr-arith`、`member:dot-base`、`call-arg-expr:bin`） | 0 个 T0 solo——**全部与 mul 或聚合体共阻断**（test66/67/73/77） | 实施 = 先做标签（`hir_dual` 红锁先行、独立子批），解锁只在与 MULLIT 合并后发生 |
| 超出 T0 的快收敛 solo（test45/test79/test82 main，`assign:self-mention`） | ——（T1 侧文件） | 唯一「无前置裁决即可解锁」的快赢：3 函数 → 494/513 = 96.3%（约 20 行） |

**结论**：T0c 不存在「先实施就能绿」的独立台阶；可交付路径 = ①快收敛标签实施（解锁
超 T0 的 3 个 solo，并为 T0 函数清障）→ ②MULLIT 裁决（解锁 T0 纯 mul 4 + 混合 3）
→ ③聚合体 ABI 8+1 函数维持排除。可达「全函数走 IR」的 T0 文件 = 现 29 + test66/67/73 +
test07/16/68/75 = **36/42**（MULLIT 撤回后）；其余 6 文件（test02/17/18/57/59/77）的
main/方法被聚合体 ABI 阻断，属层 3。

## 四、拆批建议（待用户确认后实施）

| 批 | 内容 | 预计行 | 堆估计 |
|---|---|---|---|
| 快收敛标签（M3 侧 hr_* 实施，独立子批串行） | `assign:self-mention`（solo 3）→ `incdec` → `assign-expr:*` → `bin:ptr-arith` → `call-arg-expr:bin`（member:dot-base 与聚合体纠缠，随 ABI 批） | 每片 20–50，合计 ~180 | +130…360k（720–2,000 tryte/行 × T0b 实测区间） |
| MULLIT（用户确认后） | 撤 `mul_chain_cost<=12` 设计性回退 + `hir_dual` 锁翻绿 + 门禁镜像同步 | ~60 | +40…120k |
| T0c-1/T0c-2 的「40/42 函数」原口径 | **不再成立**——67 函数里 51 个已走 IR；需要新代码的只有 16 个回退函数，其中 9 个属排除/待裁决组 | —— | —— |

堆预算：当前 23,072,391 = 45.91%（`d7ad8f2` 后），48.5% 线余量 1,306,673；快收敛 + MULLIT
全做 ≈ +170…480k，仍在带内；聚合体 ABI 批（X1 后）按独立 RFC 评估。

## 五、②①③④ 修复与放宽后的残余版图（2026-12-18 晚更新）

DEF-HIR-NEGCASE-01（`d7ad8f2`）、DEF-HIR-ASSIGN-HOLE-01（`e0e6d9a`）、DEF-HIR-BIGADD-01
（`c3360eb`）、DEF-HIR-STALE-01（`1b1d18f`，MULLIT 并入）、DEF-HIR-LEAFOK-01（`81fcc9e`）
落地后重跑分类器：**回退 22 → 13、IR 500/513 = 97.5%、UNKNOWN 0**（`x1_preflight` 全 IR
文件 58 → 67）。本盘点 §三 的「快收敛 solo 3（test45/79/82）」已随 mentions 放宽解锁——
**快收敛标签实施批没有剩余可做项**。残余 13 个回退的归属：

| 组 | 函数 | 处置 |
|---|---|---|
| 聚合体 ABI（`call-param/ret:agg`、`fn:return-type:agg`、`fn:sret`、`var-local:agg`、`member:agg`） | 9 | **进 X1 完成范围**（2026-12-18 晚用户裁决推翻旧「X1 之后」口径——X2 后 C 文本路径退役的前提； HirCall.sret_buf 与 H_S_COPY 已在 HIR，缺调用约定实现；只读盘点后定是否 RFC-M4-03） |
| 真依赖形态（值位置 `++`/赋值、`bin:ptr-arith`、`call-arg-expr:bin`——全部 0-solo，与聚合体标签共阻断） | 4 | **X1-T0c-2**（Phase 1 立即：特性实现 + 红锁；覆盖增益在聚合体 ABI 落地后才兑现，因 0-solo 共阻断） |

贪心放开模拟（含聚合体）：AGG-ABI → AGG-LOCAL → SMALL → CALL-ARG-EXPR → SELF →
PTR-ARITH 到 100%，累计估 430 行 / 堆 +309…834k——其中聚合体部分归层 3，非 X1 范围。

## 六、裁决器地面真值 vs 分类器标签（2026-12-18 深夜，T0c-2 开工前实测）

分类器模型未跟上 ④ 的放宽与多形态纠缠——逐文件跑裁决器（mode 0 降级 C + `HIRFN`）后的
**残余真构成**：

| 文件 main | 裁决器 | 真形态（降级 C 实读） |
|---|---|---|
| test67_incdec / test73_loop_ctrl | 回退 | **值位置 ++/--**（`int b = (a++); int c = (++a);` decl-init 与 `while (((i++) < 4))` 条件位，前/后置四种）+ **语句位置指针 ++/--**（`(p++); (p--);`，步长 9） |
| test66_compound_assign | 回退 | **指针 ± 整数**（`bin:ptr-arith`，发射器 H_BIN 无元素缩放） |
| test77_member_init | 回退 | `call-arg-expr:bin`（发射器慢路径名义已收一般实参，仍回退——待取证定形）+ `member:agg`/`var-local:agg`（聚合体纠缠） |
| test45_integration / test79 / test82 main | 回退 | **虚调用 + 异常脚手架**（`(*(struct Base_v **)bp)->run(...)` 间接调用、`__ex_*` if 树、`__dc_1` 动态 Casting）——分类器标 `assign:self-mention` 是顺带标签，真阻断在 T2/T3 形态，**不是快收敛项** |

**结论**：T0c-2 的真特性工作 = ①值位置 ++/--（前/后置 × 取旧/新值）②指针算术（缩放 +
语句位置 ++）③call-arg-expr:bin 取证；test45/79/82 归 T2/T3。分类器残余标签以裁决器为准。

**片 1（值位置 ++/--）设计勘察（2026-12-18 深夜，旧路径 eval N_POSTINC/N_PREINC 实读）**：
旧路径是「旧值/新值寄存器 + 副作用序列」的复合值（post = oldv 装载 + inc_step_add + 写回；
pre = 原地 inc + 新值为结果）。HIR 值 DAG 无「值-副作用」复合形态，逐位置分治：

- **decl-init / 赋值 / 实参位**：语句级解糖可行（`int b = (a++);` → `b ← a` + `a ← a+1`
  两店、无临时；`x = (++a)` → `a ← a+1` + `x ← a`）——**不新增节点**；字节恒等需逐序列
  对拍（IR 两店序 vs 旧路径 oldv 寄存器直存的载荷差），hir_dual 红锁先行逐步逼近。
- **条件位**（`while ((i++) < 4)`、`if ((--a) == 0)`）：副作用嵌在 cond 求值里，`H_S_LOOP`
  的 cond 是纯值节点——解糖要重构循环（字节必发散）或**新 HIR 形态**（cond-带-效果），
  **RFC-M4-03 候选**。
- test67 main 同时含语句位置指针 ++（`(p++); (p--);`，步长 9）——归片 2（指针算术）。

- **解糖的字节恒等边界（实测题，2026-12-18 深夜推演）**：常驻目标的序列数可对齐——
  旧路径 post（常驻）= `ADDI oldv←a; ADDI a←a,d; STORE(b)←oldv` 共 3 条；解糖
  `[tmp←a] + [a←a+d 走目标驱动捷径] + [b←tmp]` 也可 3 条同序。**开放问题 = 寄存器分配**：
  旧路径 oldv 是 `tacq()` 现取 TPOOL 寄存器，解糖的 tmp 若做编译器局部则分配路径不同、
  字节必散；若在 hr_tree_lower 的 N_DECL 定制序列里也走 tacq 时点对齐，则可能同形。
  **红锁实测裁决**：hir_dual 用例（前/后置 × decl-init/赋值）先立，实现按「寄存器时点
  对齐」做，字节不同则升级为 RFC-M4-03 新值节点（H_INCDEC 之类）——两条路的取舍由
  实测定，不再纸面推演。条件位（副作用嵌在 cond）仍归 RFC-M4-03。


## 七点五、片 2b（bin:ptr-arith）镜像目标已勘察（2026-12-18 深夜，未实施）

旧路径 `eval_bin` 的指针算术三分支（cc.c:11627-11680）为 H_BIN 发射器的逐条镜像目标：

- `ptr ± int`（lptr&&!rptr）：缩放右操作数（VMT 运行期步长走 `rt_stride_off` 装载 MUL；
  静态 es 走 `load_imm(SCRATCH,es)` + `MUL t,b,SCRATCH`），再 `ADD/SUB d,a,t`——
  **缩放结果不得落基址寄存器**（`t=(d==a)?tacq():d`，否则原地 MUL 冲掉基址，2026-12-04 实录）。
- `int + ptr`（rptr&&!lptr）：同构，缩放左操作数，`ADD d,t,b`。
- `ptr - ptr`：`SUB d,a,b` 后按 es `DIV d,d,SCRATCH`（元素差）。
- 判据侧撤 `hir_expr_tree` ± 支的 `hir_ptr_arith` 拒绝（限这三形态；`ptr ± ptr` 的 +
  与其它组合仍拒），X1 门禁 `g_bin_op_ok` 镜像同步。

实施为独立子批（红锁：`ptr_add_const` / `ptr_sub_const` / `ptr_diff` / `int_add_ptr`
四用例 + test66 语料），待片 2a 重链收口后开工。

## 七点八、libc_whitebox 分歧诊断（2026-12-18 深夜，片 2b 重放的先决）

片 2b 实现使语料 libc_whitebox 的指针算术函数首次走 HIR，全语料扫描随即抓到一处**既有
潜在分歧**（与指针算术本身无关，是被新覆盖暴露的）：`insert_free` 对静态指针
`TRI_FREE_HEAD` 的常量 0 store——

- legacy：`ADDI t0,zero,0; ADDI a2,t0,0`（常量物化进 t0 → 拷贝进值暂存 a2，两步）；
- HIR：`ADDI a2,zero,0`（一步直写——HIR 全局店路径对常量右值的载荷与 legacy 的
  通用 eval+拷贝序不同）。

修法方向：HIR 的全局/解引用 store 对常量右值镜像 legacy 的两步物化序（或判据侧对
该形态回退），红锁 = libc_whitebox 本身（hir_dual 的 S 段语料扫描就是锁）。
**与片 2b 的关系**：片 2b 的四形态字节恒等已实测达成；本分歧独立成批（DEF-HIR-
GLOBALCST-01 候选）先修，再重放片 2b 实现（实现代码形态已在 7839eb6 之前的
工作区记录可考）。

## 八、片 3（多级点号成员链）实施中途实录（2026-12-18 深夜，未落地已回滚）

红锁（member_chain_value / member_chain_callarg）立红后实施到「资格全过、字节差 2 条指令」
的中途态，发现四个协同改动点与一个未决问题，因上下文收口回滚（cc.c/hir_dual.py 还原到
`613f238`），实测事实留档：

1. **判据三处**：`hir_expr_tree` 的点号支、`hir_assign_stmt_ok` 成员支、`hir_lvalue_addr`
   取址——链中间件是**结构体成员**，值语境的「成员必须字标量」不适用，需要**取址语境**
   助手（已写出 `hir_dot_chain_ok`：变量名走 F3-a-32 口径、成员基址递归）。
2. **第四处**：`hr_lower` 的成员值读（`hir_load(hc,mt,0,m)` 包装点）点号支同样只认
   `N_VAR` 基址——**未改**（这是回滚时漏掉的第五处协同点，下轮先改它再测）。
3. **发射器**：H_MEMBER 递归基址（`rwcopy(hr_emit_expr(n->a))`）天然成立，无需改。
4. **实测分歧**（`h.a.id=5; return h.a.id;` 内嵌汇编文本 diff）：旧路径 = 基址重载
   （`ADDI t0,s0,0; LW t0,0(t0); ADDI a0,t0,0` 三条）+ store；HIR 路径少两条且 return 行
   是 `ADDI a0,zero,0`——**疑似**语义分歧（返回 0？）或文本抽取错位；裸 VM 不吃 .trvo，
   语义验证须走 cpp_ir_dual 式的 runner。**下轮第一件事：修 hr_lower 点号支后重测，
   用 VM 退出码裁决语义，再谈字节对齐。**
5. X1 镜像（cpp_ir_gate.c 的 g_lvalue/g_dot_base_ok 链规则）未动。

## 九、复现（原 §五→§六→§七）

- 版图：`python3 tools/x1_preflight.py`；分类：`python3 tools/x1_fallback_classify.py`
  （逐函数行 `tmp/x1_classify/rows_*.json`）；负 case 扫描：源文件正则
  `\bcase\s+(-\d+|数-数)`（脚本 `tmp/x1neg/t0c_inventory.py`）。
