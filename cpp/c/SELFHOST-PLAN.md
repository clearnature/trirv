# 0.1.13+ 自举/三进制原生运行——可行性与原子计划（架构先行）

> 2026-11-29 立项勘察（2026-11-29 修订：主路线改回 trirv_cc）。
> 0.1.x C 移植带已冻结（门禁 88 套）。复现：`python3 tools/probe_selfhost.py`

## 0. 前端与后端的关系（先澄清架构）

- `cpp/` 是**独立前端**：lexer → parser → sema → lower → mangle/emit，
  输出 C。它**没有自己的中端/后端**。
- 后端是项目共用的 C 后端：**trirv_cc（自研，主）** 与 **tri-tcc
  （TinyCC fork，第二编译器，对照）**，两者都产出 TRV，VM 执行。
- 因此「自举」= 用项目自己的 C 后端把 cpp 前端本身编译成 TRV 并运行；
  trirv_cc 是自研编译器，自举主路线必须是它。tri-tcc 用于双编译器
  差分/对照，不能替代 trirv_cc 自举。

## 1. 目标分层

| 层 | 定义 | 现状 |
|---|---|---|
| L0 宿主构建 | gcc/clang 构建 tricpp，产物 C 交 trirv_cc | ✅ 0.1.12 |
| L1 主路线 | **trirv_cc + trirv_libc/stdio** 把 tricpp 编成 TRV | ✅ 0.1.18（tricpp.trv **62,459 指令**；`--version`=tricpp 0.1.9；types 7/0、units 15/0） |
| L1′ 对照路线 | tri-tcc 编 tricpp（第二编译器交叉验证） | ✅ 0.1.31（**46 正例字节恒等 / 28 反例类码一致 / 0 FAIL**；ABI 尺寸全对齐；`tests/trirv_selfhost_l2_tcc.py`） |
| L2 自译校验 | VM 上的 tricpp 转译 46 语料，产物与 L0 逐字节恒等 | ✅ 0.1.19（**46 正例逐字节恒等 / 28 反例类码一致 / 0 FAIL**） |
| L3 C 编译器自举 | **trirv_cc 自编译**（tricpp 是 C++ 前端，不能编 C 自身；L2 即 cpp 前端自举完成） | ✅ 0.1.20（stage1 与宿主一致；0.1.21 起 **stage1≡stage2 固定点 343566 B / 77427 指令**） |

## 2. 可行性实测（`tools/probe_selfhost.py`）

**trirv_cc（主路线）0.1.13 基线缺口——是能力待补，不是路线否定：**
8 个最小构造中 4 个失败：`#define` 宏、文件级 `static` 函数/数组、
`unsigned long`、`__attribute__`；另有 setjmp/longjmp 与 stdio 文件
API 缺失。当时 35 个 `cpp/c/*.c` 全部无法被 trirv_cc 编译（逐文件
实测）。这些是自研编译器的自举能力清单，按 0.1.15–0.1.18 逐项补齐。

> **0.1.16 起已转绿**：语法/代码面 **37/38**（37 个 cpp/c 文件编译到
> LINK 阶段；trirv_cc.c 自编译在 0.1.20 闭合）。上表为立项基线，保留
> 作对照；当前状态以 §1 表与 §4 各版本实测为准。

**tri-tcc（对照路线）：** `-nostdlib` 下 `#define/static/unsigned long/
__attribute__/varargs/fn-ptr` 全通过；缺 `__int128`。它可用于第二
编译器交叉验证，但**不作为自举替代**。

**TCC 自举事实**：上游 TinyCC 源码本身可自举（tcc 编 tcc）；但本仓
tri-tcc 是三元后端 fork，能否在 TriRV 上自举未验证，且需要目标侧
tcc 二进制 + 完整 libc/stdio/文件 I/O。riscv 后端的存在不等于
TriRV 自举已成立。它是有价值的第二路证明，不是 trirv_cc 自举的替代。

**运行面**：VM 具备 OPENAT/READ/LSEEK/CLOSE/FSTAT；crt 支持 argc/argv。
**libc 面**：fopen/fread/fseek/ftell/fclose/fprintf/printf/snprintf/
vsnprintf/strdup/perror/malloc/realloc/calloc 已有；缺
setjmp/longjmp、strtok_r、abort。

## 3. 架构决策（修订）

- **D1 自举主路线 = trirv_cc**（自研编译器），指标与门禁以它为准；
  tri-tcc 仅作第二编译器差分对照（双编译器纪律），不得替代主路线。
- **D2 trirv_cc 能力按自举缺口增量补齐**：预处理器（宏/条件/include）、
  文件级 static/数组、unsigned long、__attribute__、声明符/初始化；
  每项先入红测试再实现，改编译器不得破坏既有 88 套门禁。
- **D3 解析器去 setjmp**：`_try_tcall/_try_tspec` 改显式错误码 +
  游标恢复；host 侧先验收 46/46。这样两个编译器都不依赖 jmp_buf；
  若后续仍要支持 setjmp，则作为 trirv_cc 运行时单独立项，不是绕过。
- **D4 去 __int128**：字面量 3^45 改上限算法（long long 分段/
  bignum_tri），trirv_cc 与 tri-tcc 都受益；test47c 双向锁定。
