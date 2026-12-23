# S24-0 只读盘点：VARARG 4 个变参函数定义（2026-12-23）

状态：**S24-0 只读盘点完成，停在 S24-1 前**（不改 `cc/cc.c`；基线 HEAD `9d476d1`，`cc/cc.c`
22,327 行 / sha16 `eca353ad230a7e9c`）。全表基线 `tmp/w24/s23_survey_after.json`：**2,406 函数 /
IR 2,381 = 99.0% / 回退 25**（30−5）：enum-VLA 6 + **S24 VARARG 4** + S25 INCDEC 1 + S26 OTHER 7 +
`_Complex` 7。

## 一、目标清单（4 个变参函数定义）

| 目标 | 位置 | 函数体形态 |
|---|---|---|
| `cx_errorf` | `cc/cc.c:59`（void，`const char *fmt, ...`） | `va_list ap;`、`va_start(ap,fmt); vfprintf(stderr,fmt,ap); va_end(ap);`、`if(!CX.err_bad){...}`、`if(++CX.err_cnt>=CX.err_cap) ...`、`CX.err_bad=1;` |
| `printf` | `cc/stdio.c:93`（int，`char *fmt, ...`） | `va_list ap;`、`va_start(ap);`（单参形式）、while/if、`va_arg(ap,int/unsigned/char*)`、`va_end(ap);` |
| `ir_emit_line` | `cpp/c/cpp_ir_emit.c:51`（void，`const char *fmt, ...`） | `va_list ap;`、两次 `va_start(ap,fmt)`/`va_end(ap)`、`vsnprintf(NULL,0,fmt,ap)`、`lo_alloc`/`realloc`、`IR_LINES[IR_NLINE++] = buf;` |
| `lo_printf` | `cpp/c/cpp_lower_emit.c:23`（char*，`const char *fmt, ...`） | `va_list ap;`、`va_start(ap,fmt); vsnprintf(NULL,0,fmt,ap); va_end(ap);`、第二次 `va_start`/`vsnprintf`/`va_end` |

基线探针记录 4/4：`ir=0`、**`hb=10111`（第二位 = `hbase` 的 `!f->fx->variadic` 为 0）**、`ev=[]`——
函数级闸门先短路，函数体尚未进入准入遍历，所以没有拒绝事件。

## 二、阻塞点（源码核对）

1. **函数级闸门**：`gen_func` 的 `hbase = ... && !f->fx->variadic && ...` 一行拒绝所有变参函数定义
   （`cc/cc.c:17432`）；4 个目标均卡在这里。
2. **va_list 声明准入**：`hir_decl_stmt_ok` 无初值局部声明要求 `hir_scalar_word || struct_of || array`；
   `va_list` 是申请的不透明 `TY_OPAQUE(va_list)`（`is_va_list_t`），被拒。
3. **va_start / va_end 语句**：`hir_expr_stmt_ok` 对 `N_VASTART`/`N_VAEND` 无分支，落入
   `hir_expr_tree` 拒绝。
4. **va_arg 表达式**：`hir_expr_tree` 无 `N_VAARG` 分支（`hir_expr_tree#24` 等非二元兜底拒绝）；
   `expr_type_calc` 亦无 `N_VAARG` 分支，默认按 `int` 标注（`char*`/`unsigned` 结果类型会失真）。
5. **调用实参/形参**：`hir_call_fast_ok` 的形参类型判据与局部实参判据只认 `hir_scalar_word`，
   拒绝 `va_list` 形参（`vfprintf`/`vsnprintf` 第三/四参）和 `va_list` 局部实参（`ap`）。
6. **降低缺路径**：`hr_lower` 无 `N_VAARG`；`hir_expr_chain_lower` 无 `N_VASTART`/`N_VAEND`。
7. **发射缺路径**：`hr_emit_expr` 无 `H_VAARG`/`H_S_VASTART`/`H_S_VAEND`；`hr_tree_struct_bad` 只认
   树内 lowering 现有的 12 种语句，会拒绝 `H_S_VASTART`/`H_S_VAEND`（`H_VAARG` 已在值表 `need=1`）。

## 三、既有 HIR 资产与实现边界（0 新节点 / 0 新私有编码）

