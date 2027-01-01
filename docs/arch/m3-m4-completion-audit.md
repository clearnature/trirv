# M3 / M4 完成度审核（2026-12-20，只读实测）

**起因**：用户问「cpp、c 的前端合流完成了吗？M3、M4 任务完成度，进行审核」。
**对照基准**：蓝图 [`ARCH-ROUTE-B-BLUEPRINT.md`](../ARCH-ROUTE-B-BLUEPRINT.md) §4.2 的 M3 / M4 行、
[`M3-M4-PARALLEL.md`](../M3-M4-PARALLEL.md)（F0–F5、W1a–W4、X0–X3）、[`hard-gates.md`](../hard-gates.md)、两份线程文档。
**口径**：状态取自树 `cac846e` 上的实测，不取文档里的状态行（多份已过时，见 §八）。只读，不改代码；探针在
`tmp/x1gateneg/`（`audit_ctype.py`、`audit_x1files.py`、`audit_chir_cov.py`、`audit_pydeps.py`、`audit_hd/`）。

> **验证口径（BASE-A3，2026-12-22）**：本页覆盖率与通过数均为**语料内已测**（分母见各行，套件/命令随行）；
> 不表示全语言或任意输入完备。最新基线：**286/286 PASS（隔离 worktree `w38 @ c62bfc6`，826.5s，日志
> `tmp/w38-full.log`）**，`selfhost_heap` 峰值 **15,959,997 = 31.75%**。口径定义与证据表见
> [`silent-miscompile-catalog.md`](silent-miscompile-catalog.md) §6。
>
> **2026-12-23 现行审核指针**：见 [`m3-m4-blueprint-audit-2026-12-23.md`](m3-m4-blueprint-audit-2026-12-23.md)。本页 §四
> 的「G-M3-1 未开 / M3 退出闸门不成立」与部分看板行是 2026-12-20 快照；W2.3/W2.4 后 M3 三条退出闸门按
> 默认 HIR + HIR 后端纯度口径成立，legacy/parser 164/424 残余另列 RFC-M4-06。

## 一、结论

1. **C / C++ 前端合流没有完成。** 蓝图定义的合流是 M5「`tricpp` 直接发射共享 Typed-HIR，删除 C 文本生成管线」：默认路径仍是
   降级成 C 文本，C 文本管线一行没删，IR 直出是试验轨（`TRV_CPP_IR=1`）。两个前端仍各自独立（`cpp/c` 47 个 .c 共 14,689 行；
   `cc/cc.c` 20,409 行），共享的只有类型 ADT、arena、HIR 头与校验器、`--hir` 后端入口。
2. **M4 没有到退出闸门（2026-12-20 快照）。** 主线 W1a–W3 与蓝图的两条量化闸门（Golden 130 恒等、L1 / L2 自译全绿）成立；但 W4 未做，
   M4 未完成清单里仍归 M4 的 14 行 0 销项（用户规则：清单清零才算 M4 的图建完）。
   **W3.8（2026-12-23）更新**：X2/W4 已落地（W3.7a/b）；M4 仍归的 14 项 **14/14 销项**（§三、§十二），
   17 份 EH TU 按 RFC-M4-01 路径 B 登记至 M5（`M4-pending.md` §待做（M5）），M4 当前子集终验见 §十二。
3. **M3 没有到退出闸门（2026-12-20 快照）。** F0、F1 完成；F2、F3 大半；F4 未开；G-M3-1 未开始；终验未做。蓝图 M3 行的第一条退出闸门
   （启用后全量 C 测试集与 L3 固定点逐字节一致）不成立，而且有静默错编（§六）。
   **2026-12-22 更新**：M3 终验已做（§四）；W2.4-F4 落地 T6/T7/T8/T12，G-M3-1 空链插入点 + 前后校验已落，
   本页 §六 两缺陷已修，§三/§四相关“未做”为 2026-12-20 审核时点快照（后续事实以 `M3-THREAD.md` / 看板为准）。

## 二、三个覆盖率口径（禁止再写成单一「100%」）

| 口径 | 分母 | 读数（`cac846e`） | 说明 |
|---|---|---|---|
| **(a) C++ 直出 IR**（`TRV_CPP_IR=1`，生产者 `tricpp`） | 77 条正例 C++ 语料，按整文件 | **60 / 77 = 77.9%**（去异常 **60 / 60 = 100%**；2026-12-22 W3.3 后） | 不降 17 份 = 带异常处理的 TU 17 份（RFC-M4-01 已受理未实现，路径 B 豁免到 M5）。`test23`/`test29`/`test77` 已由 W3.3 迁入模块集（见 [`w3.3-non-eh-corpus-closure.md`](w3.3-non-eh-corpus-closure.md)）；来源：`tests/cpp_ir_dual.py` 全语料扫描（模块集 47 + 楔子 1 + 扫描 12）与逐文件探针一致 |
| **(b) C 前端 IR 路径消费降级 C**（`TRV_HIR_EXPR=1`） | 77 份 C++ 降级出来的 C，共 513 个函数 | **513 / 513 = 100.0%** | 两轨不等 0；回退分类各切片余量 0。来源：`tools/x1_preflight.py`、`tools/x1_fallback_classify.py`。测的是合成出来的降级 C，代表不了一般 C 程序 |
| **(c) C 前端 IR 路径消费一般 C**（`TRV_HIR_EXPR=1`） | `tests/corpus` / `tests/matrix` / `cc/*.c` / `cpp/c/*.c`，按对象文件、自举包含路径 | **606 / 2,006 = 30.2%** | 开启后 106 份可编文件：100 份两轨逐字节相同、**5 份不同、1 份段错误**（§六） |

(c) 的分组：`tests/corpus` 51 个函数 58.8%；`tests/matrix` 148 个 22.3%；`cc/*.c` 1,241 个 29.3%；`cpp/c/*.c` 566 个 31.8%。
**门禁盲区**：`hir_dual` 的扫掠只到 `tests/corpus/*.c`，`x1_preflight` 只到那 77 份降级 C，都不含编译器自身源码。
C 前端的 IR 路径本身是**选择启用**的（`cc/cc.c` 的判据是 `getenv("TRV_HIR_EXPR")`），默认编译与自举不走它。

## 三、M4 完成度

| 项 | 实测 | 判定 |
|---|---|---|
| W1a / W1b / W2 / W3（类型统一） | `CType` 已是 `typedef Type CType`（`cpp/c/cpp_types.h:15`），构造走 `type_basic / ptr / ref`；census A 185 / B 111 / **C 0 / D 0** / E 393（`tools/cpp_ctype_census.py`） | 完成 |
| X0 覆盖率 | 已合流（`8b35678`） | 完成 |
| 退出闸门：130 条语料降级 C 与 Golden 字节恒等 | `routeb_golden` 20/0、cport lower 77/0（`1ba5d33` 的定向链） | 成立 |
| 退出闸门：L1 / L2 自译全绿 | `selfhost_build` PASS、`selfhost_l2_tcc` 77/53/0 | 成立 |
| 试验轨 X1 | 口径 (a) 60 / 77（非异常 60/60）；T2-b-3 完成；T2-b-4 未做 | 进行中 |
| X2 分级开闸 | W3.7a 默认直出完成（`tricpp` 缺省 HIR；`tests/x2_default_direct.py` 31/0，隔离全量 284/284）；W3.7b 删目录完成（`cpp/src`+`transpiler.py` 7ab0e54） | 完成 |
| W4 退役 `cpp/src` | **已删除（W3.7b，`7ab0e54`）**：`cpp/src/` 7 模块 6,292 行 + `cpp/transpiler.py` 58 行移除；冻结套件独立通过（含 `--red`），零活跃引用；归档标签 `archive/pre-w4-python-oracle @ b3723f7` 保留 | 完成 |
| M4 未完成清单 | **W3.8 已清零（2026-12-23，`c62bfc6`）**：[`M4-pending.md`](../M4-pending.md) 25 行里 11 行已转 M3（保留指针），仍归 M4 的 **14/14 销项**——图 1/2/3/4 + N-M4-5/6/7 + G-M4-4 C++ 当前子集 + 矩阵三项三对应齐；新锁 `musl_boundary_lock.py` 8/0、`debug_info_boundary_lock.py` 6/0，矩阵 167/0；17 份 EH TU 在 §待做（M5）逐份登记、不算销项 | 完成（M4 当前子集；见 §十二） |

仍归 M4 的 14 行：图 1（C23 特性阶段分布、C23 关键字 / 属性语义不变量）、图 2（浮点数据流 Lower 段）、图 3（musl 边界、
不污染核心）、图 4（ABI 边界独立成页的 C++ 侧、调试信息与优化 Pass 的交互）、N-M4-5 / 6 / 7、G-M4-4 的 C++ 侧、
形态矩阵三项（浮点 / C23 / ABI）。

## 四、M3 完成度