- **D5 运行库**：trirv_cc 路线用 trirv_libc/trirv_stdio 补最小面
  （strtok_r/abort/文件 API）；tri-tcc 路线继续 musl_pp/musl_tri，
  两路在 L2 产物上逐字节对照。

## 4. 原子版本（0.1.13 → 0.1.20，不跳号）

### 0.1.13 立项（本文 + ARCHITECTURE 修正）——✅ 已交付（2026-11-29）
验收：探针矩阵可复现；前端/后端关系与主路线入档。

### 0.1.14 trirv_cc 自举缺口矩阵（红测试）——✅ 已交付（2026-11-29）
- `tests/trirv_selfhost_compile.py`：8 个最小构造 × trirv_cc/tri-tcc
  两列 + 35 个 `cpp/c/*.c` 逐文件编译尝试；错误分类（宏/静态/类型/
  属性/链接面）。
- 当前预期 trirv_cc 全红；作为报告模式入册，不阻断门禁。
验收：矩阵数字可复现；0.1.15–0.1.18 的任务清单由红项生成。

**实测基线**：35 个 `cpp/c/*.c` + `cc/trirv_cc.c` 共 38 文件，
trirv_cc 编译 **0 OK / 38 RED**；基线表落
`cpp/c/SELFHOST-GAP-MATRIX.md`（每文件首个错误 + 分类）；
报告模式套件入册（不阻断门禁）。

### 0.1.15 trirv_cc 预处理器——✅ 已交付（2026-11-29）
- `#define` 对象/函数式宏、`#include` 语义、`#ifdef/#ifndef/#endif`
  的最小实现；宏展开作用于 token 流。
- 红测试：宏/条件/include 构造先红后绿；88 套零回归。
### 0.1.16 trirv_cc 声明与类型面——✅ 已交付（2026-11-29）
- 文件级 `static` 函数/数组、`unsigned long`、`__attribute__`
  （解析并忽略）、二维数组、初始化器形态。
- 红测试：构造矩阵转绿；既有 C 端 e2e/差分零回归。
- **实测**：`tests/trirv_selfhost_compile.py` 语法/代码面 **37/38**
  （37 个 cpp/c 文件全部编译到 LINK 阶段＝语言面 OK，仅因逐文件
  无 libc 而缺符号；trirv_cc.c 自编译仍红＝L3 面）。`trirv_cc_lang`
  8/8、`trirv_cc_pp` 14/14；46/46 字节恒等 + reject 74/74 + capacity
  12/12 + cli 12/12 + gate 46/0/28 全绿。
- 本版顺带挖出并修复（均为实测根因，非推测）：
  - `extern T *p;` 的 typedef 解析顺序（曾退化成裸 `T*`，结构体数组
    下标按 9 缩放 → token 表全错）；
  - 结构体/全局多声明符 `T *a, *b;` 星号叠加（b 曾变 `T**`）；
  - 空第一维推断 `T[][N]` 曾变 `T[N][10]`（BINLV 运算符表全错）；
  - 字符字面量 `'\r'` 未解码（cpp lexer 把标识符首字母 r 当空白吃掉）；
  - 赋值右侧三目 `x = c ? a : b`（RHS 曾用 parse_assign）；
  - 全局指针初值/字符串段：导入单元字符串未预留 STRBASE（全局
    指针整体偏 30 字节）；数组/结构体嵌套初始化器递归编码；
  - 长分支前向引用标签计数（`&func` 未命中按 7 槽保守，编码 2 槽 →
    后续标签整体偏移，JAL 落函数中部）；
  - 调用点临时池 7→15（空闲 a0-a7 动态加入；CSAVE 15 槽）；
  - 任意栈帧偏移 >1093（自举帧 3K+）的 load/store/地址物化；
  - `has_call` 未递归 syscall 实参（`lseek(fd_of(f),…)` 漏存 ra →
    fseek 返回跳回函数中部死循环）；
  - 调用点实参寄存器号补 10（曾把 `LW a0` 编成 `LW zero`）；
  - 原型返回类型/变参登记（per-file 编译与 imported 变参调用）；
  - `calloc` 标准双参（`n*sz`；cpp 全量 calloc(n,sizeof) 曾只分配 n 字节）。
### 0.1.17 去 setjmp + libc 最小面——✅ 已交付（2026-11-29）
- parser 显式错误传播（host 侧）；strtok_r/abort 补齐（若仍需）。
- 验收：46/46 字节恒等 + 88 套零回归 + 模糊 500 零异常。
- **实测**：`cpp_parser.c` 无 `setjmp/longjmp/jmp_buf`；`_try_tcall/_try_tspec`
  改 `p_scan_targs` 纯 token 预扫描（只读、零副作用）。guest 运行库
  `cpp/c/port/tri_port_rt.c` 提供 stdio 全量 + strdup/strtok(_r)/strncat/
  strstr/strrchr/memmove/ctype/abort/perror/snprintf/vsnprintf；
  `cpp/c/port/stdint.h` 最小整数类型。host 46/46 字节恒等保持。
### 0.1.18 trirv_cc 构建 tricpp.trv（L1 主路线）——✅ 已交付
- 实测：amalgam → **tricpp.trv 60.5K 指令**；VM `--version`
  → `tricpp 0.1.9` exit 0；`selftest-types` 7/0；`selftest-units`
  **15/0**；`tests/trirv_selfhost_build.py` 入册。
