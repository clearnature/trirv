# S22-0 只读盘点：COMPLIT 9（复合字面量）+ 私有编码边界评估（2026-12-23）

状态：**S22-0 只读盘点完成**（不改主树 `cc/cc.c`）；基线 HEAD `f013a53`（S21 收口，`cc/cc.c`
22,254 行 / sha16 `b939a66cbc9d2b8e`；全表 2,406 函数 / IR 2,367 = 98.4% / 回退 39）。

## 一、目标盘点（9 个，全部卡 N_COMPOUND 及其派生形态）

| # | TU : 函数 | 复合字面量形态 | 阻塞点（survey SITE） |
|---:|---|---|---|
| 1 | `tests/corpus/c11_c23/08_compound_literal.c:main` | `struct P p=(struct P){3,4}`；`sum((struct P){5,6})` | `hir_decl_stmt_ok#16`、`hir_expr_tree#63` |
| 2 | `tests/corpus/c11_c23/27_compound_scalar.c:seven` | `return (int){7};` | `hir_expr_tree#63` |
| 3 | `tests/corpus/c11_c23/27_compound_scalar.c:main` | 标量/嵌套/花括号/实参/取址 `&(int){7}`/指针/转换 | `hir_expr_tree#63`×9、`#31`、`hir_decl_stmt_ok#16`、`hir_self_update_ok#5` |
| 4 | `tests/corpus/c11_c23/28_braces_addr.c:main` | `(struct S){&g,2}`、`(int*){&g}` 及初始化列表取址 | `hir_decl_stmt_ok#16`、`hir_expr_tree#63`×3 |
| 5 | `tests/corpus/c11_c23/29_struct_subobj_copy.c:main` | `(struct P){7,8}`/`(struct Q){...}`/`(struct P[2]){...}` | `hir_decl_stmt_ok#16`×3、`hir_expr_tree#63` |
| 6 | `tests/corpus/c11_c23/30_char_array_str_init.c:main` | `(struct S[1]){...}`、`(struct S){"AB",7}` | `hir_decl_stmt_ok#16`、`hir_expr_tree#63` |
| 7 | `tests/matrix/aggregate_init.c:sh_compound_literal` | `&(struct P){.b={1,2,3}}` | `hir_expr_tree#31`（`N_ADDR` 目标） |
| 8 | `tests/matrix/declarator.c:sh_static_param` | `(int[]){9,0,2}` 作实参 | `hir_expr_tree#63` |
| 9 | `tests/matrix/declarator.c:sh_qualified_array_param` | `(int[]){...}` 作实参（两个） | `hir_expr_tree#63` |

- 9/9 是 C99/C11 6.5.2.5 合法复合字面量；其余 30 个回退不含此形态（S22 后预期回退 **39→30**、
  IR **2,376/2,406 = 98.75%**；小扫掠 36→27 左右，S22-3 实测后调阈值）。
- 09–39 中 S23 VOLATILE 5、S24 VARARG 4、S25 INCDEC 1、S26 OTHER 7、S28 enum-VLA 6、S27 gate 0、
  `_Complex` 7；不在 S22 范围。

## 二、无设计性回退与节点边界（S22-1）

- 复合字面量在旧路径是**表达式级匿名临时对象**：`eval_compound`（`cc/cc.c:11589`）对标量直接求
  `(T)v`；对数组/聚合体在帧内 `SRET_BASE+cx->sret_off` 匿名缓冲先清零、`gen_init_at` 初始化后返回
  首地址；`addr_of`（`cc/cc.c:11202`）对 `&(标量复合字面量)` 额外落缓冲再取址。`untyped_agg_walk`
  （`cc/cc.c:10260`）已为每个 N_COMPOUND 预留缓冲偏移/尺寸（与 sret 同一帧区）。
- S22 目标全是合法 C 形式（标量/指针/结构体/联合体/数组、嵌套、设计器、字符串、取址），无
  `_Complex`/位域/VLA/浮点等设计边界；**不触发“新增 HIR 节点”红线**。
