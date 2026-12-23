# S23-0 只读盘点：VOLATILE 5（volatile 局部/结构体/形参/指针读）+ 接入设计（2026-12-23）

状态：**S23-0 只读盘点完成**（不改主树 `cc/cc.c`）；基线 HEAD `ec9e69f`（S22 已推送；`cc/cc.c`
22,327 行 / sha16 `f812e2b4491ac620`；全表 2,406 函数 / IR 2,376 = 98.8% / 回退 30）。

## 一、目标盘点（5 个，全部在 `tests/matrix/type_qualifier.c`）

| # | 函数 | 源码形态 | 阻塞点（survey SITE） |
|---:|---|---|---|
| 1 | `sh_volatile_local` | `volatile int v=3; v=v+4; return v;` | `hir_decl_stmt_ok#5`（volatile 标量声明带初值）+ `hir_assign_stmt_ok#37`（volatile 左值赋值） |
| 2 | `sh_volatile_struct` | `volatile struct S s; s.a=1; s.b[0]=2; return ...;` | `hir_decl_stmt_ok#3`（volatile 聚合体无初值声明） |
| 3 | `addv` | `static int addv(volatile int a){ a=a+2; return a; }` | `hir_assign_stmt_ok#37`（volatile 形参赋值） |
| 4 | `sh_const_volatile_ptr` | `volatile int x=1; const volatile int *p=&x; x=*p+6; return x;` | `hir_decl_stmt_ok#5` + `hir_assign_stmt_ok#37` |
| 5 | `sh_volatile_agg_read` | `volatile struct S s; ... first(&s)+s.b[0]` | `hir_decl_stmt_ok#3` |

- 同文件其余形态（`sh_volatile_ptr_write`、`sh_volatile_member`、`sh_const_volatile_ptr` 外的指针/成员
  形态）已在既有双轨内；本轮只收上表 5 个回退函数。
- S23 后预期回退 **30 → 25**、IR **2,376 → 2,381 / 2,406 = 98.96%**；小扫掠面 27→22 左右，S23-3 实测后
  调阈值（S23 目标为 `tests/matrix/type_qualifier.c` 单独 5 函数，红锁改前必红）。

## 二、无设计性回退与节点/编码边界（S23-1）

- 5 个都是 C11 6.7.3/6.2.4 合法的 volatile 对象/访问（求值副作用、每次访问落内存）；无位域/复数/
  VLA/浮点等设计边界。`collect_decls`（`cc/cc.c:13206`）已把 `type_is_volatile(v->adt)` 的局部强制
  `spilled`；老路径 load/store 发射 (`load_mem`/`store_mem`) 对 volatile 就是普通落栈访存（VM 无缓存，
  不产生额外指令）。
- **0 新 HIR 节点、0 新私有 sub、不改 `cc/hir.h`/`cc/hir.c`、无需改发射器**（`H_LOAD.quals` 既有字段，
  emitter 读 `ty` 照常发 LW/LB/SW/SB）；缺的只是三处准入判据把 volatile 当成设计性回退：
  1. `hir_decl_stmt_ok` 无初值分支：`if(type_is_volatile(v->adt)) return 0;` → 允许 volatile 标量/聚合体；
  2. `hir_decl_stmt_ok` 带初值分支：`if(type_is_volatile(v->adt)) return 0;` → 允许 volatile 标量初始化；
  3. `hir_assign_stmt_ok` 局部变量分支：`if(!hir_scalar_word(v->adt)||type_is_volatile(v->adt)) return 0;`
     → 去掉 volatile 拒绝，允许 volatile 标量/形参左值赋值（全局 volatile 左值仍留回退，不在目标）。
- 风险：`hir_expr_tree` 非 static 局部 N_VAR 读已允许 volatile；N_MEMBER/N_INDEX/`N_ADDR` 对 volatile
  聚合体基址现有判据只看 struct/union 与 spilled（`s.b[0]` 走成员→下标分支）；`*p` 读只判字标量。
  若实测出现 lowering 失败或两轨字节差，先按 `hir_fallback`/`hir_dual` 查准再决定是否收紧；不新增节点。
- 不改 `hir.c` T1–T12；`H_S_STORE` 不新增 sub；survey 仅需更新 `hir_decl_stmt_ok#3/#5` 与
  `hir_assign_stmt_ok#37` 锚原文（同序号，常量 `hir_compound_val_ok#7` 等不动）。

## 三、落地前的红锁与验证口径（S23-2 → S23-5）