| 件 | 实测 | 判定 |
|---|---|---|
| F0 锁与探针、架构页 | 已合流 | 完成 |
| F1 转换判据单一入口 | 转换矩阵 56/0；`G-CONV-MATRIX` 已落地 | 完成 |
| F2 表达式 IR 与机械后端 | `hir_dual` 1144/0；W2.4-①b 后 `expr_type_adt` 225 → 165 次（HIR 准入/降低族 0，预标注 `ast_node_ty`）；**HIR 发射器族 0 AST/0 expr_type_adt**（`hir_backend_purity_lock.py`）；**①c（RFC-M4-04）后 `SYM.FNS`=SymFn 表、`hirl_endfunc`/`gen_func_hir` 0 假 AST、`HirlRec`/容器 0 Node***（`hir_ast_boundary_lock.py` 3/0）；准入/降低 30 函数/42 次 + 6 原型为 AST 边界允许表（逐条理由）；legacy/parser 164 次 + 预标注 1 次保留 | 发射器本体与装载器均达成；仅余 C 前端 AST 边界允许表（只减不增） |
| F3 语句 / 函数 / 模块 IR 与帧槽表 | F3-a 33 片 + ABI-1a、F3-b 三片已落；第二生产者（X1 生产者，模块集 45 文件 / 245 函数）成立；W2.4 后 `farith_slot_walk` 并入 `collect_fn_consts`（`float_slot_node_need`）、`sret_slot_walk` 并入 `untyped_agg_walk`，两独立 walker 撤除（`slot_walk_merge_lock.py`）；`untyped_agg_walk` 本身保留为合并后的验证/编号遍 | 槽表化目标达成（合并入既有遍）；后续可继续向显式 HIR 槽表演进 |
| F4 类型关口 T1–T12 | W2.4-F4 已落地：`cc/hir.c` 补 T6/T7/T8/T12，锁 `tests/cc_hir_f4_lock.py` 25/0（红锁 `a919c89` / 实现 `b9e4c92`）；X1 回归 `cpp_ir_dual` 2057/0、`cpp_ir_gate_negative` 110/0（XFAIL 1）、`cc_hir_verify_lock` 34/0；T11 帧槽校验在 `cc/cc.c` 独立实现 | 完成（F4 子项） |
| F5 ABI 机器可读契约 | 表与三方对照锁已合流（`abi/abi.json`，`tests/abi_lock.py` 2026-12-22 实测 **40/0**） | 表完成；验收记录已回填 |
| G-M3-1 优化 Pass 自噬校验 | **已落地（W2.4，2026-12-22）**：`rec_concat_blocks` 后 `hir_pass_gate` 前后独立校验（`tests/hir_pass_gate_lock.py` 7/0、`--red` 8/0；diffid 52/52 + 4/4、ASan 0、L3 固定点 PASS）；完成依据 `push_w24d @a943feb` 280/280 PASS（2026-12-22） | 完成（历史 2026-12-20 快照行已按页首 2026-12-22 口径同步） |
| M3 终验 | **已做（2026-12-22，隔离 worktree `push_w24d @a943feb`）**：全量 **280/280 PASS（903.0s）**；`selfhost_heap` 17/0 峰值 **19,745,505 = 39.28%**（<60%）；W4.1 16/0；L3 stage2 固定点 PASS（hermetic 默认关）；diffid `a943feb` 输入 53 / 接受 52 / 目标对象 52/52、不同 0 / 链接 4/4 / ASan/UBSan 0；日志 `tmp/push-full-20261222-w24d.log`；账本 259 条 | 完成（M3 退出闸门；语料内已测） |
| 蓝图 §2.2 六子系统拆分 | 改名完成；`cc/cc.c` 仍是 20,409 行单文件 | 未做 |

蓝图 M3 行的三条退出闸门：

- **「启用后全量 C 测试集与 L3 自举固定点逐字节一致」——不成立**：IR 路径选择启用；开启后对一般 C 只覆盖 30.2%，
  且 106 份里 5 份字节不同、1 份段错误（§六）。没有在启用态下整跑全量门禁的记录。
- **「自编译不再经过汇编文本（行池与 `CG.OUT` 的堆占用归零）」——大体成立**：`CG.OUT` 代码引用 0；自举输入 96.4% 的指令
  typed 发射进记录缓冲（[`m3-record-buffer.md`](m3-record-buffer.md)）；余 0.4% 仍经 `emitf` 拼文本，标签 / RAW 记录以文本存；
  「堆占用归零」没有单独读数。
- **「流式编译评估有实测数」——有数，结论是未过**：IR 流式增量 0.30%–0.50%；ADR-48 外推合流后解析点约占堆的 86%——
  是 M5 的前置，尚未满足。

## 五、两个结构性隐患（用户 2026-12-20 裁决时点出）

- **双轨门禁有盲区**：`hir_dual` 1,141/0 却没抓到 `strchr` 的错编和 `cpp_parser_class.c` 的段错误——语料偏合成降级 C，
  覆盖不到编译器自身源码里的真实控制流与寄存器压力。修完两个缺陷后，把 `cc/*.c` 与 `cpp/c/*.c` 的双轨比对接进门禁
  （至少全量跑）。〔已落地：W1.6，`tests/hir_general_c.py`，见 §十一；硬门禁编号 G-HIR-DUALTRACK〕
- **「流式编译 86%」是 M5 合流的硬天花板**：`cc/cc.c` 已 20,409 行、堆水位 46.1%，合流后解析点外推到约 86%。M5 开工前
  必须先裁决流式 / 分段编译与堆架构，再定语言合流形态。

## 六、两个新缺陷（登记在 [`cpp-coverage-matrix.md`](cpp-coverage-matrix.md) #103 / #104；2026-12-20 修复批次已修，见 §十）

两个都要 `TRV_HIR_EXPR=1` 才可达；开关关着时现有生产产物不受影响。审核时 `cc/` 自 `b786bb1` 起未动，所以远端同样存在。
下面的根因表述按修复批次的只读排查更正过（审核初稿把现象写成了根因）；排查另核出两个同源缺陷 #105 / #106。

- **`DEF-HIR-LOOPIDX-SUM-01`（静默错编）**——已修（H1，`ef2e857`）。现象：循环内的 `if` 里 `return (char *)(s + i);` 算成 `s + 0`。
  **根因**：`hr_emit_ptrarith` 在元素大小为 1 时跳过乘法块，而索引寄存器 `t` 只在乘法块里赋值，块外 `t` 一直等于目标临时寄存器 `d`，
  于是发成 `ADD d, base, d`；模式 0 发 `ADD t0, a0, a2`（下标在 `a2`）。`ADD t0, a0, t0` 里 `t0` 恰好是被比较的减法清零的临时，
  这是现象不是原因。最小复现 `tmp/x1gateneg/audit_hd/min1.c`：宿主 exit 2、模式 0 = 2、开启后 = **0**（`HIRFN f 1`）。
  真实实例 `cc/guest_mem.c` 的 `strchr`：同一驱动（`audit_hd/main_gm.c`）宿主 206、模式 0 = 206、开启后 = **6**。
  同文件的 `strrchr` / `strstr` 与其余 4 份差异文件（`cc/cc.c`、`cc/musl.c`、`cc/bchar_libc.c`、`cpp/c/cpp_lexer.c`）逐处归类：
  12 处同根因（全部 VM 实跑确认错值）；`decl_container_init` 的 24 行差异是等价常量物化，不是缺陷。
- **`DEF-HIR-STORE-NULLVAL-01`（段错误）**——已修（H3，`7150c6c`）。现象：`hr_emit_store_stmt` 对空的值节点解引用，
  `cpp/c/cpp_parser_class.c` 模式 0 可编、开启后 rc = −11、无诊断。**根因**：准入判据 `hir_call_fast_ok` 在「局部数组实参」分支
  提前 `return` 整个调用的结论，后面的实参不再检查（#106）；真实实例 `p_classdef` 的
  `if (!name) name = strcpy(nbuf, P_expect("ID", NULL)->val);` 被放行后 lowering 返回空，赋值分支不判空，空值进了存储节点
  （#105 的一处）。只读排查同时核出：同一个洞在其他语句去向不崩、而是**静默丢语句**（声明初始化 / `return`：宿主 120、
  模式 0 = 120、开启后 0，无诊断）——单独登记 #105；后续实参是字符串字面量时在 `hr_lower` 里崩（`repro/min2.c`）。

## 七、裁决（用户 2026-12-20）

1. **两个缺陷立刻修，排在「推送现有提交 + 补查其余差异文件」之后**；不叠在未推提交上动 `cc.c`。按根因独立成笔，
   每笔过堆预算、L3 固定点、diffid、ASan；并把最小复现与编译器自身源码的 `TRV_HIR_EXPR=1` 扫掠接进门禁。
2. **W4 拆成「先解耦活对照，后删目录」**：现在不删 `cpp/src` 与 `transpiler.py`；先把 12 个门禁套件的对照产线切到冻结期望
   或 C 前端自举产物（独立前置小项），真删目录排在 X2 与前置解耦之后。
3. **本审核与两个缺陷入库**（本页）；**T2-b-3（虚根）与新特性推进暂停**，直到基线推清、两个缺陷查明修透。
4. **修复批次（用户 2026-12-20 批准，顺序 H1 → H3 → H2）**：每批独立提交、改前必红改后必绿，动 `cc.c` 必报堆与 L3 固定点 /
   diffid / ASan。H3 先于 H2——趁准入判据还坏着拿它当活红锁，H2 的红锁再在准入层证明坏判据改后直接拒收。
   **硬原则：1 个原子任务 = 1 类动作（只读 / 红锁 / 单根因修复 / 纯文档）= 1 笔独立可回滚提交；凡动 `cc/cc.c` 的任务绝不与
   docs 或新特性混编**（账本条目随代码笔——实现标准锁要求末条贴着当前指纹，不算混编）。
   停报线：堆触 48%（≥ 24,127,733 tryte）、单批净增 > 100k tryte、需要扩 IR 节点。H3 的堆增量（+157,041 tryte）越线后停报，
   用户裁决**接受**（方案一）并直接提交。
5. **三个止损方向**（针对审核点出的四个结构性短板：反馈样本是合成降级 C；双轨选择启用，L1 / L2 / L3 与默认门禁测的是旧路径；
   局部全绿掩盖全局未完成；堆墙约 86%）：
   - 把 `cc/*.c`、`cpp/c/*.c` 的**一般 C 双轨扫掠接进默认门禁**——「能自举 `cc.c` 才是 M3 唯一的硬毕业证，别再盯 513 / 513」；
   - 合流先做「**默认直出 IR（双前端共享后端）**」，不是合并源码；
   - **异常**（17 个带异常处理的 TU）与**流式 / 堆架构**排成独立架构项。

   三条排进六波次计划：Wave 0 基线止血与账面清积压 → Wave 1 C 前端 IR 缺陷定性与止血 → Wave 2 一般 C 覆盖抬升与 M3 硬退场 →
   Wave 3 M4 生产端补齐与旧管线解耦 → Wave 4 流式编译破墙与并行只读工作线 → Wave 5 真·源码层前端合流
   （共 27 个原子任务，各波 3 / 6 / 4 / 8 / 3 / 3）；逐项任务链、关键路径与防虚假完成四件套见 §十一。
   **修复批次收尾之前不接 W1.6（一般 C 双轨扫掠常态门禁）、不回 T2-b-3；W4 目录删除继续挂起。**

## 八、本次审核纠正的过时口径

