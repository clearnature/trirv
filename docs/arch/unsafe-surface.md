# 编译器源码 unsafe 面清单（BASE-A2）

状态：**BASE-A2 登记（2026-12-22 初版；2026-12-25 v2 扫描器重锚；2027-01-02 同批重锚到 32/202/176=410）** ｜ 来源：[`workstreams.md`](workstreams.md) BASE 线、ADR-59 ｜ 锁：`tests/unsafe_block_lock.py`

> **2026-12-22 用户裁决：批准暂行口径** —— 本页是「现有 unsafe 面的统计 + 只减不增锁」，**不是引入 unsafe 块语法**；
> TSP-1 的 `unsafe` 块语法属于 M5，别混淆。

## 一、口径（「unsafe 块」在本仓的定义）

本仓的「unsafe 块」不是新的 C/C++/TriRV 语法，也不是要改编译器的安全检查；它指**编译器源码里依赖调用方不变式、
类型系统不能证明安全的代码面**，分两层登记：

1. **模式类（可机检计数）**：编译器源码中的三类原始 unsafe 面——无界字符串/格式化调用、
   定长字符缓冲、C 风格指针强转；`tests/unsafe_block_lock.py` 按固定扫描面统计，**只减不增**。
2. **已登记的高风险块（allowlist 表）**：按 `ID / 文件 / 锚点符号 / 状态 / 说明` 登记；锁核对每行文件存在、
   锚点符号在文件中出现、总行数不超过基线（只减不增）。

范围为编译器实现源码（不含 guest 运行库 `cc/libc.c` / `cc/musl.c`、不含测试、不含 `cpp/src` Python 归档）：
`cc/cc.c`、`cc/type.c`、`cc/hir.c`、`cc/arena.c`、`cc/declit.c`、`cc/ctx.c`、`cc/lex/lex_pp.c`、`cc/cg/trirv_isa.h`、`cc/cg/be_asm.c`、`cc/cg/be_tvo.c`、`cc/cg/be_obj.c`、`cc/cg/be_float.c`、`cc/cg/be_obj_write.c`、`cc/cg/be_shared.h`、`cc/cg/be_cg_types.h`、`cc/cg/be_link_types.h`、`cc/cg/be_cg_state.c`、`cc/cg/be_cg_record_emit.c`、`cc/cg/be_cg_eval.c`、`cc/cg/be_cg_hir.c`、`cc/cg/be_standalone.h`、`cc/hir/hir_loader.h`、`cc/hir/hir_loader.c`、`cc/hir/hir_gen.c`、`cc/opt/opt_pass.c`、`cc/opt/peephole.c`、`cc/fe_c/fe_c.c`、`cc/driver/be_runtime.c`、`cc/driver/cc_driver.c`、`cc/main.c`、`cpp/c/*.c`（当前 **66** 个扫描文件；2c-0 已删除 `be_asm_obj_view.h`，四共享头为真实单一声明源，standalone 头无模式行；2c-1 纳入 `be_cg_state.c`，2c-2 纳入 `be_cg_record_emit.c`，2c-3 纳入 `be_cg_eval.c`，2c-4 纳入 `be_cg_hir.c`，SPLIT-3 纳入 `hir_loader.{h,c}`、`opt_pass.c`、`peephole.c`）。

**这不是「缺陷清单」**（缺陷见 [`silent-miscompile-catalog.md`](silent-miscompile-catalog.md)）；下列模式是 C 编译器实现
不可避免的底层面，登记与只减不增锁用于防止面继续扩大、并给后续安全改写提供基线。**不把「有 unsafe 面」说成
「必然静默错编」，也不把「门禁全绿」说成「unsafe 面清零」。**

## 二、模式类基线（2026-12-22，固定 commit `c0e7561`，去注释/字符串后计数）

| 模式类 | 正则口径（`tests/unsafe_block_lock.py` 实现） | 基线计数 |
|---|---|---:|
| `unbounded_strfmt` | `strcpy / strcat / sprintf / vsprintf / sscanf / fscanf` 调用 | **31** |
| `fixed_char_buf` | `char <name>[<整数字面量>]` 定长字符数组声明 | **182** |
| `raw_ptr_cast` | C 风格任意类型指针强转 `(<type>*...)` | **140** |
| **合计** | 上三类之和 | **353** |

分文件/组（同口径）：

| 扫描面 | unbounded_strfmt | fixed_char_buf | raw_ptr_cast |
|---|---:|---:|---:|
| `cc/cc.c` | 14 | 127 | 84 |
| `cc/type.c` | 10 | 1 | 9 |
| `cc/hir.c` | 0 | 0 | 2 |
| `cc/arena.c` | 0 | 0 | 4 |
| `cc/declit.c` | 0 | 0 | 0 |
| `cpp/c/*.c`（47 文件） | 7 | 54 | 41 |