- **编码边界**：既有 HIR 没有复合字面量节点；本片拟复用既有 `H_FRAME` + `H_S_STORE sub=2..5`
  （S17 初始化引擎）+ 一个**新私有值包装 `H_BIN sub=-9`**（`cc/cc.c` 内部约定，不入 HIR 规范）：
  - `sub=-9`：`a=H_FRAME(synthetic slot)`（临时缓冲地址），`b=H_S_SEQ`（零填 + 初始化语句链），
    `ty=表达式类型`；发射顺序镜像 legacy：先保存/设置 TDN/`INIT_TDN_BASE`，发 `b` 初始化序列，
    恢复 TDN 后发 `a` 取地址，返回地址寄存器；`b` 为空时等价于只发地址。
  - 标量值语境（`(int){7}`、`(char){300}`、`(int*){0}`、嵌套）**不建缓冲**：复用 `N_CAST` 的
    lowering/转换判据，返回标量值；仅 `&(标量复合字面量)`（`hir_expr_tree#31`）用 `sub=-9` +
    `H_S_STORE sub=2` 物化后取地址，镜像 `addr_of`。
  - 聚合/数组复合字面量：`sub=-9` + 零填 `H_S_STORE sub=3` + `hr_init_build`（与 S17 本地初始化
    同引擎，支持设计器/嵌套/字符串/聚合体整项拷贝）。
  - 每个 N_COMPOUND 在 lowering 时向 `CG.LOC` 追加合成 `LocVar`（`off=CG.SRET_BASE+cx->sret_off`、
    `adt=目标类型`、`spilled=1`、`is_static=1`），位于 `hr_build_slots` 之前；不引入新节点、不改
    `cc/hir.h`/`cc/hir.c`（`H_BIN sub<0` 在 T1–T12 走既有通用遍历）。私有编码需登记
    `docs/arch/hir-private-conventions.md`；不新增 HIR 节点/子码。
- 风险：表达式求值序与 TDN/`INIT_TDN_BASE` 必须逐字节镜像 legacy（`eval_compound`/`addr_of`）；
  `hir_decl_stmt_ok#16`、`hir_expr_tree#63/#31`、`hir_self_update_ok#5`、`hir_init_list_ok` 的复合体
  分支要同时接；`H_S_STORE sub=3` 需要合成槽的绝对 `off`；`hr_init_build` 初值字符串 `__strocc_k`
  符号已由解析期 strings_layout 登记。若实测出现新节点需求，按硬红线停机评估 RFC-M4-07。

## 三、落地前红锁与验证口径（S22-2 → S22-5）

- 红锁 `tests/hir_complit.py`：9 个目标 HIRFN 钉 + 复合字面量形态矩阵（标量值/嵌套/花括号/转换/
  取址/结构体/数组/字符串/设计器/实参/返回/循环重估/指针 null）三列退出码 + 两轨 `.trv` 逐字节；
  `--red` 至少：准入/降低回收 B 红 + 值/指针/初始化变异 A 红。改前须红（9 目标 + 形态 B 段）。
- 记录：`diffid` 53/52/0+4/4/ASan0、`L3`、`heap`（≤33%）、`phase`（<100e9）、`std_lock`、survey
  全表（2367→2376）与小扫掠阈值、账本新条、隔离全量 291 套后推送。

## 四、S22 落地结果（2026-12-23；红锁 `b017a05` / 实现 `16a5960`）

- **9/9 翻转**：`tests/hir_complit.py` 改前 **17 PASS / 19 FAIL** → 落地 **36 / 0**；`--red` **6 / 0**
  （准入/降低 B 红 + 包装丢初始化/初始化序列不发 A 红）。`cc/cc.c` 22,254→22,327 行（+73），
  sha16 `f812e2b4491ac620`（S22-4 边界内联重构后重测）；0 新 HIR 节点、不改 `cc/hir.h`/`cc/hir.c`。