| 文档 | 过时处 | 现状 |
|---|---|---|
| [`M4-pending.md`](../M4-pending.md) | 状态行停在 2026-12-17 | 补 2026-12-20 状态段 |
| [`M4-THREAD.md`](../M4-THREAD.md) | 「X1 覆盖现 95.7%」「T0c 待开」「下一步 T2-b-2b」；T2-b-2b 未记 | 按 §二 三口径与 `1ba5d33` 补记 |
| [`M4-W4-PREASSESS.md`](../M4-W4-PREASSESS.md) | 「oracle 已冻结」低估耦合 | 补活依赖全清单（§六） |
| [`M3-M4-PARALLEL.md`](../M3-M4-PARALLEL.md) 看板 | M3-06 / M3-07 / M4-08 行旧读数；指引句「X1 覆盖现 95.7%」 | 按实测改写 |
| [`M3-THREAD.md`](../M3-THREAD.md) | 「X1 覆盖 513/513 = 100.0%」 | 改名并标明不是整文件直出覆盖率 |
| `tests/run_all_tests.py` 的 C11 / C23 登记注释 | 可能仍是「39 例 / 浮点 XFAIL」 | 已核：两条标签仍写「39 例」（207–208 行；tri-tcc 列与 trirv_cc 列），实测 40 PASS / 0 FAIL / 0 XFAIL——**登记待清，未改码**（见 §十） |

## 九、方法备忘

- 先核定义再数数：`CType` 是共享 ADT 的别名，数到「393 处 `CType`」不等于类型统一没做。
- 探针要带对照：本次探针连错三次（产物扩展名 `.out` 被当最终程序、包含路径按 `.trv` 判断而对象是 `.trvo`、
  把上一步留下的 `.c` 当失败），每次都靠对照抓出（模式 0 自编两遍逐字节相同；与门禁自己的计数 57 对账；
  `strchr` 的差异用 VM 实跑对宿主）。字节不同的结论一律先做「模式 0 自编两遍」的确定性对照再下。

## 十、修复批次结果（2026-12-20；已随段 41 推送，远端 `b6013f4`，全量 248 套 248/0）

| 笔 | 提交 | 缺陷 | 改前（基线二进制） | 改后 | `cc.c` | 自举堆峰值 |
|---|---|---|---|---|---|---|
| H1 | `ef2e857` | #103 | `tests/hir_ptrarith.py` 209 PASS / 64 FAIL（26 / 34 形态错值） | 273 / 0；`--red` 必红 | 20,411 行 | 23,189,148 = 46.1% |
| H3 | `7150c6c` | #105（含 #104 的崩溃形态） | `tests/hir_fallback.py` 114 PASS / 42 FAIL（两崩、一内部错、九静默返 0） | 156 / 0；`--red` 7 / 0 | 20,495 行 | 23,346,189 = 46.4%（+157,041，用户裁决接受） |
| H2 | `320df03` | #106 | `tests/hir_fallback.py` 211 PASS / 46 FAIL（25 处崩溃形态、21 处 `HIRFB`） | 257 / 0；`--red` 12 / 0 | 20,508 行 | 23,346,936 = 46.4%（+747） |

- **改前红**都在上一笔的树上留证：H1 的红在 `75e6536`（远端基线），H3 的红在 H1 树上，H2 的红在 H3 树上（改前红 211 / 46）。
- **修后 106 份扫掠**（`tests/corpus`、`tests/matrix`、`cc/*.c`、`cpp/c/*.c`；2,010 个函数）：两轨逐字节相同 105 / 106
  （审核时 100 / 106；唯一例外 = `cc.c` 的 `decl_container_init` 等价差异），段错误 1 → 0，「准入放行却降不下去」（`HIRFB`）
  1 → 0，IR 路径函数数 607 不动（三处判据收紧后没有一个原本走 IR 的函数被误拒）。
- **口径 (c) 的读数**因此从审核时的「606 / 2,006、5 异 + 1 段错误」更新为「607 / 2,010、1 处等价差异、0 崩溃」，覆盖率同为 30.2%
  （函数总数与 IR 数的差来自其间 `cc.c` 新增的 H3 结构校验函数，以及审核探针与本扫掠脚本对 `cpp/c` 的函数计数小有出入，
  未逐函数归因）。
- **H2 没有新增机制**：准入层证据直接用 H3 的 `HIRFB` 行（改前出现、改后归零），没有加严格开关。
- **堆**：H2 之后 23,346,936 tryte = 46.4%；距 48% 触发线（24,127,733）余 780,797 tryte，距 48.5% 暂停带
  （24,379,064）余 1,032,128 tryte。按约 1,870 tryte / 净增行计，到 48% 触发线只剩约 418 行净增空间
  （到 48.5% 约 552 行）——Wave 2 抬覆盖率时必须同步做减法，或先解流式 / 堆墙（RFC 是 W4.1，落地在 W5.1）。
- **H3 的红锁在 H2 之后要靠组合变异才有效**：准入修好后，106 份源码、2,010 个函数里再没有「准入放行却降不下去」的函数，
  lowering 失败路径不被任何语料触达；单独回退一处 lowering 守卫时测试全绿（变异自证实测 6 / 6 没抓到）。
  所以 `tests/hir_fallback.py --red` 的 lowering 组每个变异都连带重开准入漏洞——H3 的回退是「准入再放开时」的安全网
  （Wave 2 抬覆盖率会不断放宽准入），红锁必须在那个前提下证明它接得住。
- **定向链（H2 树）**：hir_ptrarith 273 / 0、hir_dual 1141 / 0、x1_preflight 77 文件 513 / 513、两轨不等 0、cpp_ir_dual 2006 / 0、
  diffid 53 例 52 / 0 + 4 / 4 + ASan 0、selfhost_build PASS、L3 固定点 29 / 0 ×2，stage2 ≡ stage1、selfhost_std_lock 215 / 0；每笔提交过提交钩子快车道。

**队列项（登记待办，本笔不做）**

- H3 的发射前结构校验器（`hr_tree_struct_bad` / `hr_val_struct_bad`）改表驱动，候选省 25–40 行 → **堆补偿候选池**。
- **W2.1 的探针工具入库——已入库**（独立一笔，排在 W2.2 第一片之前，不与 `cc.c` 改码混编）：
  `tools/hir_fallback_survey.py`（锚改成「函数内 `return` 序号 + 该语句原文」；`--check` 自检、`--src` 做 what-if 变体、
  `--list-sites` 重对锚）+ 常态锁 `tests/hir_survey_tool.py`（默认 6 / 0、`--red` 12 / 0，各约 4 秒；扫掠面 = 门禁全表
  去掉 `cc/cc.c`，那一份单次编译约 28 秒）。入库版在 W2.1 的指纹上复现了盘点读数：2,270 / 690 / 1,580、分布表与贪心排序
  逐行相同、S1 + S2 的 what-if 1,152。自检还多报出 6 个盘点时归在 OTHER 里没逐条登记的拒绝点，已登记。
- `tests/run_all_tests.py:207–208` 两条 C11 / C23 标签仍写「39 例 / 含 XFAIL 分列」（实测 40 / 0 / 0） → 待清。
- **#107 词法层的转义序列缺口**（2026-12-21 写 W2.2-S3 红锁时宿主列抓到；与 IR 路径无关、两条路同错）：`trirv_cc` 的词法层对
  字符串 / 字符字面量的转义只认 `\n \t \r \0`（反斜杠与双引号靠「转义字符即自身」）——`\a \b \f \v` 被读成字母 a b f v，
  `\xHH` 读成 x 与两位数字（`"\x41"` 是三个字符）、`\ooo` 读错，字符字面量里的 `\x41` 直接语法错（`expect ';' got '41'`）。
  → **已修**（单独成笔：只读盘点 `040648c` / 红锁 `831c0f1` / 锁修正 `f1619a3` / 实现 `92937f5` / diffid 基线前移 `85de545`，2026-12-21）：两个字面量分支
  共用解码助手 `lex_escape`（简单转义、八进制至多 3 位、`\x` 取其后全部十六进制位；未知转义取该字符本身；按字节截断用 `%256u`），+43 / −8 行；
  `tests/lex_escape.py` 四列（含自举列）修前 256 / 80 → 336 / 0、`--red` 11 / 0；与 IR 路径无关（分母 +1，修正后新函数自己走 IR 路径：1,529 / 2,274 = 67.2%）；
  堆 23,676,183 = 47.1%（+30 万是台阶，见 [heap-cliff-case-study.md](heap-cliff-case-study.md)）；L3 固定点 PASS；diffid 差异 = 修复面、基线已前移；
  记录见[盘点页](def-107-lex-escape-recon.md)（文末有更正段）与[同页 §十一末](m3-hir-fallback-survey.md)。
- **#108 隐患：`hr_lower` 二元分支的 `H_OP_MOD` 兜底**（2026-12-21 给 #105 / #106 回归锁挑失败源时实测）：`+ - * / && ||` 之外的
  运算符落到取模——准入有洞时 `& | ^ << >>` 被静默降成取模（值错、`HIRFN 1`、无 `HIRFB`）；原样编译器靠准入层拒收。
  → S7 位运算片开工前先让降低器对不认的运算符返回空（红锁先行、独立成笔）。
- **#109 退化的局部数组名带错类型——已修**（2026-12-21 做 S4 变体 B 的 what-if 时核出：新翻转函数里 `cc/cc.c` 的 `rec_parse_immbase` 两轨字节不同；
  单独成笔，红锁 `60f8d1f` / 实现 `e9c5398`）：`hr_lower` 的 `N_VAR` 局部数组分支把退化成的 `H_FRAME` 写成 `ptr(数组)`（只为过 T11 槽校验），
  按 ty 被指向类型取尺寸的三个消费点全错——指针 ± 整数按整个数组缩放（`char tmp[8]; tmp + 2` = tmp + 16）、被减数在左的指针差除以整个数组的大小
  （`(a - p)` 得 0 而不是 -3）、`*arr = v` 发成字存（char 数组上 `SW` 代替 `SB`：清掉 `arr[1..]` 并越过数组尾）。开关关着时不可达。
  修在类型上（节点带 `ptr(元素)`；T11 多认一种可判定形态），不修在缩放点上——缩放点上「被指物是数组就取元素」会打破真·指向数组的指针
  （`int (*p)[4]`、2-D 全局数组的行指针，已在 IR 路径上且正确），而且碰不到存储宽度。红锁 `tests/hir_arrdecay_arith.py` 改前 740 / 292、改后 1,032 / 0、
  `--red` 5 / 0。钉不到的形态（`&arr + 1`、局部 2-D 数组名、经局部 2-D 数组退化出的行指针——今天在准入层回退）：哪一片放进来就在那一片补格。