### 0.1.19 L2 全量自译校验（双编译器对照）——✅ trirv_cc 路全绿（2026-11-29）
- VM tricpp 转译 46 正例：与 L0 产物逐字节恒等 + 退出码一致；
  28 反例类/码一致；tri-tcc 构建的同源 tricpp 产物作第二列对照。
- 验收：trirv_cc 路 46/46 + 74/74；tri-tcc 对照同样全绿（或记录差异）。
### 0.1.20 L3 C 编译器自举收口——✅ 已交付（2026-11-29）
- 目标：**trirv_cc 自编译**：trirv_cc 编译自身源码 → 自举 TRV；
  在 VM 上运行自举编译器编译样例，并与宿主产物逐字节/行为对照。
- tricpp 是 C++ 前端，不承担 C 编译器自举；cpp 前端自举在 L2 已完成。
- **20a 块作用域（根修）**：`LocVar.scope` + Node scope 树（函数/形参/
  块/for/switch 作用域）；同名异型/同型/兄弟块/for/switch/形参遮蔽契约
  `tests/trirv_cc_scope.py` **10/10**；`p++/p--` 按 pointee 缩放。
  cpp lowering 同步根修：try 体生成独立 C 块，RAII 存储声明提升到函数
  前导（dtor 仍函数级粒度），Python/C 双实现逐字节一致；
  `findloc` 作用域外回退与同块重声明容忍已删除，后端恢复严格 C。
- **20b 局部 static**：`parse_type` 保留 static 标志，声明提升为唯一
  BSS 全局 `__static_<fn>_<seq>`；零初始化/常量初值/递归共享/兄弟块独立
  `tests/trirv_cc_static.py` **8/8**；`enc_word` 负数地板除修正
  （全局 `static int x=-1; x<0` 曾为假）。
- **20c octet 容器**：`put_u32` 纯整数除法拆分；guest binary stdio
  （`fputc/fwrite` 经 `[lo,hi]` + `write8`）；C/PyVM `write8` 支持 fd≥3；
  TRV2 指令流批量 `fwrite`；VM 内存 64 MiB。
  `tests/trirv_cc_binout.py` **4/4**（C VM + PyVM，0..255 octet）。
- **20d L3 门禁**：宿主 gcc 构建 stage0 → 编译自身得 stage1
  （76K 指令级 TRV）→ VM 上编译样例与宿主**逐字节一致**、运行 exit 正确、
  坏语法拒绝；`tests/trirv_selfhost_l3.py` 入册（慢套件）。
- **固定点（已达成）**：stage1 编译自身得 stage2，两者**逐字节一致**
  （339659 B / 76524 指令，20.79e9 步、halted=1）；stage2 再编 t42 与
  宿主逐字节一致。根因是长分支弛豫的反条件 `d->fu^1`：宿主 gcc 的 `^`
  是二进制 XOR，本征方言的 `^` 是逐 trit XOR（1⊕1=2），自举后 14 条
  弛豫 BNE 被编成 BLT。改为算术成对反转（偶 +1 / 奇 −1）后固定点收敛。
- **顺延**：tri-tcc 第二列对照；guest 二进制读；重复 RAII 对象名的
  前导声明（当前显式拒绝）。`asm_line` 字段复制（dfmt/dop/dfu/df2）
  已删除——真实根因是全局负初值 `COMPACT_MODE=-1` 的 `enc_word`
  负数编码，与跨调用活动指针无关。

### 0.1.21 深度/栈安全（根修，2026-11-30）——✅ 已交付
由语料差分（`tools/selfhost_corpus_diff.py`：同一 C 语料交 stage0
（gcc 语义）与 stage1（自举、方言语义）各产 .trvo，逐字节比较）挖出的
两类**静默错码**，均已从根上修掉：
- **字符串字面量堆溢出**：lexer `malloc(1024)` 无界写入；20KB 字面量
  实测 stage0 rc=133、stage1 静默损坏。改倍增扩容 + 1 MiB 帽，超帽
  诚实报错（`string literal too long`）。
- **guest 栈溢出踩堆**：旧栈仅 256 KiB（堆基 524288）；400 层括号 →
  乱码 token，500 项链式表达式 → duplicate main / 空产物 / 静默空函数。
  0.1.21：`heap_base` 524288→16 MiB（栈 ~16 MiB，堆 ~48 MiB——stage2
  编译自身需 >32 MiB，堆不能再小）；PyVM 默认内存统一 64 MiB；
  C/PyVM 在 `sp ≥ heap_base-64K` 时 **exit 135** 诚实停机（不再踩堆）；
  新增 `AST_DEPTH_MAX=4320`——离散数学库全息维度常数：
  `4320 = 2×12×36×5 = 3^6×6 − 54`（T⁶=GF(3)⁶ 的 729 格点 × 六爻，
  减规范群 `G=(F₃,+)³⋊F₃^*` 的阶 `54=3³×2` 的规范等价自由度；
  3 阶因子是**加法群** `(F₃,+)`（作用 x↦x+1），不是乘法群——
  `F₃^*={±1}` 只有 2 阶，以取负 x↦−x 作用在加法三元组上；见
  `Sovereign.Algebra.Holographic.4320D` / `theorem-maximality-4320`；
  非 2^12 二进制口径）：parse/initval/eval/gen_stmt 四处包装帽 +
  解析后**显式栈 DFS 总闸**（左深链是迭代解析出来的，但 collect_decls/
  strings_walk/eval 都按 AST 深度递归，必须总闸）。
