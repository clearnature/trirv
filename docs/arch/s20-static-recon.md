# S20-0 只读盘点：STATIC 桶、`cc/cc.c:main` 评估与 4 项确认（2026-12-23）

状态：**S20-0 只读盘点完成，停在 S20 开工前**（不改 `cc/cc.c`；按用户停点等确认）。基线 HEAD `70a66f7`
（S19 收口；`cc/cc.c` 22,199 行 / sha16 `ff2b7096ce4e3ad0`）。全表扫掠 `tmp/w24/s20_survey.json`
（新鲜 `tools/hir_fallback_survey.py --out ...`，自检 0 问题）：**2,406 函数 / IR 2,351 = 97.71% /
回退 55（准入 51 + 闸门 4）**，裁决不一致 0。

## 一、S20-0-1：4 项确认回贴

1. **diffid 53 / 基线接受 52 的 1 例**：`tools/diffid.py` 输入恒为 1 self（`cc/cc.c`）+ 5 个顶层
   `tests/corpus/*.c` + 47 个 `cpp/c/*.c` = **53**。基线 `92937f5` 拒收唯一 1 例
   `tests/corpus/declit_whitebox.c`（`UNSUPPORTED: 数据区顶 418619 越过栈基址 262144`；该项是宿主白盒
   探针，不属可编语料），故基线接受 **52**；S19 候选在 52 例上目标文件 52/52 相同、最终链接 4/4、
   ASan/UBSan 0。**无新增拒收、无计数缩水、非 S19 回归。**
2. **55 互斥去重表**（同一函数只归一桶；合计 55；完整依据/清单见 `w22-remaining-reorder.md` §6.1）：
   | 桶 | 互斥数 | 函数/说明 |
   |---|---:|---|
   | S20 真 static（含 main） | 7 | `sh_static_designated`、`sh_uchar_member`、`regname`、`tok_desc`、`lower_function_now`、`tfparse_selftest`、`main` |
   | STATIC 桶内 enum-VLA（非 static） | 6 | `cpp/c`：`ir_call`、`ir_ctor_after_new`、`ir_hoist_one`、`ir_stmt1`、`ir_emit_thunks`、`ir_emit_ctors` |
   | S21 STMT | 9 | `parse_suffixes`×3、`rl_fc`、`pp_process`、`parse_decl`、`parse_decl_simple_adt`、`struct_def_semi`、`parse_program` |
   | S22 COMPLIT | 9 | 6 corpus 复合字面量函数 + `sh_compound_literal` + `sh_static_param` + `sh_qualified_array_param` |
   | S23 VOLATILE | 5 | 4 个 VOLATILE 事件函数 + `addv`（同 `hir_assign_stmt_ok#37` 耦合） |
   | S24 VARARG（gate） | 4 | `cx_errorf`、`printf`、`ir_emit_line`、`lo_printf` |
   | S25 INCDEC | 1 | `hirl_remap_slots` |
   | S26 OTHER | 7 | `33_bool`、`93_bitint`、`sh_bnd_static_negative_zero`、`sh_bitint_small`、`sh_multi_declarators`、`cc/cc.c` 与 `cc/hir.c` 两个 `hv_const_ok` |
   | S27 gate | 0 | S18 已清 2 个 double 返回 gate；现存 4 gate 全在 S24 |
   | `_Complex` 边界 | 7 | 5 个 FLOAT complex + `sh_bnd_local_static_complex` + `90_reject_complex.c:main` |

   **更正**：`STATIC 14` 桶**已包含** `main`（不是额外第 15 个），且含 1 个 complex 边界 + 6 个
   enum-VLA；`COMPLIT 13` 中的 5 个 AGGINIT 与 COMPLIT 8 重复，互斥为 9；`VOLATILE 4` 的
   `hir_assign_stmt_ok#37` 同时解锁 `addv`，互斥为 5；`S27 gate 6` 过时（2 个已 S18 清、4 个在 S24）。
   **`mul-lit-chain 9` 归属**：属 `x1_preflight` 513 函数旧口径（6 mul-only + test66/67/73），当前
   B0 55 中 **0 个** `bin:mul-lit-chain` 事件；MULLIT 已关闭、S25 取消，不计入本表（历史见
   `mul-lit-chain-reassessment.md`）。