- **#110 两个指针的 `>` 作值时按指针差发射——已修**（2026-12-21 写 S5 `&arr[i]` 的红锁时形态探针核出；减到不带 `&` 的写法后 HEAD 的选开路径上
  就可达；单独成笔，红锁 `212905f` / 实现 `b1170af`）：`hr_emit_ptrarith` 只读 `n->sub` 不看 `n->op`，而 ICMP 节点的 sub 是 HirCmpOp、
  H_CMP_GT = 4 = H_OP_SUB——`int a[8]; int *p = a + 5, *q = a + 2; return p > q;` 宿主 / 模式 0 = 1、IR 路径 = 3（`(p − q) / 9`），
  `q > p` 得 −3——假比较成真（`if(q > p && q == q) return 1;` IR 路径返回 1）。只在比较结果当值用时发生；比较本身就是条件时走
  `hr_brfalse` / `hr_brtrue` 的比较快路径，是对的。扫掠面里没有值位置的指针 `>`（条件位置的有一处），所以双轨门禁两轨逐字节相同、没报。
  修法：一行 `if(n->op!=H_BIN) return -1;`（到得了这里的只有 BIN 与 ICMP）。红锁 `tests/hir_ptr_cmp.py`（5 种被指向类型 × 10 种值位置 +
  int 专属 1 格 + 34 对照，84 格——提交时 68 格，推送前排雷核出四个比较运算符的值位置只有真方向、指针复合赋值没钉，实现笔补 16 格）
  改前 404 / 100、改后 504 / 0、`--red` 五变异 6 / 0。准入不变。推送前另核：`->sub` 读取 89 处只有这一处未守卫；守卫不误伤指针的
  复合赋值 / ++ / --（18 格三列一致）；分母 2,271 → 2,273 是 S4 的两个查表函数；#107 定性为静默错编（插在 S5 前）。
- **探针工具：`hir_self_update_ok` 第 10 条按运算符再分**（2026-12-21 对齐 S2 / S3 两份采集时核出）：`a = a + 含字符串的表达式`
  与 `a = a & b` 落到同一条 `return`、都记成 BITOP，同一个阻塞记了两类——贪心模型的「上限」因此对 S3 低估了 19（+177 对实测 +196）。
- **W2.2 后续的裁决（用户 2026-12-21，S5 只读诊断之后）**：S5 不单独落地、并进 S6；顺序 S6 → S8 → S9 → S10，位运算并入 S9，#108 先修；
  W4.1（RFC 立即起草 → 评审由用户拍板 → 实现先于 S6、不并行；验收堆 ≤ 45%）排在 S6 之前；探针模型缺陷（`hir_self_update_ok#10 / #5` 不挡路
  却算进位运算类）与测试脚本路径两件先修（各成 tools 笔），**探针修好之前 S6–S10 的收益估计不作数**；到 95% 不是 5 片、是 10 片以上。
  诊断全文与裁决见[同页 §十二](m3-hir-fallback-survey.md)；#107 的台阶归因见 [heap-cliff-case-study.md](heap-cliff-case-study.md)。
  两件先修都已落地并推送：探针模型修正（BITOP 159 → 4；`--relax` 准入层上限 1,876 = 82.5%，到 95% 还差 284）= 段 44
  （[`PUSH-SEGMENT-44.md`](../archive/push-segments/PUSH-SEGMENT-44.md)）；测试脚本路径纪律（`tests/test_script_paths.py`，纪律见
  [hard-gates](../hard-gates.md) G-SCRIPT-PATHS）= 段 45（[`PUSH-SEGMENT-45.md`](../archive/push-segments/PUSH-SEGMENT-45.md)）。
- **门禁设计注记（接一般 C 双轨扫掠门禁 W1.6 时用）——已随 W1.6 落地（2026-12-20，见 §十一 与 `hard-gates.md` 的 G-HIR-DUALTRACK）**：
  - `decl_container_init` 是唯一的两轨差异且已判定等价——门禁要么给它一条**精确到函数签名**的白名单条目（只放行这一处；
    条目必须两轨确实不同且 VM 值对，条目回到恒等即 XPASS，沿用 X1 字节恒等破口白名单的机制），要么另议，不能笼统放行「等价差异」；
    → 按前者做：`tests/golden/hir-dualtrack-whitelist.yaml` 条目 `HIR-DUAL-01`（按函数切块比较 + VM 值探针 + 回到相同即 XPASS）；
  - **环境性 SKIP 与真 PASS 分账**：`wasm_spec_smoke` 在隔离 worktree 里是环境性 SKIP（主树补跑 5 / 0 / 0），
    门禁统计与汇报要把「环境 SKIP」与「真 PASS / 逻辑 SKIP」分开列。
    → W1.6 只管自己这一套：模式 0 就编不了的 14 份单列打印、不计入判据、不算 PASS，另设防真空下限（≥ 110 份文件 / ≥ 2,200 个函数）；
    **全量门禁层面的环境 SKIP 分账仍未做**，留在队列。
- **扫掠面的两个读数要分开写**（W1.6 落地时核出）：修复批次的扫掠（口径 (c) 的 607 / 2,010）对语料组不带包含路径；
  门禁给语料组带上自举包含路径后，`tests/corpus` 模式 0 可编 37 → 45 份、函数 51 → 311（`type_whitebox.c` 150、
  `arena_unit.c` 58、`libc_whitebox.c` 45 等），两轨逐字节相同 45 / 45、HIRFB 0。门禁的全表读数因此是
  **114 份 / 2,270 函数、IR 路径 690 = 30.4%**（棘轮下限 30.3%），与 (c) 的 106 份 / 2,010 不是同一个分母。

## 十一、波次任务链（六波次 / 27 个原子任务；用户 2026-12-20 指令）

> **2026-12-24 执行订正（用户计划）**：W4.1d 已收口（`a5156f1` heap 27.976% ≤28.00%，`ec887b5` A-7 全量 301/301），W5.2 首片已落地并推送（`701cb39`/`05c0d91`，heap 27.950%；全量 302/302 1524.2s）。W5.2 进行中，W5.3 仍阻塞于 W5.2；旧 W5.2/W5.3 行的「堆 ≤48% / ≤48.5%」为 2026-12-22 历史口径，已统一改锚 **每片 diffid 0 + 堆实测、撞 33% 硬停**（不再以 48/48.5 作验收线）。执行计划见 [`w52-execution-plan.md`](w52-execution-plan.md)。
> **状态快照（2026-12-23 复刷新；S20–S28 收口后 / 用户 4 处核账修正）**：27 项 = **完成 20 / 部分或进行中 4（W2.2、W3.2、W4.3、W5.1 整体口径）/ 挂起 1（W3.5）/ 未开始 2（W5.2、W5.3）**（原表 27 项；W5.1 后拆成 W5.1a/W5.1b，逐行 28 行）。
> **W2.2 总账**：S18 FLOAT 28 + S19 AGGINIT 36 + S20–S26 42（7+9+9+5+4+1+7）= **106** = 119 − 13；全表 **2,420 函数 / IR 2,407 = 99.5% / 回退 13**（`_Complex` 7 + enum-VLA 6，0 gate；W4.1b 新增 8 个实现 helper 使分母 2,412→2,420，非语料扩充/非新目标）；S24 新增 6 个 helper 使分母 2,406→2,412；S27 gate 0；S28 维持 13 边界（RFC-M4-07 草案：方案 B 否决、方案 A 暂缓至 RFC-M4-06 Phase 2 后）。
> **堆临界与治理（2026-12-23）**：S26 自举堆峰值 **16,305,714 / 50,266,112 = 32.44%**（复核口径 16,306,327；同属 32.44%），距 33% 仅 281,490–282,103 tryte（0.56 点），**小于单次 `add_label` 倍增 294,912 tryte（0.59 点）**；W4.1b 落地 atom/标签序细块视图 + RECF 拼接流式 slab + atom 哈希增长 1.5×/0.8 负载，峰值 **14,984,109 = 29.81%**（释放 1,321,605 tryte / 2.63 点）；Day1 裁定 W5.2 实质门槛 **≤28%** 未达，转 W4.1c；W4.1c-1 `caa4442` + W4.1c-2/3 `ddb1548` 已落 → **14,240,493 = 28.33%**（距 ≤28% 差 165,982/0.33 点；隔离全量 298/298 PASS）；Day1–2 统一视图只读盘点见 [`memory-table-registry.md`](memory-table-registry.md)、[`heap-phase-probe-trace-design.md`](heap-phase-probe-trace-design.md)；W4.1c 后续暂缓待裁决。
> **2026-12-24 架构蓝图定稿**：见 [`architecture-blueprint-2026-12-24.md`](architecture-blueprint-2026-12-24.md)——六项变更（逐函数流式+Phase Arena+句柄ID、SPLIT-CC 6 模块、单一真值、三态工具链、三层门禁、移植规范+GCC 4.7.4 接力）；三件拍板（有条件重开 RFC-M4-07 方案 A、`_Complex` A1、B 第一刀 `P_WRITE_TEMP+P_LABEL`）；W4.1d 修正版 B/A 轨，B 先合、A rebase；当前 28.33%，W5.2 仍条件绑定实测 ≤28.00%。
> **W4.1**：已完成并推送（红锁 `d881811` / 实现 `c469d3a`，段 47）；峰值 47.10% → 40.87%，降低后增长 4,168,926 → 996,489 ≤ 3^13；W4 路径解锁。2026-12-22 S17 推送前堆修复（`3789331`，账本 254）：S10.5 的堆台阶导致判据 E 曾漂移到 2,397,816；修堆后 **1,209,267 ≤ 3^13**、峰值 **17,591,274 = 35.00%**、W4.1 行为锁 16/0（判据未放宽）。
> **W2.3 / W2.4 / W3.8**：W2.3 已完成并推送（红锁 `2bc5377` / 实现 `e4fa42c`，默认 `TRV_HIR_EXPR` 开启、`=0` 逃生舱；隔离 worktree 全量 **272 / 272 PASS**；默认堆峰值 17,654,850 = 35.1%；L3 固定点 PASS；W4.1 行为锁 16/0；修复 7 套默认兼容缺口）；W2.4 后续已随 W3.x 落地；**W3.8 已完成（`c62bfc6`，M4-pending 14/14，隔离全量 286/286，见 §十二）**。
> **Wave 3–5**：W3.1 与 W3.4 已裁决（方案 A 虚根 / RFC-M4-01 路径 B）；W3.5 挂起；W3.2 部分（T2-b-3 完成、T2-b-4 未做）/ W3.3/W3.6/W3.7/W3.8 已完成并推送（W3.7b `7ab0e54`）；**W3.8 已完成（`c62bfc6`）**；W4.1/W4.2 完成、W4.3 只文档进行中；W5.1a/W5.1b 完成、W5.2/W5.3 未开始（W5.1 整体不宣称完成）。
> **卡点更新**：W3.1/W3.4 已裁决解除；当前实际卡点 = W2.2 剩余 13 边界（`_Complex` 7 + enum-VLA 6）、S28 方案 A 暂缓、W3.2 T2-b-4 未做、W3.5 挂起、RFC-M4-01 17 EH TU 延至 M5、RFC-M4-06 Phase 2/3 未决；W4.1b 已把堆从 32.44% 降至 **29.81%**（距 33% 余 3.19 点）；2026-12-24 用户裁定 W5.2 实质门槛为 **≤28%**（0.19 点不够），当前未达，W4.1c-1/2/3 已落至 28.33%，Day1–2 统一视图只读盘点后 W4.1c 后续暂缓待裁决（Phase2/3 0.96 点且阻断、不进「不做」，留 W5.3/Phase2 后；S28 enum-VLA 归 W5.3/Phase2 后，不塞 W5.2）。
>
> 下表是指令原文的结构化摘录（任务 / 依赖 / 产出与验收 / 停下条件）；历史逐笔记录见 `docs/PUSH-SEGMENT-*.md`、`docs/arch/m3-hir-fallback-survey.md` 与 `docs/progress-ledger.json`。