- **验收**：`tests/trirv_cc_deep.py` **8/8**（20KB 字面量、1500 链、
  400 括号 stage0≡stage1；10000 链/括号双侧「too deep」拒绝；
  C/PyVM 无限递归 exit 135；1500 层块正常）；语料差分 **600 例：
  471 恒等 / 0 差异 / 0 错误 / 129 stage0 拒绝**；
  `trirv_malloc_e2e.py` **16/16**（brk 基址 16777216）。
- **固定点保持**：stage1 ≡ stage2 逐字节一致（343566 B / 77427 指令，
  21.09e9 步、halted=1）；stage2 编样例与宿主一致。

### 0.1.29 L3 hermetic 自举（运行库也由自举编译器重建）——✅ 已交付
- `tests/trirv_selfhost_l3.py` 新增 `TRV_L3_HERMETIC=1`：
  1. stage1（自举编译器）在 VM 内重建 `trirv_libc/trirv_musl/tri_port_rt`
     三个运行库 `.trvo`，与 stage0（宿主）产物**逐字节比较**；
  2. stage1 + 自建运行库 → **stage2h**；stage2h 再重建运行库并编译自身
     → **stage3h**；
  3. stage2h≡stage3h 固定点，且 stage2h≡stage1（库字节相同时应成立）；
     样例逐字节恒等 + exit16 + 坏语法拒绝。
- **实测**：运行库 **stage0≡stage1≡stage2h**；**self2h≡self3h
  逐字节一致（343566 B）**；样例/拒绝 PASS。
- 口径：stage0（宿主 gcc）仍是种子；hermetic 指**从 stage1 起不再用
  宿主编译器**，编译器源码与运行库都由自举编译器重建。

### 0.1.30 L1′ 第二列前置攻坚——tri-tcc 编译可达、语义阻塞
- tri-tcc 后端/链接修复（tinycc 仓 branch trirv，`553b9d26`）：
  `VT_LLOCAL`（栈槽存指针）、大帧偏移（>±1093 物化）、静态函数
  前向声明符号解析（UNDEF 快照回退按名找定义）。
- 适配层：`cpp/c/port_tcc/`（tcc 头包装 + `__tri_syscall` shim）；
  两处 >8 实参调用拆为 ≤8（语义不变）；构建宏对齐 trirv_cc 预定义。
- **编译可达**：37 cpp/c + 运行库 → TRV **222,543 B / 51,417 指令**。
- **语义阻塞**：`--version` 版本串空、selftest 计数乱码、L2 样例 0/3；
  根因 = tri-tcc varargs 仍 spike 桩（`gen_va_start`）+ int/long 32 位
  vs trirv_cc 45-trit。不得以“编译成功”宣称第二列完成。
- 主路线对照：L2 46/28/0、cpp e2e 153/153、lower 46/0/28 全绿。
- 第二列需 tri-tcc 后端专项（9-tryte varargs + 整数模型 + struct 传参）；
  在此之前维持“编译可达、语义阻塞”。复现：`tools/selfhost_tcc_column.py`。

### 0.1.31 L1′ 第二列语义可用——tri-tcc 方案落地（✅ 2026-11-30）
- **两个根因修复**（tinycc 仓 branch trirv）：
  1. **varargs 从 spike 桩改为真实现**：`tcctok.h` 恢复
     `__builtin_va_arg` token；`tccdefs.h` 的 TriRV 分支只留
     `typedef char *__builtin_va_list`，`tccpp` 显式 `#undef` 通用宏；
     `gfunc_prolog` 把 a[areg..7] 按 9-tryte 槽向下 spill，`va_list`
     指向 `&last - 9`；`gen_va_start` 写入首变参槽地址；`gen_va_arg`
     `LW r1,0(ap)` → `ap = r1 - 9` → 结果按类型从 r1 读。
  2. **`VT_LLOCAL` 多一次解引用**：`tri_addr_base` 对“栈槽存目标指针”
     形态原先做两次 `LW`（先取指针、又从指针取值），调用方 load/store
     再加载一次——结构体指针成员访问多解一层（`md->b` 读成
     `md->b->k`），tricpp 方法体全部报 E0。改为**恰好一次**指针加载
     （大偏移先物化 s0+fc 再 `LW t0,0(t0)`）。
- **数据模型收口**：`parse_btype` 在 TRIRV 下把源码级 `short/short int`
  提升为 `int`（`_BitInt` 容器除外），对齐方言 ABI §4「char 占 1，
  其余占 9」与 trirv_cc 的 `short≡int` 语义。
- **实测**：
  - 构建 223,035 B；`--version`=`tricpp 0.1.9`；types 7/0；units 15/0；
  - ABI：`sizeof(int/long/llong/short/char/ptr)=9/9/9/9/1/9`，`short
    s=70000` 不窄化（与 trirv_cc 逐项一致）；
  - **L2：46 正例逐字节恒等 / 28 反例类码一致 / 0 FAIL**；
  - 主路线对照：L2 46/28/0、cpp e2e 153/153，未回归。
- **入册**：`tests/trirv_selfhost_l2_tcc.py`（慢套件，含 tri-tcc 新鲜度
  检查/重建）；`tools/selfhost_tcc_column.py` 改为全量验收。