3. **私有复用标记**：已建 [`hir-private-conventions.md`](hir-private-conventions.md)（并挂 README）：
   `H_S_COPY.u.slot=1`（声明拷贝）、`H_BIN.sub=-1/-2`（地址选择/rwcopy）及既有 S17 `H_S_STORE.sub=2..5`、
   `H_CONST.sub=-1`、`H_CONV.u.slot=1/2` 等均登记为 `cc/cc.c` **内部约定、非 HIR 规范**；**S22/M6
   方言层不得复用**，需要同类语义走 RFC/规范扩展；`cc/hir.h`/`cc/hir.c` 未改。
4. **`hir_default_gate.py` S22 挂条**：已在 `w22-remaining-reorder.md` §3 S22 后挂条——S22 收口时同步
   更新 `tests/hir_default_gate.py` 回退探针，改绑永久边界 `tests/corpus/c11_c23/90_reject_complex.c:main`
   （`_Complex`，永久回退）或下一个未落形态；不得再用已被切片翻转的 `(int){7}` 探针（S19 全量首跑
   287/288 的 `eecd282` 修正即此类）。

## 二、S20-0-2：STATIC 桶 14 逐函数盘点

| 函数 | 真实形态 | 回退事件 | 归属/处置 |
|---|---|---|---|
| `aggregate_init.c:sh_static_designated` | `static struct P g = { .b[0]=3 }`；读 `g.b[0]/g.a/...` | `hir_decl_stmt_ok#2`（static aggregate）+ `hir_expr_tree#48`（`BASE:struct`，静态结构体成员基址） | **S20 真 static（1/2）** |
| `string_init.c:sh_uchar_member` | `static struct SU s = { "pq",1 }`；`&s` 后经指针读 | `hir_decl_stmt_ok#2` | **S20 真 static（2/2）** |
| `aggregate_init.c:sh_bnd_local_static_complex` | `static _Complex double z = { 5, 6 }` | `hir_decl_stmt_ok#2` + `hir_expr_tree#48` | **`_Complex` 边界，排除 S20** |
| `cc/cc.c:regname` | `static char buf[8]` 作 `snprintf` 实参 | `hir_call_fast_ok#12`（static arg） | **S20 真 static** |
| `cc/cc.c:tok_desc` | `static char nb[48]` 作 `tri_wide_dec` 实参 | `hir_call_fast_ok#12` | **S20 真 static** |
| `cc/cc.c:lower_function_now` | `static char undef_names[64][64]` 作 `scan_undef_node` 实参 | `hir_call_fast_ok#12` | **S20 真 static** |
| `cc/cc.c:tfparse_selftest` | `static const struct {...} C[]`（读成员）+ `static char big[1600]`（作实参） | `hir_call_fast_ok#12` ×6 | **S20 真 static** |
| `cc/cc.c:main` | 3 个 static 标量/指针（见 §三） | `hir_call_fast_ok#12` + `hir_incdec_lv_ok#2` | **S20 真 static（含 main）** |
| `cpp_ir_expr.c:ir_call` | `int args[IR_MAXARGS]`（**enum 常量维度**） | `hir_decl_stmt_ok#2`/`#39`/`#12`（`v->is_vla`） | **enum-VLA 桶，非 static；不纳入 S20** |
| `cpp_ir_stmt.c:ir_ctor_after_new` | 同上 `args[IR_MAXARGS]` | 同上 | enum-VLA 桶 |
| `cpp_ir_stmt.c:ir_hoist_one` | 同上 `args[IR_MAXARGS]` | 同上 | enum-VLA 桶 |
| `cpp_ir_stmt.c:ir_stmt1` | 同上 `args[IR_MAXARGS]`（多组） | 同上 | enum-VLA 桶 |
| `cpp_ir_stmt.c:ir_emit_thunks` | `ExtraVt vts[S_MAX_MEMBERS]` + `args[IR_MAXARGS]` | 同上 | enum-VLA 桶 |
| `cpp_ir_stmt.c:ir_emit_ctors` | `bargs[IR_MAXARGS]`/`margs[IR_MAXARGS]` | 同上 | enum-VLA 桶 |