### Wave 0 · 基线止血与账面清积压（串行，0 改码）

| ID | 原子任务（依赖） | 产出 / 验收证据 | 停下条件 | 状态 |
|---|---|---|---|---|
| W0.1 | 登记审核结论与三列口径（无） | docs-only 笔：`M4-pending.md`、`M4-THREAD.md`、`M4-W4-PREASSESS.md`、看板 M3-06 / 07；强制并列写清 57 / 77、513 / 513、606 / 2,006 与两个新缺陷 | 触发非预期锁失败即停 | 完成（`75e6536`） |
| W0.2 | 隔离 worktree 推送积压（W0.1） | 推 9 笔；全量日志落盘、禁止截断；回执报 PASS / FAIL / XFAIL / SKIP、秒数、远端 HEAD、`0/0` | 任一门禁红即回滚定位 | 完成（246 套全 PASS，远端 `75e6536`） |
| W0.3 | `1ba5d33` 后堆补测 + 注释核查（W0.2） | 只读：tryte、百分比、距 48% / 48.5% / 50% 余量；账本末条源码指纹双核；查 `tests/run_all_tests.py:208` 标签是否过期 | 堆 ≥ 48% 触发预案排查 | 完成（23,188,977 = 46.1%；指纹一致；标签仍写 39 例，登记待清） |

### Wave 1 · C 前端 IR 缺陷定性与止血（M3 止血核心）

| ID | 原子任务（依赖） | 产出 / 验收证据 | 停下条件 | 状态 |
|---|---|---|---|---|
| W1.1 | 拓扑扫其余 4 份差异文件（W0.3） | 只读逐 diff 核对 `cc/cc.c`、`cc/musl.c`、`cc/bchar_libc.c`、`cpp/c/cpp_lexer.c`，归类「同根因踩踏 / 等价指令选择 / 新根因」；差异全表 + 最小复现 | 发现跨模块新根因时标记拆分 | 完成（12 处同根因；`decl_container_init` 等价） |
| W1.2 | 最小化段错误触发语句（W0.3） | 只读缩到最小 `.c`；UBSan / ASan 完整栈 + 精确语法形态 | 复现牵涉多处解析器状态即停报 | 完成（`min2.c` / `min3.c`；另核出静默丢语句与同款判据漏洞） |
| W1.3 | 缺陷红锁先行（W1.1、W1.2） | 回归套件收入 `strchr`（`s + i`）、新抓错编例、崩例；改码前实跑稳定 FAIL | 未修即绿 = 用例没命中路径 | 完成（`tests/hir_ptrarith.py` 209 / 64、`tests/hir_fallback.py` 114 / 42） |
| W1.4 | 修复寄存器踩踏静默错编（W1.3） | 多路径推演后单根因改 `cc/cc.c`，独立提交；红锁转绿 + 宿主 / 模式 0 / `TRV_HIR_EXPR=1` 三方 exit 206 一致 + L3 / diffid / ASan / 堆 | 堆增量 > 100k 或任一门禁红 | 完成（H1 `ef2e857`；273 / 0；堆 23,189,148） |
| W1.5 | 修复 `hr_emit_store_stmt` 空解引用（W1.3） | 独立提交修上游空值来源；出现新的独立根因另拆、不混笔；`cpp_parser_class.c` 零崩溃 + 红锁绿 + ASan / UBSan 0 + L3 / diffid / 堆 | 堆增量 > 100k 或需扩 IR 节点 | 完成，拆成两笔：H3 `7150c6c`（#105 空值不回传）+ H2 `320df03`（#106 准入漏洞）；257 / 0；堆 23,346,936 = 46.4% |
| W1.6 | 常态化「一般 C」双轨门禁（W1.4、W1.5） | 门禁脚本接入 `cc/*.c` 与 `cpp/c/*.c` 的 `TRV_HIR_EXPR=1` 扫掠（基线：0 错编、0 崩、覆盖率棘轮 ≥ 30.2%）；实跑全表输出 + 人为注入错编变异必红 | 耗时失控时拆入 pre-push / 全量车道 | 完成（`78f0a71`，2026-12-20，本地未推送：`tests/hir_general_c.py` 241 / 0、`--red` 6 / 0；扫掠面 128 份、模式 0 可编 114 份 / 2,270 函数全表输出，IR 路径 690 = 30.4%、两轨逐字节相同 113 + 白名单内差异 1、HIRFB 0；约 68 秒，登记快车道 + 全量车道；硬门禁编号 G-HIR-DUALTRACK；`cc.c` 未动，堆沿用 23,346,936 = 46.4%） |

### Wave 2 · 一般 C 覆盖抬升与 M3 硬退场（目标：`TRV_HIR_EXPR=1` 默认化并满足 M3 退出闸门）