- `cc/hir.h` **已声明** 3 个节点：`H_VAARG`（L69，`a`=va_list 地址，`ty`=结果类型）、
  `H_S_VASTART`（L185，`a`=va_list 地址，`b`=最后具名形参地址）、`H_S_VAEND`（L186，`a`=va_list
  地址）。**不改 `cc/hir.h`、不改 `cc/hir.c`**（`hir_verify` 现有通用规则接受这 3 个节点；不属
  私有 sub 复用，不增私有编码）。
- **帧/序言不需要改**：legacy `gen_func` 已对 `f->fx->variadic` 创建 `__argbase` 隐藏槽（`pscope`，
  `spilled=1`）并在序言把 `t6` 存入该槽；`collect_decls` 已令 `va_list` 局部强制落栈
  （`is_va_list_t`）；`va_list` 槽布局与 legacy 相同。HIR 路径发生在 `gen_func` 建立 `CG.LOC` 之后。
- **降低**：`N_VAARG -> H_VAARG`（`a` 为 va_list 局部的 `H_FRAME`，`ty=cx->fty`）；`N_VASTART/N_VAEND
  -> H_S_VASTART/H_S_VAEND`（`a` 为 `H_FRAME`）。新增的 lowering 辅助仅接收 `HirCtx*`/`Type*`/
  `const char*`，不引入 AST `Node*`（AST 边界锁 30 函数/42 次不变）；降低函数长度：`hr_lower`
  493→497、`hir_expr_chain_lower` 94→97，均 ≤500。
- **发射**：镜像 legacy `eval` 的 `N_VASTART`/`N_VAARG`/`N_VAEND`（`cc/cc.c:12468-12490` 附近）：
  - `H_VAARG`：`pa=喂地址` → `c=tacq(); v=tacq()` → `LW c,0(pa)` → `load_mem(v,c,0,ty)` →
    `ADDI c,c,9` → `SW c,0(pa)` → `ADDI TPOOL[d0],v,0`，`TDN=d0+1`，返回 `TPOOL[d0]`；
  - `H_S_VASTART`：`pa=H_FRAME` → `r=tacq()` → `load_off(r,8,__argbase.off,int)` →
    `if(CG.NFIXED) ADDI r,r,NFIXED*9` → `SW r,0(pa)` → `ADDI r,ZERO,0`（语句前后 `TDN=0`）；
  - `H_S_VAEND`：`TDN=0` → `r=tacq(); ADDI r,ZERO,0`。
  发射辅助拆成 `hr_emit_vaarg` / `hr_emit_vastmt`（HirNode*，无 AST），`hr_emit_expr` 只加 2 行
  dispatch（494→496 ≤500）；纯发射区仍 0 AST `Node*`/0 `expr_type_adt`。
- **准入**：`hbase` 去掉 `!f->fx->variadic`（不新增 return 站点，保持 survey 序号）；
  `hir_decl_stmt_ok` 无初值声明加 `is_va_list_t`；`hir_call_fast_ok` 形参/局部实参加 `is_va_list_t`；
  `hir_expr_stmt_ok` 在既有循环中放行 `N_VASTART/N_VAEND`（须为落栈 va_list 局部，失败仍落原返回）；
  `hir_expr_tree` 将 `N_VAARG` 合入既有非二元返回式（`is_va_list_t` 局部 + 结果类型字标量且非浮点）；
  `expr_type_calc` 增 `N_VAARG -> cx->fty`。

## 四、覆盖/验收口径与风险

- **预期**：4/4 变参定义翻转为 IR（`HIRFN=1`），全表回退 **25 → 21**，IR **2,385/2,406 = 99.13%**；
  剩余 21 = enum-VLA 6 + S25 INCDEC 1 + S26 OTHER 7 + `_Complex` 7。`hir_dual` 改动 0 判据；
  `cc/cc.c` 行数 22,327 → 约 22,418（+91 行），仍 0 新节点/0 新私有编码/不改 `cc/hir.h`/`cc/hir.c`。
- **语义风险**：`va_start` 用 `CG.NFIXED`（定参个数）加 `__argbase`；`ap` 须为落栈局部；`va_arg`
  结果仅收非浮点字标量（目标函数只用 `int`/`unsigned`/`char*`/`int*`）；`va_arg` 步长 9 与 guest ABI
  等宽一致。`printf` 中的 `va_start(ap)`（单参形式）、`ir_emit_line`/`lo_printf` 的重复
  `va_start`/`va_end` 与嵌套调用由三列逐字节+VM 验证。