扫描面先去掉 `/*...*/`、`//` 注释以及字符串/字符字面量（字面量内不算源码调用）。行号会漂移，故锁只锁
**计数与锚点符号**，不锁行号；`--red` 自证对三类各注入一个假源码片段，必须报出。

### 2.1 v2 基线（2026-12-25，单遍 C 词法状态机；**当前锁口径**）

**旧扫描器缺陷留痕**：旧 `strip_source` 先删字符串再删字符字面量，遇到 `'\''`/`'"'` 等会把后续代码误吞；
`c0e7561` 的 353 与旧表是 `legacy_strip_source` 遮蔽下的历史前基线（不涂改）。2026-12-25 SPLIT-CC
阻塞修复将 `strip_source` 换成单遍 C 词法状态机（行续行 / `//` / `/* */` / 字符串 / 字符字面量，等长空白保留行号），
在未迁快照 `5fe9dfe` 实测新口径：

| 模式类 | v2 基线计数 | 相对旧 330 差 | P 级 |
|---|---:|---:|---|
| `unbounded_strfmt` | **35** | +5 | P0 |
| `fixed_char_buf` | **198** | +34 | P1 |
| `raw_ptr_cast` | **175** | +39 | P2 |
| **合计** | **408** | **+78** | — |

分文件（v2，实测）：`cc/cc.c` 19/152/122（=293）、`cc/type.c` 9/1/9（=19）、`cc/hir.c` 0/0/2、
`cc/arena.c` 0/0/4、`cc/declit.c` 0/0/0、`cc/ctx.c` 0/0/0、`cpp/c/*.c` 7/45/38（=90）；合计 35/198/175=408。
新增 78 处均为 `legacy_strip_source` 误匹配遮盖的历史存量（非 SPLIT-1b 新债），逐处见
[`../tech-debt/base-a2-v2-exposure.md`](../tech-debt/base-a2-v2-exposure.md)。
SPLIT-1b 将 `pp_expand` 等函数迁入 `cc/lex/lex_pp.c` 后，按 `(category, normalized_line, count)`
对账 362 行清单 diff=0、总数仍 408（见 `split-cc-lex-pp-result.md` §2）；分文件表以迁前快照为准。
SPLIT-2b 将 ISA/编码前缀与汇编/对象/writer 段迁至 `cc/cg/trirv_isa.h`、`be_asm.c`、
`be_obj.c`、`be_obj_write.c` 后，v2 扫描面 47 文件；SPLIT-2c 2c-0 将共享类型/宏迁至
`be_shared.h`/`be_cg_types.h`/`be_link_types.h` + `be_standalone.h` 后扫描面 **51 文件**；
SPLIT-2c 2c-1 将 `CG` 状态与全局布局 6 函数迁至 `be_cg_state.c` 后扫描面 **52 文件**；
SPLIT-2c 2c-2 将记录/原子/校验/发射段迁至 `be_cg_record_emit.c` 后扫描面 **53 文件**；
SPLIT-2c 2c-3 将类型/左值/eval/gen_stmt 段迁至 `be_cg_eval.c` 后扫描面 **54 文件**；
SPLIT-2c 2c-4 将 HIR 形状/发射/gen_func 段迁至 `be_cg_hir.c` 后扫描面 **55 文件**；
SPLIT-3 将 HIR 装载器与 opt 空链/peephole 迁至 `cc/hir/hir_loader.{h,c}`、`cc/opt/opt_pass.c`、`cc/opt/peephole.c` 后扫描面 **59 文件**；
SPLIT-4 将 C 前端段迁至 `cc/fe_c/fe_c.c` 后扫描面 **60 文件**；
SPLIT-5 5-1 将 HIR 生成段迁至 `cc/hir/hir_gen.c` 后扫描面 **61 文件**；
SPLIT-5 5-2 将 TVO/defer 段迁至 `cc/cg/be_tvo.c` 后扫描面 **62 文件**；
SPLIT-5 5-3 将浮点/declit 薄封装段迁至 `cc/cg/be_float.c` 后扫描面 **63 文件**；
SPLIT-5 5-4 将 runtime/driver 迁至 `cc/driver/be_runtime.c`、`cc/driver/cc_driver.c` 并加 `cc/main.c` 薄壳后扫描面 **66 文件**；
同一 `(category, normalized_line, count)` 362 行清单与迁前 diff=0、总数仍 **35/198/175=408**。

### 2.2 当前锁基线（2027-01-02，P1-5c 同批重锚）

2026-12-29 M6 第一刀 `emit_amo` 后曾收口到 **30/198/175=403**（`tests/unsafe_block_lock.py` 基线注释留痕）。
2027-01-02 P1-5c 核对 403 → **32/202/176=410** 的 7 处增量，逐项来源如下（均为已批准功能引入的有界写法，`37bc0c9` 的 `strtol` 修复本身不新增模式）：