- **边界**（不阻塞 cpp 前端第二列，但第二列通用化前必须补）：
  struct 按值传参、>8 栈实参仍是 tri-tcc spike；45-trit 字面量 >2^64
  的 tcc CValue 承载面未覆盖。详见 `docs/TCC-BACKEND-PLAN.md`。

### 0.1.32 tri-tcc 后端专项——T1/T2/T3 关闭（✅ 2026-11-30）
- **T1 struct**：按值传参 = 传源地址、被调方拷入 9-圆整本地副本
  （`tri_copy_s0`）；所有 struct 返回走隐藏 a0（`gfunc_sret` 返回 0），
  tccgen 的 struct 返回/赋值经 `memmove` 整块拷贝。
- **T2 栈参数/变参**：调用方在 sp 下建参数块、t6=块基址，
  `need_block = 变参 || 显式参数数 > 8-abase`；被调方溢出参数从
  **t6 块**读（坑：曾误用下移后的 sp）；变参删除 callee spill，
  `va_start` 加载 `t6+nfixed*9` 指针槽，`va_arg` 正向 +9。
- **T3 45-trit 字面量**：`unsigned __int128` 词法累加（>3^45−1 拒绝）；
  >2^64 入侧表 + `TOK_CBIG`/`VT_BIGLIT`；`load()` 物化 raw 字；
  含 BIGLIT 关闭 64-bit 折叠交 45-trit 运行时；`init_putv` 支持
  全局/static；`expr_const64` 对 BIGLIT 明确拒绝；类型用 9-tryte
  `VT_INT` 保证同宽 usual conversions。
- **验收**：`tests/trirv_tcc_abi_e2e.py` **27/27**；差分模糊
  `tests/trirv_tcc_abi_fuzz.py` 64 例（本地 100+100 例）0 分歧；
  tricpp 第二列 **46/28/0**、构建 234,119 B；tricpp e2e 153/153；
  tri-tcc e2e 376/0。
- **剩余**：T4 bitfield/_BitInt、T5 语料扩容、T6 第二列 hermetic；
  大字面量浮点转换明确拒绝（见 TCC-BACKEND-PLAN）。
  **0.1.37 后审计更正**：case/enum 的 >2^64 明确拒绝仅对 tri-tcc 成立；
  数组长度并未全部拒绝（2^63/2^64/3^45−1 实测接受），详见
  `docs/TCC-SECOND-COLUMN.md` §0.1.37 后审计。**0.1.39 主路线已修**
  （正整数字面量 + 单对象 ≤3^14 + 逐维乘积检查）；tri-tcc 仍开放。

### 0.1.33 T4/T5/T6a——位域拒绝、语料 84、产物 hermetic（✅ 2026-11-30）
- **T4**：T4 架构判定=跟随已声明 C 子集（trirv_cc 不支持二进制位域/
  _BitInt）；tri-tcc 原静默错值/断言，改为 `struct_decl` 与
  `TOK_BITINT` 解析层明确拒绝。ABI 套件 +2 REJECT，模糊 12% 非法样本。
- **T5**：新增 `cpp/tests/test50`–`test59`（默认实参/运算符/双类型模板/
  多继承虚分派/异常重抛/类模板默认+特化/命名空间/前向指针/ctor-dtor
  日志/类按值+sret）；语料 **84（56+28）**，第二列 **56/28/0**，
  cport e2e 56/0/28；C++ 变异模糊 40 例 0 分歧。
- **T6a**：纠正“tricpp 自编 tricpp”措辞；H1 产物 hermetic——tri-tcc
  从源码同时编 tricpp+全部运行库，两次构建逐字节一致（234,119 B），
  无 trirv_cc 产物，`tests/trirv_tcc_hermetic.py`。H2 guest tri-tcc
  自举 blocked；**0.1.37 后审计更正**：语言面才是第一硬阻塞（tcc 自身源
  60 处 `unsigned __int128` + `tcc.h` 位域），errno.h 只是最浅层；
  重排为 ① 语言面 → ② guest libc/OS 面 → ③ 链接/bootstrap。
- **T3 余项**：大字面量→浮点改为先物化 raw 45-trit 再 FCVT.F。
  **0.1.37 后审计更正**：常量上下文并非全部明确拒绝——tri-tcc 的
  case/enum >2^64 拒绝；数组长度 0.1.44 已根修（≤3^14/逐维乘积/
  向上栈/全局数据 ≤262144）；
  trirv_cc 的 case 在 2^31 编译失败、2^63..2^64 静默不匹配，
  enum 实际支持到 3^45−1。详见 `docs/TCC-SECOND-COLUMN.md`。

### 0.1.34 RAII 同名对象 + struct 解引用根修（✅ 2026-11-30）
- **RAII 唯一存储名**：`collect_ctor_vars` 为每个 CtorStmt 分配
  `__raii_<seq>_<name>`；lower 作用域维护“源码名→存储名”映射，块/分支
  复制作用域；前导声明、ctor/dtor、Id、成员接收者/方法接收者全走映射。
  兄弟作用域同名 RAII 对象合法（test60，exit 33）。
- **根因（trirv_cc）**：`eval(N_DEREF)` 对 struct/数组也 `load_mem`，
  把 `*p` 的“值=首地址”读成首字段 → `struct S b=*p;` 整块拷贝从首字段
  值当地址源，丢高偏移字段。修复：struct/array 解引用返回 `addr_of`
  （与 N_VAR/N_MEMBER 同规则）；新套件 `tests/trirv_cc_deref.py` 2/2。