- 红锁 `tests/hir_volatile.py`：`tests/matrix/type_qualifier.c` 5 个目标 HIRFN 钉=1，非 cc.c 文件两轨
  `.trvo` 逐字节相同；形态矩阵 9 格（volatile 标量读写/`volatile struct` 成员与下标/volatile 形参/
  `const volatile *` 读取/聚合体经指针读/多初始化/复合赋值/负值成员/volatile 指针写）宿主 clang /
  模式 0 / IR 三列退出码 + 两轨 `.trv` 逐字节 + f HIRFN=1。改前须 10 PASS / 14 FAIL。
- `--red`：准入退回（volatile 无初值/带初值/赋值三处）B 红 + 值变异 A 红（≥4 变异）。
- 记录：`diffid` 53/52/0+4/4/ASan0、`L3`、`heap`（≤33%）、`phase`（<100e9）、`std_lock` 217/0、
  survey 全表/小扫掠阈值、账本新条、隔离全量 292 套后推送。若实测越硬红线（新节点 / `cc/hir.c`
  改动 / 堆 >33.00% / L3 ≥100e9 / diffid 差异 / full gate FAIL）立即停并按既有纪律处置。

## 四、S23 落地结果（2026-12-23；红锁 `408def5` / 实现 `4b40ecf`）

- **5/5 翻转**：`tests/hir_volatile.py` 改前 **10 PASS / 14 FAIL** → 落地 **24 / 0**；`--red` **6 / 0**
  （三处准入退回 B 红 + 落栈局部装载清零值变异 A 红）。`cc/cc.c` 22,327 行（不变；三处判据改长，
  +29 B），sha16 `eca353ad230a7e9c`；0 新 HIR 节点/0 新私有编码/不改 `cc/hir.h`/`cc/hir.c`/发射器。
- **覆盖/回归**：全表 **2,406 函数 / IR 2,381 = 99.0% / 回退 25**（30−5；剩余 25 = enum-VLA 6 +
  S24 VARARG 4 + S25 INCDEC 1 + S26 OTHER 7 + `_Complex` 7）；`hir_general_c` **237/0**（131 文件 /
  模式0可编 117 / 两轨逐字节相同 117 / HIRFB 0）、`hir_dual` **1144/0**（0 改判）、`hir_survey_tool`
  **20/0**（小扫掠 1,389 / IR 1,367 / 回退 22 / 13 拒绝点；MIN 18/11；锚 `hir_decl_stmt_ok#3/#5` /
  `hir_assign_stmt_ok#37` 更新）、`hir_complit` 36/0、`hir_stmt` 28/0、`hir_static` 25/0、`hir_agginit`
  67/0、`hir_default_gate` 13/0、`hir_float` 60/0、`hir_local_init` 98/0、`hir_fallback` 439/0、
  `cc_matrix` 167/0、`cc_type_unit` 16/0、`cc_vmt_param` 36/0。
- **门禁/实测**：`diffid` 输入 53 / 基线接受 52（拒 `declit_whitebox.c`）/ 目标文件相同 52 不同 0 /
  最终链接 4/4 / ASan·UBSan 0（自编译输入 1,271,898 B sha256 `a2fc29bc8088ac94…`）；`L3` 固定点 PASS
  （stage2≡stage1 + 电池 29/0×2；hermetic 未跑）；`selfhost_heap --tag s23` 17/0 峰值 **16,166,781 /
  50,266,112 = 32.16%**（较 S22 −52,794 tryte / −0.11 点；≤33% 余 421,035 tryte / 0.84 点；解析
  15,614,145 = 31.06%）；`heap_phase_probe --steps 75000000000 --tag s23` **60,753,092,342 步 /
  543.48 s / 111.79 MIPS** / halted=1，75e9 余量 14,246,907,658 步（19.00%），较 S22 +1,693,288 步
  （+0.003%），未触 100e9；阶段 brk 峰值 32,943,961 − 16,777,216 = 16,166,745（32.16%），大请求
  15 / 97 / grew 43 / 合计 12,149,298 / maxhole 552,744，无新增悬崖；`selfhost_std_lock` 217/0、
  `hir_backend_purity_lock` PASS、`hir_ast_boundary_lock` 3/0、`unsafe_block_lock` 31/0、`test_script_paths`
  18/0。`sret_compound` 等既有改判不变。
- **隔离全量（S23-5）**：`tmp/routeb/step10/s23 @ 439053f`（`--jobs 4`）**292/292 PASS / 0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS，978.4 s**（日志 `tmp/w24/s23_full.log`；含新增 `hir_volatile.py` 24/0；worktree 内 L3 固定点 547.06 s / 自举堆峰值测试 522.16 s / W4.1 516.00 s；无源码变化）。