| 模式类 | 增量 | 来源/位置 | 有界性核对 |
|---|---:|---|---|
| `unbounded_strfmt` | +2 | `5560d4c`（ADR-63 FMA）`cc/cg/trirv_isa.h`：`sscanf(line,"%31s",op)` ×2 | 格式串 `%31s` 写入 `char op[32]`，不会越界；命中源为 `sscanf` 模式类 |
| `fixed_char_buf` | +4 | 同上：`char op[32]`×2、`char ops[5][64]`、`char low[32]` | `ops` 每项写入上限 63、`low` 拷贝 `k<31`、`op` 仅作 token 读取上限 31 |
| `raw_ptr_cast` | +1 | `969a1d9`（D-03/G-06）`cc/cg/be_obj_write.c`：`unsigned char *reach=(unsigned char*)malloc(...)` | `malloc` 后仅作字节可达标记写入，无未对齐/越界访问 |
| **合计** | **+7** | — | — |

**当前锁基线 = 32/202/176 = 410**（零余量；`tests/unsafe_block_lock.py` 与本节严格相等）。按维护规则，
若后续要压降，须专项清理并同批下调；不得再靠抬基线绕过新增项。`docs/tech-debt/base-a2-v2-exposure.md` 的
35/198/175=408 是 2026-12-25 首测历史口径，保留不涂改。

## 三、已登记 unsafe 块（allowlist，基线 12 行；只减不增）

| ID | 文件 | 锚点符号 | 状态 | 说明 |
|---|---|---|---|---|
| UB-01 | `cc/fe_c/fe_c.c` | `parse_program` | 已加固 | 解析期定长声明符/宏形参表历史；超限改硬报错/动态扩容 |
| UB-02 | `cc/fe_c/fe_c.c` | `alnd_add` | 已加固 | `_Alignas` 局部 static 侧表（原 256 定长，DEF-ALND-01 改堆上按需翻容） |
| UB-03 | `cc/cg/be_tvo.c` | `tvo_param_parse` | 已加固 | `.trvo` 导入形参表（原定长，DEF-TRVO-PARAM-01 改动态 + 坏记录硬错） |
| UB-04 | `cc/fe_c/fe_c.c` | `parse_decl` | 有面 | 声明符/数组初始化路径仍有手写长度与指针搬运 |
| UB-05 | `cc/cg/be_cg_hir.c` | `gen_func` | 有面 | 帧布局/标签/记录输出仍依赖手写上限与缓冲 |
| UB-06 | `cc/lex/lex_pp.c` | `lex` | 有面 | 词法/转义/字面量路径有定长缓冲与手写扫描（词法转义缺陷 #107 已修，面仍在） |
| UB-07 | `cc/hir/hir_loader.c` | `hirl_boot` | 有面 | `--hir` 文本装载器用固定行缓冲/记号数组并解析类型 token（SPLIT-3 自 `cc/cc.c` 迁出） |
| UB-08 | `cpp/c/cpp_sema_build.c` | `phase_b` | 已加固 | 类基表定长 64，超限硬报错（DEF-SEMA-BASES-OVF-01 已修） |
| UB-09 | `cpp/c/cpp_sema_op.c` | `sema_is_derived_from` | 已加固 | 基遍历显式栈/已访问表改动态（DEF-SEMA-DERIVEDSTACK-01 已修） |
| UB-10 | `cpp/c/cpp_sema_find.c` | `sema_find_method_owner` | 已加固 | 查找遍历 `seen[64]` 越界改动态（DEF-SEMA-METHODSEEN-OVF-01 已修） |
| UB-11 | `cpp/c/cpp_lexer.c` | `cpp_lex` | 有面 | C++ 词法字面量/转义与定长缓冲 |
| UB-12 | `cpp/c/cpp_mangle.c` | `mangle_method` | 有面 | 修饰名拼装使用定长字符缓冲与字符串拼接 |

说明：「已加固」只表示已知定长表缺陷已修（有红锁/回归证据，见 [`silent-miscompile-catalog.md`](silent-miscompile-catalog.md) §3）；
不表示该块不含其他 unsafe 面。新增高危块须先登记并同步基线（按「只减不增」规则，增加登记需先消除同等数量或
经用户裁决，锁才会过）。

## 四、维护规则

1. **零余量棘轮（2026-12-25 v2；2027-01-02 重锚）**：`tests/unsafe_block_lock.py` 的 `BASELINE` 与 §2.2 当前基线
   （32/202/176=410）逐项、合计均**严格相等**；任何上升或下降未同批重锚都红（不保留余量）。
2. **只减时的更新**：消除一个模式类调用/缓冲/强转就同步把对应基线下调（同笔提交），可加 `--red` 自证仍能抓增量。
3. **新增允许项**：不得靠调高基线绕过；走 RFC/用户裁决，先登记本表与理由。
4. **不替代其他锁**：定长表生命周期锁、覆盖率锁、静默错编清单、ASan/UBSan 与 `diffid` 各自职责不变；本锁 0 碰 `cc.c`
   运行行为、0 碰堆，纯只读源码统计。