| ID | 原子任务（依赖） | 产出 / 验收证据 | 停下条件 | 状态 |
|---|---|---|---|---|
| W2.1 | 回退函数阻塞分布盘点（W1.6） | 只读统计回退函数的 Top 阻塞形态与占比（`corpus` / `matrix` / `cc/*.c` / `cpp/c/*.c` 分列）；按收益排序的切片清单（每片估影响函数数与堆增量） | — | 完成（`f2f4f14`，2026-12-21，本地未推送；[`m3-hir-fallback-survey.md`](m3-hir-fallback-survey.md)：与 `G-HIR-DUALTRACK` 同一张表 114 份 / 2,270 函数，IR 路径 690、回退 1,580 = 闸门拒绝 162 + 准入拒绝 1,418；Top 形态（含它 / 只卡它）字标量口径 800 / 480、字符串字面量 492 / 136、变参调用 390 / 84、成员访问 241 / 56、位运算 208 / 1，四组分列；56 个拒绝点；探针 what-if 实测 S1 字标量口径 +386 → 1,076、S2 条件位无符号比较再 +76 → 1,152，反向丢失 0、新翻转函数两轨字节差异 0、探针判定与参考编译器不一致 0；切片清单 S1–S10 按收益排序（估净增 +120 到 +170 行）；自举路径 `cc/cc.c` 253 → 445 / 948；三变体自举堆峰值实测 23,346,657 / 23,434,848 / 23,385,276（46.45% / 46.62% / 46.52%），自编译耗时 284 / 361 / 412 秒；未改代码与测试，`cc.c` 未动，堆沿用 23,346,936 = 46.4%；文档类读套件 selfhost_std_lock 215 / 0、abi_lock 40 / 0、cc_float_type_sep 16 / 0、gate_impact 15 / 15） |
| W2.2 | 分片抬升一般 C IR 覆盖（W2.1） | 每片 1 类形态：红锁先行 → 实现 → 双轨 0 异 → 堆测 → 独立提交；优先攻占 `cc/cc.c` 自举路径；覆盖率单调递增、L3 / diffid 零回归 | 堆触 48% 或单批偏离 ±5 函数 | **部分/未清零（S18–S26 后）**：S18 FLOAT 28 + S19 AGGINIT 36 + S20–S26 42（7+9+9+5+4+1+7）= 106 翻转，119→13；全表 **2,420 函数 / IR 2,407 = 99.5% / 回退 13**（`_Complex` 7 + enum-VLA 6，0 gate；W4.1b +8 helper 使分母 2,412→2,420）；S27 gate 0；S28 维持 13 边界（RFC-M4-07 方案 B 否决、方案 A 暂缓至 RFC-M4-06 Phase 2 后）；W4.1b 堆 32.44%→29.81%。历史：S1–S17 95.4% / 105。详见 [`w22-remaining-reorder.md`](w22-remaining-reorder.md) §13–§16。 |
  新增 `fn_fixed_nparams` / `hir_call_arg_adt` 两个查表给变参位置落位类型，降低给函数类型带变参标志，发射器对变参被调方强制慢路径并布置 `t6`；
  代码 +20 行——§七原样切片只翻 14（估计漏了「变参实参没有形参类型」一层），补齐后实测目标 +177 = 实测翻转、IR 路径 1,349 → 1,528 / 2,273 = 67.2%、
  反向丢失 0、新翻转两轨字节差异 0；`tests/hir_variadic_call.py` 改前 131 / 26、改后 157 / 0、`--red` 三变异 5 / 0（抓不到的「缺省实参提升」变异体
  已拿掉）；`FLOOR` 0.593 → 0.671、`--red` 6 / 0；堆 23,370,903 = 46.5%；`hir_dual` 一条回退钉改判启用；L3 固定点 PASS、diffid 成立）；**插队修复 #110**（红锁 `212905f`、实现 `b1170af`，2026-12-21，本地未推送：两个指针的 `>` 作值时按指针差发射——
  `hr_emit_ptrarith` 只看 `n->sub` 不看 `n->op`；一行守卫；`tests/hir_ptr_cmp.py` 改前 404 / 100、改后 504 / 0、`--red` 6 / 0；准入不变；
  记录见 [同页 §十一末](m3-hir-fallback-survey.md)）；**插队修复 #107**（词法层转义序列，与 IR 路径无关：盘点 `040648c` / 红锁 `831c0f1` / 锁修正 `f1619a3` /
  实现 `92937f5` / 基线前移 `85de545`，2026-12-21：两个字面量分支共用解码助手 `lex_escape`，代码 +43 / −8 行；`tests/lex_escape.py` 四列修前 256 / 80、
  第一版修复 315 / 21（guest 上 `\x` / 八进制解错，自举列抓的）、修后 336 / 0、`--red` 11 / 0；IR 路径 1,529 / 2,274 = 67.2%、`FLOOR` 不动；
  堆 23,676,183 = 47.1%（台阶）；L3 固定点 PASS；diffid 差异 = 修复面、基线已前移；记录见[盘点页](def-107-lex-escape-recon.md)与
  [同页 §十一末](m3-hir-fallback-survey.md)）；
  **插队修复 #109**（红锁 `60f8d1f`、实现 `e9c5398`，2026-12-21，本地未推送：退化的局部数组名在 IR 路径上带 `ptr(数组)`——指针 ± 整数 /
  被减数在左的指针差 / 以它为地址的存储宽度三个消费点按整个数组取尺寸、静默错编；修在类型上：节点带 `ptr(元素)` + T11 多认「数组槽 + 被指向类型 =
  元素类型」一种、槽自检 5 → 7 例，代码 +6 行；`tests/hir_arrdecay_arith.py`（11 种元素类型 × 15 形态 + 7 对照，对照含 5 个真·指向数组的指针）
  改前 740 / 292、改后 1,032 / 0、`--red` 四变异 5 / 0；准入不变（IR 路径 1,349 / 2,271、`FLOOR` 不动）；堆 23,360,166 = 46.5%；L3 固定点 PASS、
  diffid 成立；记录见 [同页 §十一末](m3-hir-fallback-survey.md)）；前三片完成：**S3 字符串字面量**（红锁 `632c61b`、实现 `79142dd`，2026-12-21，本地未推送：`hr_lower` 加 `N_STR` → `H_SYM`、`hir_expr_tree` 放行，代码 +9 行；探针实测目标 +196 = 实测翻转（§七原估 +177 标成上限，是估计不是上限）、IR 路径 1,153 → 1,349 / 2,271 = 59.4%、反向丢失 0、新翻转两轨字节差异 0；`tests/hir_str_literal.py` 改前 110 / 22、改后 132 / 0、`--red` 5 / 0；`FLOOR` 0.507 → 0.593、`--red` 6 / 0（注入 ② 叠加「字符串降不下去」——S3 之后扫掠面上单独重开 #106 洞不再产生 `HIRFB`）；堆 23,354,289 = 46.5%；连带把 #105 / #106 回归锁的失败源换成值位置的普通赋值（17 种字符串形态挪对照段，257 / 0 → 439 / 0）；提交前整组跑驱动 IR 路径的套件全绿；L3 固定点 PASS、diffid 成立）；**S2 条件位无符号比较**（红锁 `c121fbd`、实现 `a744a32`，2026-12-21，本地未推送：删两处过期判据、代码 −6 行；探针实测目标 +76 = 实测翻转、IR 路径 1,077 → 1,153 / 2,271 = 50.8%、反向丢失 0、新翻转两轨字节差异 0；`tests/hir_cond_unsigned.py` 改前 548 / 60、改后 608 / 0、`--red` 6 / 0；`FLOOR` 0.473 → 0.507、`--red` 6 / 0；堆 23,351,058 = 46.5%；提交前整组跑驱动 IR 路径的套件全绿、无旧期望钉着；L3 固定点 PASS、diffid 成立）；**S1 字标量口径**（红锁 `835112d`、实现 `35fc66f`，2026-12-21，本地未推送：`tests/hir_word_scalar.py` 改前 699 / 107、改后 806 / 0、`--red` 7 / 0；探针实测 IR 路径 690 → 1,076（两版共有的 2,270 个函数；落地后全表 2,271 个、IR 路径 1,077 = 47.4%，`hir_lint_t` 是新函数），翻转 386 = 目标值、反向丢失 0、新翻转两轨字节差异 0；`hir_general_c` 241 / 0、`FLOOR` 0.303 → 0.473、`--red` 6 / 0；堆 23,354,883 = 46.5%；L3 固定点 PASS、diffid 成立、`selfhost_std_lock` 215 / 0；落地记录与各片之后的残余分布见 [`m3-hir-fallback-survey.md`](m3-hir-fallback-survey.md) §十一）。下一片 S4 变参调用（其后 S5 `&arr[i]`）；切片清单与每片开工口径见同页 §七；每片开工前先跑全表 `--check` 与该片变体，改判据前先检索全部测试里钉旧行为的期望（S1 漏在快车道里：`hir_dual` 两条回退钉） |
| W2.3 | `TRV_HIR_EXPR=1` 默认开闸（W2.2） | 默认启用跑通全量 C 测试集 + `cc.c` 自举 S0→S3 固定点逐字节一致；全量 246+ 套 0 FAIL + L3 固定点 PASS + 默认开 / 关对比记录 | 任一字节差异或堆 ≥ 48.5% | 完成（`2bc5377` 红锁 + `e4fa42c` 实现）：`hbase` 默认开、`TRV_HIR_EXPR=0` 逃生舱；长块 `H_S_SEQ` 平衡化；`compile_env_key` 纳入缓存键；7 套默认兼容缺口（VMT、实参个数、`__tint2` 强转、串叶子等）修复；`hir_default_gate` 13/0；`hir_general_c` 2,300/IR 2,195=95.4%；隔离 worktree 全量 **272/272 PASS**（821.6s）；默认堆 17,654,850=35.1%；L3 固定点 PASS；`w41` 16/0 |
| W2.4 | M3 退出闸门尾账清零（W2.3） | 独立小批：① 撤 `expr_type_adt(` 与 `Node *` ② F4（T6 / T7 / T8 / T12）③ 两个 slot walker（86 / 28 行）及余下 0.4% 文本发射 ④ F5 `abi_lock` 40 / 0 验收记账 ⑤ `G-M3-1` 自噬校验 ⑥ M3 终验；机检锁归零 + 各项独立提交 | 任一子项需改 ABI / IR 契约即立 RFC | **完成（2026-12-22）**：1a 盘点确认版 [`w24-removal-inventory.md`](w24-removal-inventory.md)；F4 = `cc/hir.c` T6/T7/T8/T12 + `cc_hir_f4_lock.py` 25/0（红锁 `a919c89` / 实现 `b9e4c92`；X1 回归 `cpp_ir_dual` 2057/0、`cpp_ir_gate_negative` 110/0 XFAIL1、`std_lock` 217/0）；F5 = `abi_lock` 40/0；**G-M3-1 已落** pre/post 独立校验 + 假 Pass 红锁 `hir_pass_gate_lock.py` 7/0（`--red` 8/0；diffid 52/52+4/4 ASan 0、L3 固定点 PASS）；**③c 已落** emitf 10 调用点转 typed NA + `emitf_text_lock.py` 5/0；**①a/①b/①c**：①a 盘点已提交；**①b 已完成（3b3d0c1）**：AST 预标注 `ast_annot_stmt` 填充 `Node.ty`，HIR 准入/降低族 61 次 `expr_type_adt`→只读 `ast_node_ty`（HIR 族 0 次），`hir_type_annot_lock` 4/0（`--red` 6/0）+ `hir_dual` 1144/0 + `hir_general_c` 231/0 + `cpp_ir_dual` 2057/0；**①c 已完成（RFC-M4-04 批准，`a943feb`）**：`SYM.FNS` 迁 `SymFn` 表 + 访问器，去 `hirl_endfunc`/`gen_func_hir` 假 AST、`HirlRec.fnode` 删除；准入/降低 30/42 + 6 原型逐条理由 + `hir_ast_boundary_lock.py` 3/0（`--red` 6/0）；不改 HIR ABI/文本；**③a/③b 已收口**（`farith_slot_walk`→`float_slot_node_need` 并入 `collect_fn_consts`、`sret_slot_walk` 并入 `untyped_agg_walk`；`slot_walk_merge_lock.py`、浮点/聚合/窄化定向锁全绿）；**全量两拍**：首拍 `push_w24 @7748a06` 272/277（5 FAIL，已定位 G-M3-1 暴露的 TRVO `_X`/用户 `tail:` 局部标签重名与账本过期）；根修 `162477f`（`trvo_e2e` 36/0、`cc_trvo_link` 57/0、`cc_fn_addr_static` 56/0、`musl_rewrite_e2e` 7/0）、账本补条（`std_lock` 217/0）后，**复跑 `push_w24b @7fdd65e` 277/277 PASS（865.9s）**；selfhost_heap 17/0（峰值 19,520,730=38.84%）、W4.1 16/0、L3 固定点 PASS（hermetic 未跑）；**本批终验完成；M3 仍余 ①c Node* 边界迁移**；**W2.4-①b 已迁 AST 预标注（3b3d0c1，见上）；终验 push_w24c @ce3325e 278/278 PASS（917.6s），heap 17/0 峰值 19,458,837=38.71%，W4.1 16/0，L3 固定点 PASS，diffid e09a60e 52/52+4/4 ASan 0**；**①c 终验 `push_w24d @a943feb` 280/280 PASS（903.0s），heap 17/0 峰值 19,745,505=39.28%，W4.1 16/0，L3 固定点 PASS，diffid a943feb 52/52+4/4 ASan 0，账本 259 条** |