- **验收**：语料 **85（57+28）**；主路线 L2 57/28/0；cport e2e
  57/0/28；tri-tcc 第二列 57/28/0；C++ 变异模糊 40 例（含 test60）
  0 分歧。

### 0.1.35 块级 RAII 析构 + return 求值序（✅ 2026-11-30）
- **作用域链 dtor**：lower 每作用域维护构造序对象链（Python `__dtors__`
  + `__chain__`；C `LDtor`）；块/if/while/for/try-body/catch 作用域退出
  逆序析构；函数帧尾析构根作用域剩余对象。
- **return 求值序**：先算 return 表达式入 `__ret_tmp_N`，再析构活跃
  对象，最后 return 临时（C++ 语义）。修旧行为“先析构再求值”。
- **oracle 校验**：用 clang++ 对全部可比正例做 exit 差分；test37 8→13、
  test58 66→63、test60/61 与 oracle 一致；顺带修：
  - 按值类形参 lower 作用域误标 ref → `h.p` 发成 `h->p`（test57）；
  - 指针成员作方法接收者多取 `&`；
  - catch 内 `throw e+1` 被 catch 收尾清 active 吞掉 → `__ex_new` 标志
    （test54 rethrow 14→24）。
- **验收**：语料 **86（58+28）**；主路线 L2 58/28/0；cport e2e
  58/0/28；tri-tcc 第二列 58/28/0；C++ 变异模糊（含 test61）0 分歧；
  可比正例全部与 clang++ oracle 一致。

### 0.1.36 guest 二进制读（✅ 2026-11-30）
- **问题**：guest char=1 tryte（0..242），标准 fread 的 byte 缓冲无法
  无损装下 octet 243..255。
- **ABI**：octet ↔ 2 tryte `[lo=o%243, hi=o/243]`（与 write8/TRV 头一致）；
  VM `read8` 扩展 fd≥3 文件通道（C/PyVM 同构：部分读、EOF=0、错误 -5）。
- **stdio**：`fgetc` 在 `"rb"` 下经 read8 解码 0..255；新增 guest 扩展
  `fread8(FILE*, void *pairs, int n_octets)`（2n 缓冲，返回 octet 数）；
  `fread` 文本语义不变（二进制 243..255 结构性不可无损，文档化改用
  fread8）。tri-tcc shim 补 `read8` 包装。
- **验收**：`tests/trirv_cc_binread.py` 宿主 0..255 文件 →
  fgetc 逐值 + fread8 回解 + EOF；C VM/PyVM + trirv_cc + tri-tcc 第二列
  全过。详见 `docs/trirv-octet-read-abi.md`。

### 0.1.37 四类过收转负 + oracle 口径校正（✅ 2026-11-30）
- **负向 TDD**（Python/C sema 同步）：
  1. const 对象/引用调非 const 方法 → K2；
  2. 全局变量先用后声明 → E0（Id 行号 vs gdecls 行号，排除局部遮蔽）；
  3. 不完整类型成员访问/方法调用 → E0（ClassInfo.def_line）；
  4. `static_cast` 无关类指针 → E0（继承关系检查）。
  负例 test21/62/63/64/65；语料 **90（57 正 + 33 反）**。
- **语料标准化**：test16/17/18 getter 加 `const`；test31 改为真实继承
  上行（标准 C++）；test45 `g_log` 移到使用前。
- **oracle 校正**：`tools/cpp_oracle_diff.py`——信号退出归一
  （SIGABRT=-6→134）、`-include typeinfo/stddef.h`、clang 失败显式分类、
  stdout 也比较。结果：**55 一致 / 0 clang 编译失败 / 1 目标模型差异
  （test31 宿主 32-bit int）/ 1 有意差异（test48 除零 trap）/ 0 REAL_DIFF**。
- 验收：cport reject 90/0；主路线 L2 57/33/0；cport e2e 57/0/33；
  tri-tcc 第二列 57/33/0。

### 0.1.38 trirv_cc case 45-trit 常量分发（✅ 2026-11-30）
- **根因**：`N_CASE` 只存 `num`（long long），分发
  `ADDI ..., (int)num`。2^31 截成负数 → IMM7 overflow；2^63..2^64
  截成 0/-1 → 永不匹配（静默错码）。
- **修复**：`N_CASE` 增存 `numw`（45-trit 全精度）；分发改
  `load_imm128(t2, numw)` + SUB/BEQ，禁止 int 窄化。
- **TDD**：`tests/trirv_cc_case_const.py` **11/11**（2^31/2^63/2^64−1/
  2^64/3^45−1、-1、多 case、no-match、enum 回归、非字面量拒绝；
  修复前 2/9）。
- **双列差异**：`tests/trirv_tcc_case_biglit.py` **5/5**（tri-tcc
  ≤2^64−1 接受、>2^64 拒绝；trirv_cc 到 3^45−1 正确）；ABI 套件移除
  旧「两列都拒绝」过时项（29→28）。
- 回归：L1/L2/L3、第二列 57/33、H1、fuzz 40 全过；全量门禁
  **113/113（753.3s）**。