**根因**：`is_vla_decl_ahead` 把 `[]` 内任何 `TK_ID` 当运行期维度（`IR_MAXARGS` 是 `cpp_ir.h` 的
enum 常量，非宏），`parse_decl_simple_adt` 的 `[` 分支又只收 `TK_NUM`，故这 6 个 cpp 函数落入
`parse_vla_decl`（`v->is_vla=1`）；HIR 准入对 VLA 全拒。**真 static = 7（含 main），complex 1，
enum-VLA 6**——不是 14 个可独立静态目标。

## 三、S20-0-3：`cc/cc.c:main` 单独评估

| 项 | 实测/判断 |
|---|---|
| 函数规模 | `cc/cc.c:21708–22197` = **490 行**；`ir_heap_probe` 当前 AST **2,924 节点**（全表 143,640 的 2.0%，第二大；最大 `hr_emit_expr` 3,522） |
| 静态变量 | **3 个**（`cc/cc.c:21780`）：`static char **TRVO_PATHS; static int NTVOP, CAPTVOP;`；均零初始化标量/指针，无 static 数组/结构体/`static const` 表 |
| 存储期依赖 | 全部经既有 `hoist_static_walk` 提升到 `HGLOB` BSS；无初值表达式/全局数据布局变化；主入口仍走同一 `cg_out`/导入路径 |
| 阻塞站点 | 仅 2 条：`hir_call_fast_ok#12`（静态局部作实参，如 `grow(TRVO_PATHS,&CAPTVOP,NTVOP,...)`）+ `hir_incdec_lv_ok#2`（`NTVOP++`）；无 STMT/其他类事件 |
| 改动面 | `main` 源码 **0 行改动**；仅 S20 通用 static 实参/静态标量自增准入（`hir_call_fast_ok`/`hir_incdec_lv_ok`）；不新增节点/sub，无需 `cc/hir.c` 改动；预计 main 专有增量 ≤15 行（共享 static 支持总估 40–80 行） |
| 堆/步数风险 | `main` 的 HIR 树 V1 上界 2,924×10 字×9 = **263,160 tryte（0.52% 容量）**；当前距 33% 线余 **580,723 tryte / 1.16 点**，理论可容纳；无 static 数据/标签表变化（`add_label` 倍增风险低），但主树 HIR 分配是瞬态、须 S20-4 `selfhost_heap` + `heap_phase_probe` 实测；若 >33% 可仅把 main 推迟；L3 当前 60.32e9、余 14.68e9（19.57%），S19 36 函数曾 −3.24%，main 单项须实测 |

**建议**：按用户决策树（改动面 <50 行）**纳入 main**，但修正后的目标口径是
**7 个真 static 函数（已含 main）**，不是 15；若后续 heap 探针越 33% 再降级为 6（main 推迟）。

## 四、S20-0-4：IR 节点/私有 sub/验校需求

- **真 static 7**：**0 新节点、0 新私有 sub、0 `cc/hir.c` T1–T12 改动**。复用既有
  `H_SYM`/`H_LOAD`/`H_MEMBER`/`H_FRAME`/`H_INDEX`/`H_INCDEC`/`H_S_EVAL`/`H_CALL`；实现面预计为：
  `hir_call_fast_ok#12` 收静态局部实参、`hir_incdec_lv_ok#2` 收静态标量/指针自增、
  `hir_decl_stmt_ok#2` 收 hoisted static aggregate（`v->g` + `dinit` 已由 hoist 清空）、
  `hir_expr_tree N_MEMBER`/`hir_lvalue_addr`/`hr_lower N_MEMBER` 静态结构体基址走 `H_FRAME`→`H_SYM`
  分支；静态数组/标量读、`&static` 地址、`H_INCDEC` 的 `H_SYM` 发射路径均已存在。