- **红锁计划**：`tests/hir_variadic_def.py`（4 目标 HIRFN=1 + 跨文件两轨 .trvo 字节；10 形态
  变参定义 `va_sum_loop`/`va_types`/`va_ptr_deref`/`va_reinit`/`va_str_len`/`va_call_arg`/`va_expr`/
  `va_cond_break`/`va_return_direct`/`va_ternary` 宿主/模式0/IR 三列退出码 + 两轨 .trv 逐字节 + f
  HIRFN=1；改前基线预计 **13 PASS / 14 FAIL**；`--red` 3 准入退回（hbase/va_start 语句/va_arg 准入）
  + 2 值变异（H_VAARG 步长 9→18、H_VAARG 结果置 0））。
- **长门禁**：`diffid`（53/52/0 + 4/4/ASan 0）、`selfhost_l3` 固定点、`selfhost_heap --tag s24`
  峰值 ≤33% 红线、`heap_phase_probe --steps 75000000000 --tag s24`（≤100e9 红线；75e9 余量）；
  `selfhost_std_lock`/`hir_ast_boundary_lock`/`hir_backend_purity_lock`/`test_script_paths`。
- **停点**：本页落盘后不进入 S24-1/2/3；按 S24-1 确认口径继续。

## 五、S24-1：4/4 无设计性回退确认（2026-12-23）

判据：4 个目标均为编译器/前端真实使用的 C 变参函数定义（C99/C11 6.5.2.2 变参原型 + 内建
`va_start`/`va_arg`/`va_end`），阻塞在准入/降低/发射未接线，不是设计性禁止，也不引入新语言语义。
1. **`cc/cc.c:cx_errorf`**：统一诊断出口；`va_list ap; va_start(ap,fmt); vfprintf(stderr,fmt,ap);
   va_end(ap);`。合法变参定义；阻塞 = `hbase` 变参闸门 + va_list 声明/va_start/va_end 准入 +
   `va_list` 实参/形参准入 + 无降低/发射路径。
2. **`cc/stdio.c:printf`**：guest libc 格式化输出；`va_start(ap)` 为编译器内建既有的单参形式，
   `va_arg(ap,int/unsigned/char*)` 与 `va_end(ap)` 均为既有解析/旧路径语义。阻塞同上；无新语义。
3. **`cpp/c/cpp_ir_emit.c:ir_emit_line`**：HIR 文本行输出；`va_start(ap,fmt)`/`va_end(ap)` 各两次、
   `vsnprintf(NULL,0,fmt,ap)` 与 `IR_LINES[IR_NLINE++] = buf;`。阻塞 = 变参闸门 + va 内建路径 +
   `va_list` 实参准入；其余形态已是既有 HIR 面。
4. **`cpp/c/cpp_lower_emit.c:lo_printf`**：lower 诊断/字符串格式化；`va_list ap;` 两次
   `va_start`/`vsnprintf`/`va_end` 与 `lo_alloc`。阻塞同上。
- **零新节点/零新私有编码**：`cc/hir.h` 既有 `H_VAARG`/`H_S_VASTART`/`H_S_VAEND` 三个节点
  （L69/L185/L186）即覆盖；`cc/hir.c` 不改；不改 `H_S_STORE`/`H_BIN` 私有 sub；不改 legacy 路径。
- **验收口径**：`tests/hir_variadic_def.py` 4 目标 HIRFN=1 + 10 个变参定义形态三列（宿主 clang /
  模式 0 / IR 退出码、两轨 .trv 逐字节、f HIRFN=1），改前基线预计 13 PASS / 14 FAIL；落地后
  27/0，`--red` 5 变异。全表预期回退 25→21、IR 2,385/2,406 = 99.13%；其余门禁与红线同 S23。

## 六、S24 落地结果（2026-12-23；红锁 `a022a16` / 实现 `76a95bd`）