### 0.1.39 数组尺寸 45-trit 解析 + 对象上限（✅ 2026-11-30）
- **根因**：`dim_text` 取 `t->num`（long long）写维度串；`array_count`
  用 `atoi`；`ty_bytes` 用 int 乘法。2^31/2^63 截断/溢出 → 编译过但
  极小帧；2^64 → 0 → "zero-size"；3^45−1 → 运行期才 exit 135；
  `char a[N]` 静默 0 尺寸。
- **修复**：维度只接受正整数字面量（45-trit `numw`）；单对象上限
  **3^14=4,782,969 trytes**；`ty_bytes` 改 tri_wide 逐维乘积检查；
  负值/非字面量/超限编译期明确拒绝。
- **TDD**：`tests/trirv_cc_array_size.py` **17/17**（含 typedef 数组
  合法/超限/非字面量）；顺带修 `typedef int a[3]` 的 `dim->s` NULL
  与 e2e print tee 重复 `file=`。
- 回归：L1/L2/L3、第二列 57/33、cpp e2e 161、case 11/11、e2e 70/70
  全过；全量门禁 **114/114（715.3s）**。

### 0.1.40 L0–L7 oracle 全面化 + 生成 C 合法性（✅ 2026-12-01）
- **L1–L5 strict oracle**：`tools/cpp_oracle_strict.py` /
  `tests/trirv_oracle_strict.py`；exit/stdout、4×滚动校验和、
  生成 C 交宿主 clang、负例对齐、-O2/-Os+UBSan。全语料
  0 未分类差异。
- **L6 语义变异模糊**：`tests/trirv_cpp_semantics_fuzz.py`，
  门禁 64 例 / 本地 300 例，0 REAL_DIFF。
- **L7 跨后端运行时**：`tests/trirv_cpp_cross_backend.py`，
  trirv_cc vs tri-tcc **57/57 一致**。
- **生成 C 根修**：类按值实参传值（非 `&q`）、ctor 前向声明、
  `__tri_new/__tri_delete` 分配 ABI、return 后死代码不发射；
  e2e libc trvo mtime 检查。
- tri-tcc 后端 bug：`return` 后死代码补丁落到 return 跳转槽
  （最小复现 exit 2 应 5）——**0.1.41 已根修**：`tri_add_patch*`
  补上游 `greloca` 的 `nocode_wanted` 守卫；TDD
  `trirv_tcc_deadcode.py` 5/5。架构审计见
  `docs/TCC-RADIX-AUDIT.md`。
- 按值语义边界：带用户拷贝构造/析构的类按值传参 0.1.42 起显式
  E0 拒绝（不再静默 C 结构复制）；普通类按值/普通拷贝初始化仍支持。
  exact support 需 callee pointer-arg + 局部 copy ctor + 参数 dtor。
- 验收：全量门禁 **117/117（1105.3s）**；strict 0 未分类差异；
  L6 64 例 0 REAL_DIFF；L7 57/57。

## 5. 原子任务分解（0.1.14–0.1.20，可执行粒度）

> 每个任务=一个可提交单元：红测试先行 → 实现 → 该套件绿 →
> 46/46 + 88 套零回归 → `verify:` 实测 → 推送。任务编号 `<版本><字母>`。