- **enum-VLA 6**：不是 static 修复可解。若纳入须先解决 6 个 `[IR_MAXARGS]` 的常量维度识别：
  (a) 改 parser 常量维度（`is_vla_decl_ahead`/`parse_decl_simple_adt`）会把 legacy 的 VLA 代码生成改成
  定长数组，**mode0 输出变化 → diffid 52/52 不成立**，须先改基线/验收口径或设计兼容策略；
  (b) HIR 单独接常量维度 VLA 无现有节点/降低支持，可能需新节点或 `cc/hir.c` 放宽，触发 RFC-M4-07 边界。
  **S20-0 建议不进 S20**，另立 VLA/常量维度专项评估；若用户要求 S20 吃下，按停下条件先停。
- **complex 1**：`sh_bnd_local_static_complex` 留在 `_Complex` 边界（与 5 FLOAT + `90_reject_complex`
  合成 **6+1**），不纳入 S20。

## 五、S20-0-5/6：口径建议与停点

- 建议 S20 目标 = **7（真 static，含 main）** → 回退 **55 → 48**，覆盖 **2358/2406 = 98.00%**；
  若 main 推迟则 6 → 回退 49（97.96%）。若另立 enum-VLA 6 后一起做，才到 13 → 42（98.25%）；
  这不是当前 static 实现片的范围。
- 因此原「S20 15/14、回退 40/41」来自双计 `main` + 把 6 enum-VLA 当 static + 把 complex 计入目标，
  **不能直接作为 S20-1 目标数**；请确认采用 **7（含 main）** 还是调整口径（例如分 S20a static 7 +
  S20b VLA 6，或 main 推迟）。
- **停点**：本页落盘后停手，不写 S20-1/S20-2/S20-3；等用户确认目标/边界（尤其 enum-VLA 与 main）再继续。

## 六、S20-1：7 目标无设计性回退逐函数确认（2026-12-23；7/7 通过）

判据：每个目标都是合法 C11 静态存储期对象/取值形态（C11 6.2.4/6.7.8），阻塞是「准入/发射未接」
而非设计性禁止；不含 `_Complex`、位域、不可表达节点或已知设计边界。
1. **`tests/matrix/aggregate_init.c:sh_static_designated`**：`static struct P g = { .b[0]=3 }`——合法静态
   聚合体局部 + 指定初始化器；阻塞 = `hir_decl_stmt_ok#2`（static aggregate）+ `hir_expr_tree#48`
   （静态结构体成员基址）；legacy hoist 已把初值移入全局数据，IR 缺静态基址/声明准入，非设计禁止。
2. **`tests/matrix/string_init.c:sh_uchar_member`**：`static struct SU s = { "pq", 1 }`——合法静态结构体
   局部；`&s` 已走既有 `N_ADDR`；仅声明准入拒 static aggregate，非设计边界。
3. **`cc/cc.c:regname`**：`static char buf[8]` 作为 `snprintf` 实参——合法静态数组作实参（数组退化首地址）；
   仅 `hir_call_fast_ok#12` 未接 static，非设计禁止。
4. **`cc/cc.c:tok_desc`**：`static char nb[48]` 作为 `tri_wide_dec` 实参——同上，静态数组实参。
5. **`cc/cc.c:lower_function_now`**：`static char undef_names[64][64]` 作 `scan_undef_node` 实参——
   合法静态二维数组退化指向行数组，仍只卡 static 实参准入。
6. **`cc/cc.c:tfparse_selftest`**：`static const struct {...} C[]` 读成员 + `static char big[1600]` 作
   实参——合法静态常量表/缓冲；读成员已可降级，只卡静态数组实参准入。