- **4/4 翻转**：`tests/hir_variadic_def.py` 改前 **13 PASS / 14 FAIL** → 落地 **27 / 0**；`--red` **7 / 0**
  （3 条准入退回 B 红 + 2 条值变异 A 红，另 2 条原样重编参照通过）。4 个变参定义
  `cc/cc.c:cx_errorf`、`cc/stdio.c:printf`、`cpp/c/cpp_ir_emit.c:ir_emit_line`、`cpp/c/cpp_lower_emit.c:lo_printf`
  全部 `HIRFN=1`；**0 新 HIR 节点 / 0 新私有编码**，复用既有 `H_VAARG`/`H_S_VASTART`/`H_S_VAEND`，
  **不改 `cc/hir.h`/`cc/hir.c`**；`cc/cc.c` 22,327→**22,419 行**（+92 净；+3,296 B），sha16
  `299b15ff687cb650`（新增 6 个 C 前端内部辅助：`hir_va_state_ok`/`hir_vaarg_ok`/`hr_va_stmt_node`/
  `hr_vaarg_node`/`hr_emit_vaarg`/`hr_emit_vastmt`；`hr_emit_expr` 494→496、`hr_lower` 493→497 均 ≤500；
  AST 边界 30 函数/42 次/6 原型不变；发射区 0 AST `Node*`/0 `expr_type_adt`）。
- **覆盖/回归**：全表 **2,412 函数 / IR 2,391 = 99.1% / 回退 21**（总数比 S23 多 6 个新 helper 函数；
  IR +10 = +6 helper +4 目标；回退 25→21）；`hir_general_c` **237/0**（文件 131 / 模式0可编 117 / 两轨逐字节相同 117 /
  HIRFB 0；2412 函数中 2391 走 IR）；`hir_dual` **1144/0**（0 改判）；`hir_survey_tool` **20/0**（小扫掠
  1,389 / IR 1,370 / 回退 19 / 13 拒绝点；MIN 15/11；锚 `hir_decl_stmt_ok#4`、`hir_call_fast_ok#10/#17`、
  `hir_expr_tree#63` 更新）；`hir_variadic_call` 157/0（既有变参调用锁的 helper 变参定义同步走 IR 验证通过）、
  `hir_complit` 36/0、`hir_stmt` 28/0、`hir_static` 25/0、`hir_agginit` 67/0、`hir_default_gate` 13/0、
  `hir_float` 60/0、`hir_local_init` 98/0、`hir_fallback` 439/0、`hir_backend_purity_lock` PASS、
  `hir_ast_boundary_lock` 3/0。
- **门禁/实测**：`diffid` 输入 53 / 基线接受 52（拒 `declit_whitebox.c`）/ 目标文件相同 52 / 不同 0 / 最终链接
  4/4 / ASan·UBSan 0（自编译输入 **1,276,860 B** sha256 `251df24e0b1e4e98…`）；`selfhost_l3.py` 固定点 PASS
  （stage2≡stage1 + 电池 29/0×2；hermetic 未跑）；`selfhost_heap --tag s24` 17/0 峰值 **16,263,333 /
  50,266,112 = 32.35%**（较 S23 +96,552 tryte / +0.19 点；≤33% 余 **324,483 tryte / 0.65 点**；解析完成
  15,644,907 = 31.1%）；`heap_phase_probe --steps 75000000000 --tag s24` **61,184,144,620 步 / 548.03 s /
  111.64 MIPS** / halted=1，75e9 余 **13,815,855,380 步（18.42%）**，较 S23 +431,052,278 步（+0.71%），
  未触 100e9；阶段 brk 峰值 33,040,513 − base 16,777,216 = 16,263,297（32.35%），大请求站点 16 /
  事件 98 / grew 44 / 合计 12,340,170 tryte / maxhole 618,534（较 S23 maxhole 552,744 增，但仍距
  33% 红线 324,483 tryte，重点盯下一篇）。**余量提醒**：峰值 32.35% 已高于 S23 的 32.16%，后续片须每次复测，
  超过 33.00% 即停下排查（当前未越线）。
- **隔离全量（S24-5）**：`tmp/routeb/step10/s24 @ d3804cf`（`--jobs 4`；含 ownership 登记修复 `d3804cf`）**293/293 PASS / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS，955.0 s**（日志 `tmp/w24/s24_full.log`；含新增 `tests/hir_variadic_def.py` 27/0；worktree 内 L3 固定点 540.91 s / 自举堆峰值 518.07 s / W4.1 511.52 s；首轮仅 ownership 登记锁 1 FAIL（`READONLY_PARAMS` 漏登记 `hir_va_state_ok:name`/`hir_vaarg_ok:name`），补登记并重跑 293/293；无源码变化）。