### Wave 3 · M4 生产端补齐与旧管线解耦（产出：功能性去 cfront——默认直出 IR + 删 Python）

| ID | 原子任务（依赖） | 产出 / 验收证据 | 停下条件 | 状态 |
|---|---|---|---|---|
| W3.1 | `T2-b-3` 虚根布局提案（W1.6） | 只读 ≤ 1 页：对比 vbptr / vbtable 放法、9-tryte 对齐、VTT 切表序、预计净增行与堆增量；方案 A / B 对比 + 堆预算表 | **用户裁决卡点**（拍板后才开工） | **已裁决方案 A（2026-12-22）**：cfront 式前缀虚根（偏移 18）；详细设计 [`t2b3-vroot-layout.md`](t2b3-vroot-layout.md)；实现待 W3.2（红锁先行） |
| W3.2 | `T2-b-3` 与 `T2-b-4` 实施（W3.1） | 模式 0 定布局 → 红锁（未修 `ir=0` 必红）→ X1″ 逐字节镜像，独立分批；黄金 + `cpp_ir_dual` 全绿、diffid / L3 / 堆 ≤ 100k 每片 | 需 RFC-M4-04 或堆撞 48% | **T2-b-3（虚根）完成（2026-12-22）**：方案 A 前缀头 0/9/18；红锁 `tests/t2b3_vroot.py` 基线 18/27 → **45/0**（6 例三面同值 + X1″ 逐字节 + test28/31 兼容 + 布局断言）；`cpp_mode0_golden` 793/0、`cpp_ir_dual` 2062/0、`x1_preflight` 513/513、`selfhost_build`/`l2` PASS；`cpp/c` 净 +85 行，不改 cc.c/ABI/HIR 节点；见 [`t2b3-vroot-layout.md`](t2b3-vroot-layout.md) §6。**T2-b-4（右值源）未做** |
| W3.3 | 非异常最后 3 份语料收口（W3.2） | 分别补 `test23`（聚合体赋值）、`test29`（拷贝构造初始化）、`test77`（成员 / 基类子对象初始化）；非异常达 60 / 60，整文件直出 57 / 77 → 60 / 77 | 任一例牵涉异常 / 未定布局 | **完成（2026-12-22）**：`cpp_ir_dual` **2095/0**（模块 48 文件 / 267 函数 / 4674 节点，test23/29/77 两轨逐字节 + HIRFN 全 1）；`cpp_ir_gate_negative` 110/0（XFAIL 1，`--red` 142/0）、`cpp_mode0_golden` 793/0、`x1_preflight` 513/513；`--hir` 放开单子节点 `BIN sub=-2` + T1 校验规则；见 [`w3.3-non-eh-corpus-closure.md`](w3.3-non-eh-corpus-closure.md) |
| W3.4 | `RFC-M4-01`（17 份异常 TU）裁决（W3.3） | 只读成本账：路径 A（本阶段实现异常 IR）对路径 B（`X2` 分级豁免后置，非异常先去 cfront）；堆 / 行 / ABI 影响估算 + 建议 | **用户裁决卡点** | **已裁决路径 B（2026-12-22）**：17 份异常 TU 暂时豁免到 M5（`M4-pending` 保持待做），非异常先推进 W3.3→W3.6→W3.7→W3.8；成本账 [`w3.4-rfc-m4-01-eh-path-ab.md`](w3.4-rfc-m4-01-eh-path-ab.md) |
| W3.5 | `EH` 小批（条件解锁） | `DEF-EH-CATCH-POLY-01` / `OFFSET-01`；须先提交宿主 `g++` / `clang++` 对照证明冻结 Python oracle 写错；只读证伪，最小复现 + 精确 diff 边界（仅 matching helper） | 未证伪前永久挂起 | 挂起（需先宿主 g++/clang++ 证伪冻结 Python oracle） |
| W3.6 | `W4` 活对照依赖解耦（W0.2） | 清点约 20 处引用，迁出 `selfhost_l2.py`、`selfhost_l2_tcc.py`、`cpp_frontend_e2e.py`（并核 `cpp_cport_e2e.py`、`tools/gate_diff.sh`），改为冻结期望或 C 前端自举产物；`git grep transpiler.py` 仅剩说明性历史记录 + 全量套件 PASS | 发现未登记活调用者即停报 | **完成（2026-12-22）**：预审 12 套 + 清单外 4 套（capacity/diagcodes/reject/scale）与 9 工具全部迁到 Golden / C 前端；新增 `tests/_frozen_frontend.py` + `tests/golden/frontend-frozen.json`（95,024 B：lexer 144 / parse 130 / sema 77 / capacity 12 / vcall 7 / audit_cport_fuzz 496）；清单外活调用者已停报并同批迁出（`audit_cport_fuzz`/`coverage_cport`/`cpp_oracle_strict`/`oracle_coverage` 等）；C 前端补模板递归提前入册、模板重检查全局作用域与 vroot 辅助 const 回收（`cpp_sema_tmpl2.c`/`cpp_sema_check.c`/`cpp_sema.h`/`cpp_sema_find.c`）；`cpp_audit` 41/0、`oracle_strict` PASS、`audit_cport_fuzz` 500/0；全量门禁 **283/283 PASS（885.9s，0 FAIL/TIMEOUT/MISS）**、`selfhost_heap` 17/0 31.75%、W4.1 17/0、L3 固定点 PASS；见 [`w3.6-live-oracle-decoupling.md`](w3.6-live-oracle-decoupling.md) |
| W3.7 | `X2` 分级开闸 + `W4` 删目录（W3.4、W3.6） | 拆两刀：**W3.7a** 仅切 X2 默认直出（红锁 + 改默认 + 逃生舱 + 模式键入内容缓存键，保留 `cpp/src`/`transpiler.py`）；**W3.7b** 零引用扫描 → 删 `cpp/src`（7 模块 6,292 行）与 `transpiler.py` → 冻结套件含 `--red` + 全量 | 任一例字节漂移即回退开关；W3.7b 须 W3.7a 全绿推送后 | **完成（2026-12-22，两刀）**：**W3.7a** `5abf9dc` 默认 X2 HIR（`TRV_CPP_IR=0` / guest `--text` 逃生舱；`x2_default_direct` 10/15 红 → 31/0，`cpp_ir_dual` 2095/0、`cpp_ir_gate_negative` 110/0+XFAIL1、`cpp_mode0_golden` 793/0、`t2b3_vroot` 45/0、`cpp_frontend_e2e` 263/0、`selfhost_l2`/`l2_tcc` 77/53、`hir_dual` 1144/0、`std_lock` 217/0、BASE-A2 351/353、diffid 52/52+4/4+ASan0；W3.7a 隔离全量 **284/284 PASS 925.9s**，heap 31.75%）；**W3.7b** `7ab0e54` 删除 `cpp/src` 7 模块 6,292 行 + `transpiler.py` 58 行；零活跃引用；删后冻结套件全绿（`cpp_cport_lexer` 144/0、parse 130/0、sema 77/0/53、reject 130/0、diagcodes 6/0、capacity 12/0、scale 0.04s、lower 77/0+53、e2e 76/0+54、byvalue 5/5、cross_backend 77/53/0、vcall 14/0、frontend_e2e 263/0、tcc_hermetic PASS、tcc_cpp_fuzz 40/0、selfhost_l2/l2_tcc 77/53、cpp_audit 41/0、x2_default_direct 31/0、routeb_golden 20/0、audit_cport_fuzz 500/0；`cpp_byte_identity_wl --red` 6 PASS/1 XPASS 预期红证；`cpp_ir_gate_negative --red` 142/0+XFAIL1）；W3.7b 隔离全量 **284/284 PASS（924.2s，0 FAIL/TIMEOUT/MISS）**、heap 17/0 15,959,997=31.75%、W4.1 17/0、L3 固定点 PASS；见 [`w3.7a-x2-default-direct.md`](w3.7a-x2-default-direct.md)、[`w3.7b-python-frontend-removal.md`](w3.7b-python-frontend-removal.md)。推送 `origin/cpp-frontend=7ab0e54` |
| W3.8 | 清零 `M4-pending.md` 14 项（W3.7） | 逐项销项（含补齐 `DEF-CAST-NARROW-STATIC-01` 独立修复注记）+ M4 终验；14 / 14 有提交 / 证据锚点 + 状态行刷新 | 存在未验证销项禁宣称完成 | **完成（2026-12-23，`c62bfc6`）**：仍归 M4 的 14/14 三对应齐（图 `m4-c23.md`/`m4-float-dataflow.md`/`m4-musl-boundary.md`/`abi-boundary.md`/`m4-debug-pass.md`；不变量 `INVARIANTS.md` §四 N-M4-5/6/7；矩阵 `matrix/c23.c`/`float.c`/`abi_callconv.c` + `cc_matrix.py` 167/0）；新锁 `musl_boundary_lock.py` 8/0（`--red` 5/0）、`debug_info_boundary_lock.py` 6/0（`--red` 4/0）；17 份 EH TU 路径 B 登记 `M4-pending.md` §待做（M5）；四账/账本/终验见 §十二与 [`w3.8-m4-pending-closure.md`](w3.8-m4-pending-closure.md) |

### Wave 4 · 流式编译破墙与并行只读工作线（硬约束：解掉约 86% 的合流解析点堆墙，否则禁入 Wave 5）