- **实现/私有编码**：`H_BIN sub=-9` 复合字面量值包装（`a=H_FRAME` 合成槽，`b=零填+hr_init_build
  初始化链`；标量值直走 `(T)v`，标量取址物化）；`H_S_STORE sub=6` 直接 char 数组串声明（镜像
  legacy N_DECL 直接串分支复制后归零；嵌套串仍 sub=4 保留 `gen_init_at` 的 TDN 水位泄漏）。两者
  均登记 `docs/arch/hir-private-conventions.md`（≤2 个私有 sub；S22/M6 方言层不复用）。准入/降低
  内联进既有 `hir_compound_val_ok`/`hr_lower`（不新增边界外 HIR 函数；`hir_backend_purity_lock`
  PASS、`hir_ast_boundary_lock` 3/0，30 函数/42 Node*/6 原型基线不增；survey 锚 `hir_compound_val_ok#7`）。
- **TDN 传递修正（根因）**：`H_S_SEQ` 移除语句间强制 `CG.TDN=0`、`H_S_IF` 分支体不强制归零、
  generic `H_S_STORE` 赋值起止归零，镜像 legacy `N_BLOCK`/`N_IF`/`N_EXPR`；修复 `30_char_array_str_init.c`
  两轨逐字节差（此前 HIR 把嵌套串初始化后水位泄漏清零，导致后续表达式寄存器分配不同）。
- **覆盖/回归**：全表 **2,406 函数 / IR 2,376 = 98.8% / 回退 30**（原 39−9；边界内联重构不新增边界外函数）；
  `hir_general_c` **237/0**（131 文件 / 模式0可编 117 / 两轨逐字节相同 117 / HIRFB 0）、`hir_dual`
  **1144/0**（`sret_compound` 1 例改判启用，1/5 上限内）、`hir_survey_tool` **20/0**（小扫掠 1,389 /
  IR 1,362 / 回退 27 / 16 拒绝点；MIN 23/13；锚 `hir_expr_tree#31/#63` 更新）、`hir_agginit` **67/0**
  （5 复合字面量排除钉移交 S22，仅留 `90_reject_complex`）、`hir_default_gate` **13/0**（回退探针改永久
  `_Complex` 边界）、`hir_stmt` 28/0、`cc_matrix` 167/0、`hir_fallback` 439/0、`hir_static` 25/0、
  `hir_float` 60/0、`hir_local_init` 98/0、`cc_type_unit` 16/0、`cc_vmt_param` 36/0、`hir_word_scalar`
  806/0、`hir_cond_unsigned` 608/0、`hir_arr_2d` 120/0、`hir_str_literal` 132/0、`hir_cmpnd_bitop` 186/0。
- **门禁/实测**：`diffid` 53 / 基线接受 52（拒 `declit_whitebox.c`）/ 目标 52 同 0 异 / 最终链接 4/4 /
  ASan·UBSan 0（自编译输入 1,271,822 B sha256 `316789d733b0592d…`）；`L3` 固定点 PASS（stage2≡stage1 +
  电池 29/0×2）；`selfhost_heap --tag s22c` 17/0 峰值 **16,219,575 / 50,266,112 = 32.27%**（较 S21
  +64,503 tryte / +0.13 点；≤33% 余 368,241 tryte / 0.73 点；解析 15,614,307 = 31.06%）；`heap_phase_probe
  --steps 75000000000 --tag s22c` **60,751,399,054 步 / 533.49 s / 113.88 MIPS** / halted=1，75e9 余量
  14,248,600,946 步（19.00%），较 S21 −1,036,835,389（−1.68%），未触 100e9；阶段 brk 峰值 32,996,755 −
  16,777,216 = 16,219,539（32.27%），大请求 15 / 97 / grew 43 / 合计 12,149,226 / maxhole 605,376，
  无新增悬崖；`selfhost_std_lock` 217/0、`unsafe_block_lock` BASE-A2 31/0、`test_script_paths` 18/0。
- **隔离全量（S22-5）**：worktree `tmp/routeb/step10/s22 @ 02df835`（`--jobs 4`）**291/291 PASS**，943.9 s，
  0 FAIL/XFAIL/XPASS/TIMEOUT/MISS（日志 `tmp/w24/s22_full.log`；worktree 自举堆峰值 16,219,548；主树
  `--tag s22c` 实测 16,219,575 = 32.27%）。