### 0.1.14 缺口矩阵
- **14a 探针扩展**：`tools/probe_selfhost.py` 增「35 个 cpp/c/*.c 逐文件
  编译」与「trirv_cc 自编译 cc/trirv_cc.c」两列；错误按
  预处理/静态/类型/属性/链接分类。验收：输出稳定可复现。
- **14b 矩阵套件**：`tests/trirv_selfhost_compile.py`（报告模式，
  rc=0 不阻断门禁），输出每构造/每文件 红|绿 + 错误类；基线存
  `cpp/c/SELFHOST-GAP-MATRIX.md`。验收：数字与 14a 一致。
- **14c 红项清单**：由矩阵生成 0.1.15–0.1.18 的任务勾选表（文档），
  作为后续版本验收锚。验收：每红项有归属任务。

### 0.1.15 trirv_cc 预处理器——✅ 已交付（2026-11-29）（依赖 14）
- **15a 指令扫描器**：行首 `#` 指令、字符串/注释跳过、续行 `\`。
- **15b 对象宏**：`#define NAME token-list`；递归展开+自递归/环守卫。
- **15c 函数宏**：参数替换、嵌套调用、`#`/`##` 最小面（若 tricpp 用到）。
- **15d 条件编译**：`#ifdef/#ifndef/#else/#endif`；`#if` 限
  `defined`/数值/`&&/||/!` 最小面。
- **15e include**：`#include "x"`/`<x>` + `-I` 搜索路径；头文件保护
  由 15b 宏支撑。
- **15f 套件**：`tests/trirv_cc_pp.py`（每构造先红后绿）+ 全量门禁回归。
- 验收：tricpp 头文件依赖的宏/保护/include 全可预处理；无静默错展开。

**实测**：`tests/trirv_cc_pp.py` **14 PASS/0 FAIL**（对象/嵌套/函数宏、
ifdef/ifndef/#if/undef、相对/include/-I/头保护/缺失头/字符串内不展开）；
`-I` 预收集；`#pragma` 保留给词法器；每源文件宏状态重置；
门禁 90 套全绿（既有 C 端零回归）。

### 0.1.16 trirv_cc 声明与类型面（依赖 15）
- **16a 文件级 static 函数**：内部链接符号 + 代码生成。
- **16b 文件级数组/指针数组**：`static char b[8]`、`static const char *K[]`
  （含字符串初始化）。
- **16c unsigned long**：词法/类型/45-trit 字宽/算术与比较。
- **16d __attribute__**：声明位解析并忽略（不吞后续声明符）。
- **16e 多维/聚合初始化**：文件级 2D 数组、结构体/数组初始化器最小面。
- **16f 套件**：扩展 `trirv_cc_pp.py` 或新 `trirv_cc_lang.py`；每项红→绿。
- 验收：35 文件中因「语言面」失败项全部转绿（矩阵复跑）。

### 0.1.17 去 setjmp + 库缺口（与 15/16 可并行）
- **17a 试探 API 设计**：`p_try_mark/p_try_restore` + 错误标志；替换
  setjmp/longjmp 栈。
- **17b 调用点迁移**：`_try_tcall/_try_tspec`、`parse_err` 长跳。
- **17c 回归**：46/46 字节恒等 + reject 74/74 + 模糊 500 零异常。
- **17d libc 最小面**：`strtok_r`（lower 两处）自实现或改手写切分；
  `abort`（l_bug）落 exit(134)；不引入新语义。
- 验收：源码无 jmp_buf/setjmp；宿主全部套件零回归。

### 0.1.18 trirv_cc 构建 tricpp.trv（依赖 15/16/17）——✅ 已交付
- **18a 运行库符号矩阵**：tricpp 实际 undefined 符号 vs
  trirv_libc/trirv_stdio；缺口清单（snprintf/vsnprintf/strdup/
  strtok_r/perror/abort/…）。
- **18b 头文件最小集**：为 trirv_cc 建 `cpp/c/port/` 头（stddef/stdarg/
  stdlib/stdio/string），声明与 trirv_libc/stdio 一致；`-I` 使用。
- **18c 编译闭环**：35 文件 + libc/stdio + crt 用 trirv_cc 编成
  `tricpp.trv`；错误清零。
- **18d VM 冒烟**：`--version`/`selftest-units`/`selftest-check`
  在 VM 上通过；`tests/trirv_selfhost_build.py` 入册（可先报告模式）。
- 验收：VM 二进制存在；units 15/0；--version 正确。

### 0.1.19 L2 全量自译（依赖 18）——✅ trirv_cc 路全绿（tri-tcc 第二列顺延）
- **19a 文件 I/O 路径**：VM tricpp 读 `.cpp` 写 `.c`（fopen/fread/
  fseek/ftell/fclose）三语料 test01/06/11 字节恒等。
- **19b 46 正例**：与 L0 产物逐字节恒等 + VM exit 一致。
- **19c 28 反例**：异常类 + SemaError 码一致。
- **19d 第二列**：tri-tcc 构建同源 tricpp 跑 19b/19c，记录两列差异
  （差异必须零或逐条文档化）。
- **19e 套件**：`tests/trirv_selfhost_e2e.py` 入册门禁。
- 验收：trirv_cc 路 46/46 + 74/74；tri-tcc 对照同口径。

### 0.1.20 L3 C 编译器自举（依赖 19）——✅ 已交付（2026-11-29）
- **20a 自编译**：trirv_cc（宿主）编译 cc/trirv_cc.c → stage1 TRV
  （76K 指令级）；宿主/guest 编译器语言面已齐（块作用域/局部 static/
  octet 容器）。
- **20b 自举编译器冒烟**：VM 上 stage1 编译样例，产物与宿主 trirv_cc
  **逐字节一致**，VM 运行 exit 正确；缺文件/坏语法诚实拒绝。
- **20c 固定点**：stage1/stage2 逐字节一致（339659 B / 76524 指令）；
  stage2 编 t42 与宿主一致。`TRV_L3_STAGE2=1` 走「VM 里 stage1 编
  stage2」的真实两代路径（步数上限 60e9，halted=1 才验收）。
- 验收：20a/20b 通过；`tests/trirv_selfhost_l3.py` 入册（普通门禁
  跑 stage1；`TRV_L3_STAGE2=1` 跑固定点诊断）。

## 6. 风险

| # | 风险 | 对策 |
|---|---|---|
| R1 | trirv_cc 方言扩展量大（预处理器/声明/类型） | 0.1.14 红矩阵驱动，按构造逐项闭环；每项独立提交 |
| R2 | 扩 trirv_cc 影响既有 C 端语义/门禁 | 每步全量 88 套 + 双编译器差分零回归 |
| R3 | setjmp 重构改变解析试探语义 | host 侧 46/46 + 变异模糊；与 Python 原型差分 |
| R4 | trirv_cc 无文件 I/O/stdio | 0.1.18 前补 trirv_stdio 最小面，VM syscall 已具备 |
| R5 | tri-tcc 对照路 include/libc 配置 | 只作第二列，不阻塞主路线；musl_pp/musl_tri 复用 |
| R6 | 自托管鸡生蛋 | L3 用「一次构建产物编译源码」验证，不要求同源固定点 |

## 7. 首个会话执行单（0.1.14）

1. 跑 `tools/probe_selfhost.py` 存基线。
2. 写 `tests/trirv_selfhost_compile.py`：8 构造 × 2 编译器 + 35 文件
   逐文件矩阵（错误分类：预处理器/静态/类型/属性/链接）。
3. 报告模式入册（红项不阻断门禁）；输出 0.1.15–0.1.18 红项清单。
4. 提交 0.1.14。