| ID | 原子任务（依赖） | 产出 / 验收证据 | 停下条件 | 状态 |
|---|---|---|---|---|
| W4.1 | 合流堆墙与流式编译 RFC（W2.2） | 针对「解析点外推约 86%」对比三路径：A 流式 / 分段解析释放、B 双前端保留 + 共享库、C `off[]` 悬崖 / TypeCtx intern / IR 节点池化；实测内存分解；RFC 落在 [`docs/rfc/rfc-w41-streaming-memory.md`](../rfc/rfc-w41-streaming-memory.md)（用户 2026-12-21 裁决的路径；原拟 `docs/arch/m5-streaming-heap-rfc.md`）+ 量化压测表；**实现 = 细块视图（prog + LABS / PLABS，锁 L15，行为锁 `tests/w41_streaming_memory.py`）** | **用户裁决卡点**（未定稿禁入 W5） | **已评审、已实现并推送**（红锁 `d881811` / 实现 `c469d3a`，段 47；峰值 47.10% → 40.87%，降低后增长 4,168,926 → 996,489 ≤ 3^13，判据通过；W4 路径解锁；2026-12-22 堆修复 `3789331`：增长 1,209,267、峰值 17,591,274 = 35.00%，W4.1 行为锁 16/0） |
| W4.2 | `BASE` 工作线（W0.2；可与 W1–W3 并行） | `A1` `silent-miscompile-catalog.md`、`A2` `unsafe-surface.md` + `unsafe_block_lock.py`、`A3` 措辞修正（「语料内已测」）；纯文档 + 只减不增统计锁，0 碰 `cc.c` 与堆 | — | **已完成（2026-12-22，0 碰 `cc.c`）**：A1 `docs/arch/silent-miscompile-catalog.md`（1,223 提及/163 文件盘点 + 关闭/开放/口径表）；A2 `docs/arch/unsafe-surface.md` + `tests/unsafe_block_lock.py`（模式类 31/182/140=353、登记块 12 行，只减不增，`--red` 33/0）；A3 口径 §6 + 六份状态/线程/待办页文首限定与证据回填；**2026-12-22 用户批准暂行口径**（A2 = unsafe 面统计+锁，非引入 unsafe 块语法；A3 =「语料内已测」） |
| W4.3 | `RF` / `TSP` / `KC` 前期探索（W4.2；可并行） | `RF-1` 布局契约（胖指针、`drop`、ZST、`panic`）、`TSP-1` `_Ptr` / `_Array_ptr` 盘点、`KC` 独立目录 `m5-proof-kernel-spec.md`（遵循 ADR-59 命名隔离）；仅落 `docs/arch/` 或独立模块，明确 TCB 与非阻塞声明 | 任何想往 `cc.c` 加特性的企图 | **进行中（2026-12-22，只文档）**：TSP-1 盘点 [`tsp-1-ptr-array-ptr-inventory.md`](tsp-1-ptr-array-ptr-inventory.md) 与 KC 阶段 0 规格 [`m5-proof-kernel-spec.md`](m5-proof-kernel-spec.md)（`b82b308`）；RF-1 五篇文档 `type-adt-extensibility.md` / `hir-node-extensibility.md` / `STD-TRV-ABI-01-extensibility.md` / `hir-frontend-interface.md` / `rust-frontend-feasibility.md` 已落（只文档化扩展点，无 Rust 类型/节点/代码）；RF-2/3、KC 内核代码与 TSP-2/3 未开工 |

> **W5-1～W5-4 只读实测（2026-12-22，固定提交 `c0e7561`）**：合成合并规模 376,983 token 自举峰值 **25,564,788 = 50.86%
> 撞 50% 硬红线**（基线 261,960 token = 38.71%；parse 即峰值；`tok_push` 184,320×93 次主导 15.67M tryte）；
> **2026-12-22 用户裁决 W5.1 范围收缩为 token 段内存治理**——硬门 token 15.67M→≤5M、峰值≤40%，过不了不启动
> W5.2/W5.3。W5-2 host `tricpp`/`trirv_cc` RSS 基线 max 2,179,072 / 2,883,584 B、最大降级 C guest 峰值 3.04%。
> 只读、未改代码、未跑全量；详见 [`w5-merge-wall-measurement.md`](w5-merge-wall-measurement.md) 与 RFC W4.1 §十二。
> **W5.1 实现+终验（2026-12-22，`fd9325a` + W4.1 探针适配 `363556e`）**：token 段 **2 段=368,640 tryte ≤5M PASS**；
> 总峰值 **23,269,869 = 46.29% >40% FAIL**（旧 50.86%，−4.57 点）；全量 **281/281 PASS（933.9s）**、diffid
> 52/52+4/4 ASan0、L3 固定点 PASS；正常自编译峰值 19,110,384=38.02%；**不宣称 W5.1 完成、不启动 W5.2/W5.3**，待裁决。
> **不等于 Wave 5 已开工。**

### Wave 5 · 真·源码层前端合流（M5 主线；前置：W4.1 方案通过且单跑峰值显著压低于 46.1%）

| ID | 原子任务（依赖） | 产出 / 验收证据 | 停下条件 | 状态 |
|---|---|---|---|---|
| W5.1a | **token 段内存治理（W5.1 分期之一；2026-12-22 用户裁决）** | 377K 输入 token 段 15.67M → **≤5M**；按需/流式 lex（`tok_at`→`lex_more`、`SEG_LIVE_PEAK` 2 段=368,640 tryte PASS）；`w51_token_stream.py` 8/0（`--red` 11/0） | token 判据 ≤5M | **完成（2026-12-22）**：2 段=368,640 tryte ≤5M；全量 281/281（933.9s）、diffid 52/52+4/4 ASan0；W5.1 整体不宣称完成 |
| W5.1b | **postasm 相位内存治理（W5.1 分期之二）** | `CG.RECF_SLABS`（334,134 条）/ `assemble_all` prog / 标签表 / 其他分解；目标将 377K 总峰值从 46.29% 压到 ≤40%（距 48% 触发线仅 1.71 点） | 过不了不启动 W5.2/W5.3 | **完成（2026-12-22）**：T1 PP 早释放 + T2 标签/undef/FBLOCKS 释放 + T3 record slab 回收 / prog 增量；377K 总峰值 **19,404,756 = 38.60% ≤40%**（旧 46.29%，−7.69 点，余量 701,688 tryte）；见 [`w51b-postasm-result.md`](w51b-postasm-result.md) |
| W5.2 | 统一词法 / 预处理 / 诊断层（W5.1b） | `cpp/c`（47 文件 / 14,689 行；现含头 56 文件 15,077 行）与 `cc/cc.c` 的共享前端基础设施合流，保持 `TypeKind`（33 值）末尾追加约定；单套词法 / 诊断过双语全量回归；每片 `diffid` 0 + 堆实测（≤28% 入口已达成，**33% 硬停**；旧 ≤48% 已撤销） | 堆撞 33% 或行为偏移；前置 W5.1b | **进行中**：首片 `701cb39`/`05c0d91` 已落地并推送（heap 27.950%；锁 `w52_srcloc` 6/0、--red 9/0）；余片见 [`w52-execution-plan.md`](w52-execution-plan.md) |
| W5.3 | 合并 sema / parser 模式分派（W5.2） | 单入口按 C / C++ 模式分派，退役独立 `tricpp` 双份壳，完成自举与 M5 终验；全量 0 FAIL + 自举 L3 固定点；每片 `diffid` 0 + 堆实测（**33% 硬停**；旧 ≤48.5% 已撤销） | 任一红锁 / 固定点失败即回滚 | 未开始（**阻塞于 W5.2**） |

## 十二、W3.8 / M4 终验（2026-12-23）

**范围**：实现笔 `c62bfc6`（仅测试/工具/文档；`cc/cc.c` 21,915 行 / sha16 `b28453f47c9c14ab` 未改；
HIR/ABI/`abi/abi.json`/产物格式零改动）；结果、文档与账本随本笔收口。

| 项 | 实测 |
|---|---|
| M4-pending 仍归 14 项 | **14/14 销项**（图/不变量/矩阵三对应齐）：逐项证据见 [`M4-pending.md`](../M4-pending.md) §W3.8 销项证据与 [`w3.8-m4-pending-closure.md`](w3.8-m4-pending-closure.md) §1；2026-12-14 转 M3 的 11 行不计入；17 份 EH TU 按 RFC-M4-01 路径 B 豁免至 M5、不计入 |
| 新矩阵 / 新锁 | `tests/matrix/c23.c` 12 + `float.c` 10 + `abi_callconv.c` 10；`cc_matrix.py` **167 PASS / 0 FAIL**（12 模块）；`musl_boundary_lock.py` **8/0**（`--red` 5/0）；`debug_info_boundary_lock.py` **6/0**（`--red` 4/0） |
| 隔离全量 | worktree `tmp/routeb/step9/w38 @ c62bfc6`：**286/286 PASS（826.5s；0 FAIL / 0 XFAIL / 0 XPASS / 0 TIMEOUT / 0 MISS）**，日志 `tmp/w38-full.log`；首轮临时笔 `d928653` 285/286 的唯一失败为 `hir_survey_tool.py` 新拒绝点未登记，补登 `hir_expr_tree#67` 后 amend 为 `c62bfc6` 复跑 |
| 自举堆 / L3 / W4.1 | `selfhost_heap` 17/0 峰值 **15,959,997 = 31.75%**（容量 50,266,112；cc/cc.c 未改）；`selfhost_l3` 固定点 PASS（stage1≡stage2；hermetic 默认关未跑）；`w41_streaming_memory` 17/0 |
| diffid | 成立：输入 53 例；基线接受 52（拒 `tests/corpus/declit_whitebox.c`）；目标对象相同 52 / 不同 0；最终链接 4/4；ASan/UBSan 0（日志 `tmp/w38-diffid.log`） |
| 账本 / 四账 | `docs/progress-ledger.json` 新增 W3.8 条（指纹 `b28453f47c9c14ab` / 21,915 行 / heap 15,959,997 / `census: ["docs"]`）；`selfhost_std_lock.py` 217/0；`M4-pending.md`、`INVARIANTS.md` §四、`hard-gates.md`、`M3-M4-PARALLEL.md`、`M4-THREAD.md`、`abi-stability-status.md` 同步 |

**边界**：`14/14` 只指 2026-12-14 裁决后仍归 M4 的 14 项；17 份 EH TU 与 11 行转 M3 不计入。
不宣称完整 C23 / 完整 C++ / Itanium C++ 二进制 ABI / 异常展开 ABI；`tools/deepseek_v4_tokenizer/`
未跟踪保持（等 license 确认）。