7. **`cc/cc.c:main`**：3 个 local static（`char **TRVO_PATHS`、`int NTVOP`、`int CAPTVOP`，零初始化）；
   仅 `hir_call_fast_ok#12`（`grow(TRVO_PATHS,&CAPTVOP,NTVOP,...)` 类静态实参）与
   `hir_incdec_lv_ok#2`（`NTVOP++`）；均经既有 `hoist_static_walk` 提升全局，非静态数据布局/设计边界。

**结论**：7/7 合法 C 静态对象/取值形态，无设计性回退；需求 = 通用 static 实参准入 + 静态标量自增准入
+ 静态聚合体声明/成员基址（现有 `H_SYM`/`H_FRAME`/`H_MEMBER`，0 新节点/0 新 sub/不改 `cc/hir.c`）。
## 七、S20 落地结果（2026-12-23；确认 `36c8db8` / 红锁 `50a343a` / 实现 `b440153`）

- **7/7 翻转**：7 个真 static（含 `cc/cc.c:main`）全部 HIRFN=1；`tests/hir_static.py` 改前
  **13 PASS / 12 FAIL** → 落地 **25 / 0**；`--red` **6 / 0**（3 条准入退回 + 1 条成员偏移值变异）。
- **实现**：`cc/cc.c` 22,199 → **22,231 行**（+32 行），sha16 `201eca4fb54ce5f7`；**0 新节点、0 新
  私有 sub、0 `cc/hir.c` 改动**（复用既有 `H_SYM`/`H_LOAD`/`H_MEMBER`/`H_FRAME`/`H_INDEX`/
  `H_INCDEC`/`H_S_EVAL`/`H_CALL`）。`main` 纳入成功，未触发 `add_label` 台阶、无需回滚；6 个 enum-VLA
  留 S28，`sh_bnd_local_static_complex` 留 `_Complex` 边界（7 合成 6+1）。
- **覆盖复测**：全表 **2,406 函数 / IR 2,358 = 98.00% / 回退 48**（S19 55 − 7）；`hir_general_c`
  **237/0**（117 文件两轨逐字节相同 / HIRFB 0）、`hir_dual` **1144/0**（0 改判）、`hir_survey_tool`
  **20/0**（小扫掠 1,389 / IR 1,350 / 回退 39 / 拒绝点 20）、`hir_agginit` 72/0（S19 排除 `main` 钉
  移交 S20）、`cc_matrix` 167/0、`hir_float` 60/0、`hir_local_init` 98/0、`hir_fallback` 439/0。
- **四道门 / 实测**：`diffid` 输入 53 / 基线接受 52（拒 `declit_whitebox.c`）/ 目标相同 52 / 不同 0 /
  最终链接 4/4 / ASan·UBSan 0（自编译输入 1,261,837 B sha256 `b946e51a922438b6…`）；`L3` 固定点
  PASS（stage2≡stage1 + 电池 29/0×2）；`selfhost_heap --tag s20` 17/0 峰值 **16,092,270 /
  50,266,112 = 32.01%**（较 S19 +85,176 tryte / +0.17 点；≤33% 余 495,546 tryte / 0.99 点；解析
  15,605,424 = 31.05%）；`heap_phase_probe --steps 75000000000 --tag s20` **61,040,923,444 步 /
  554.85 s / 110.01 MIPS**（并行时测）/ halted=1，75e9 余量 13,959,076,556 步（18.61%），较 S19
  +721,089,346 步（+1.20%），未触 100e9；阶段 brk 峰值 32,868,406 − 16,777,216 = 16,091,190
  （32.01%），大请求站点 15 / 事件 96 / grew 46 / 合计 12,558,987 tryte / maxhole 486,954，无新增
  悬崖；`selfhost_std_lock` 217/0、`unsafe_block_lock` BASE-A2 31/0；隔离全量 **289/289 PASS**（990.3 s，worktree `tmp/routeb/step10/s20 @ c21edeb`，日志 `tmp/w24/s20_full.log`；0 FAIL/XFAIL/XPASS/TIMEOUT/MISS）。
