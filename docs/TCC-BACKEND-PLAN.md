# tri-tcc 后端专项：架构分析与 TDD 原子计划

> 2026-11-30（0.1.31）。范围：把 `tinycc` 仓 branch `trirv` 的 TriRV
> 后端从「能编 tricpp 的 spike」推进为**语义可对照的第二编译器列**。
> 第二列不替代主路线 `trirv_cc`，而是用独立实现交叉验证 cpp 前端与
> TriRV ABI；任何分歧都必须逐条解释，不能以「能编译」冒充等价。

## 1. 分层与现状

```
C++ 源
  │  tcc 前端（lexer/preprocessor/parser/type system，TCC_TARGET_TRIRV）
  ▼
tcc IR / SValue（VT_LOCAL / VT_LLOCAL / VT_CONST / VT_LVAL …）
  │  tri-gen.c（TriRV 后端：寄存器、地址、调用约定、varargs、浮点）
  ▼
TRV 目标文件/可执行（tri-link.c：符号解析、重定位、TRV1 writer）
  │
  ▼
TriRV VM（45-trit 字 = 9 tryte；Little-endian tryte 地址）
```

| 层 | 关键文件 | 已对齐 | 仍是 spike |
|---|---|---|---|
| 目标宏/尺寸 | `tri-gen.c` TARGET_DEFS_ONLY、`tccgen.c:type_size` | ptr=9、int/float=9、llong/double=9、char=1 | bitfield/_BitInt 容器 |
| 源码类型 | `tccgen.c:parse_btype` | short/short int → int（ABI §4） | — |
| 地址 | `tri-gen.c:tri_addr_base` | VT_LOCAL/LLOCAL/大偏移物化/全局补丁 | 寄存器带偏移（当前显式拒绝） |
| 调用约定 | `gfunc_prolog/epilog` | 参数向下 9-tryte；ra@s0-9、s0@s0-18；大帧物化 | struct 按值、>8 栈实参 |
| varargs | `gfunc_prolog`、`gen_va_start/gen_va_arg` | 参数块槽；标量槽存值、struct 槽存地址；ap +9；struct va_arg 解引用槽内地址 | 无（Phase V 已修） |
| 链接 | `tri-link.c` | 静态函数前向声明按名回退 | — |
| 浮点 | `tri-gen.c` TF45 | FLW/FSW、rodata 常量池 | 未在第二列语料覆盖 |

## 2. 语义不变量（第二列验收基线）

1. **数据模型**：`sizeof(char)=1`，`sizeof(short|int|long|long long|
   void*)=9`；`short≡int`（不窄化）。同一探针在两列必须逐字符相同。
2. **参数 ABI**：所有实参占 9 tryte，按声明顺序**向下**排
   （`&b = &a - 9`）；返回值在 a0；ra/s0 固定存 `s0-9/s0-18`。
3. **varargs**：`va_list` 指向首个未取 9-tryte 槽；`va_arg` 取后
   `ap += 9`；标量槽存值，struct 槽存结构体地址，`va_arg(ap, struct S)`
   在推进 ap 后再解引用槽内地址。被调方负责把寄存器实参 spill 到帧内，
   调用方不留影子区。
4. **内存**：所有标量 load/store 按 9 tryte（char 1）；指针成员访问
   只解一层引用（`VT_LLOCAL` 一次取址）。
5. **控制流/比较**：使用 SLT/SLTU + 取反；不得把 TriRV `& | ^ ~`
   当二进制位运算使用。
6. **诊断**：反例必须与 Python 原型 `[类]+码` 一致（SemaError 比码，
   Parse/Lex 比类）。

## 3. 本轮已关闭的根因（TDD 证据）

| ID | 缺陷 | 红证据 | 修复 | 绿证据 |
|---|---|---|---|---|
| B1 | `gen_va_start` 是 `tcc_error` 桩 | `--version` 空串、selftest 计数乱码 | 内建 token + 9-tryte spill + gen_va_start/va_arg | va1/va3/vastart=42；tricpp 自检 7/0、15/0 |
| B2 | `VT_LLOCAL` 双 `LW` | 方法体 `md->b` 读成 19，全部 E0 | 恰好一次指针加载 | 方法节点 b 指针正确；L2 46/28/0 |
| B3 | `short=2 tryte` | 探针 short=2 vs trirv_cc=9 | 源码级 short→int | ABI 探针逐项相同；70000 不窄化 |
| B4 | tccdefs 宏遮蔽内建 token | `__builtin_va_arg` 不识别 | tccpp 末尾 `#undef` | 变参编译通过 |
| B5 | 静态函数前向声明未解析 | 最小复现 unresolved | 链接器 UNDEF 快照按名找定义 | 复现编译通过 |
| B6 | 大帧偏移 >±1093 | −1156 断言 | 物化 s0+off / prologue 20 槽 | tricpp 大函数编译通过 |

## 4. TDD 原子任务

> **0.1.32 已交付 T1/T2/T3 + T-FUZZ；0.1.33 交付 T4/T5/T6a**。
> 交付证据：`tests/trirv_tcc_abi_e2e.py` 29/29、ABI 差分模糊 64 例
> （本地 100+100 例）0 分歧、C++ 语料变异模糊 40 例 0 分歧、tricpp
> 第二列 L2 **56/28/0**、tri-tcc e2e 376/0、H1 双构建逐字节一致。
> **T6b（guest tri-tcc 自举）blocked**，见下。

> 规则：每个任务先写**会红的差分/探针**，再实现，最后第二列套件绿；
> 一个任务一个可回滚提交。测试统一进
> `tests/trirv_selfhost_l2_tcc.py` 或独立 `tests/trirv_tcc_*.py`。

### 目标调用 ABI（T1/T2 共同地基，对齐 trirv_cc）

| 项 | 规格 |
|---|---|
| 参数槽 | 一律 9 tryte；实参按声明顺序，槽地址递增 |
| 寄存器 | a0–a7 = x10–x17；x31(t6) = 参数块基址 |
| 隐藏 sret | 返回类型为 struct（**任意大小**）时，调用方在帧内分配返回缓冲，a0=缓冲地址；显式参数从 a1 起 |
| struct 实参 | 传**源地址**（一个槽）；被调方入口按 `type_size` 逐 9-tryte 字拷入本地副本，之后是普通 struct 局部变量（修改隔离） |
| 溢出实参 | 第 9 个及以后（含 sret 占位后的第 8 个显式实参）放调用方参数块；**块内索引 = 显式实参 0-based 序号**（不含隐藏 sret），t6=块基址 |
| 变参 | 调用方总建参数块（含全部实参）并置 t6；被调方 `va_start` 令 `ap = t6 + nfixed*9`；`va_arg` 取后 `ap += 9`（与 trirv_cc 同向） |
| 调用方块位置 | 调用前 `sp -= block_bytes`，块在 `[sp, sp+block_bytes)`；被调方帧在其下方，不会覆盖；调用后 `sp += block_bytes` |
| 返回 struct | 被调方 `return` 把值逐字拷到 `*(func_vc)`（a0 隐藏指针）；`gfunc_sret` 对 TRIRV 的 struct 一律返回 0 |

### T1 struct 按值传参与返回（P0，✅ 0.1.32）

- 红测试（先红）：
  1. `struct P{int x;}; int bump(struct P p){p.x+=100;return p.x;}`
     → `s.x` 修改隔离（trirv_cc 契约 177）；
  2. `struct P mk(int,int)` sret 返回 + `s.x/ s.y` 读取；
  3. 参数+返回组合 `add(p,q)`；
  4. 含 char 成员整块拷贝；
  5. `f().x` 链式成员访问。
- 原子步骤：
  - **T1a 拷贝原语**：`tri-gen.c` 增加 `tri_copy_words(dst,src,bytes)`；
    `store()` 的 `VT_STRUCT` 分支改为整块拷贝（src/dst 都取地址）。
  - **T1b struct 形参**：`gfunc_prolog` 分配 `type_size` 的本地副本
    （`loc -= round9(size)`），从 aN 或 t6 块槽取源地址，逐字拷入；
    `gfunc_set_param(sym, param_addr, 0)`（类型仍是 struct）。
  - **T1c sret 切换**：`gfunc_sret` 对 TRIRV 返回 0（所有 struct 返回
    走隐藏 a0）；确认 `func_vc` 槽与 `gfunc_return` 的 `vstore` 走
    T1a 拷贝。
  - **T1d 调用点**：`gfunc_call` 对 struct 实参 `gaddrof()` 后按指针
    装载；隐藏 sret 指针由 tccgen 作为 arg0 传入，占 a0。
- 验收：上述 5 例 tri-tcc 与 trirv_cc exit/输出一致；struct 尺寸
  `{char}=9/{char,int}=18` 两列一致。

### T2 栈实参 >8 与变参参数块（P0，✅ 0.1.32）

- 红测试（先红，当前 `TriRV spike: stack args (>8)`）：
  1. 9/10/12 个 int 实参求和/混合；
  2. 8 参数仍走寄存器；
  3. `sret+9 参数`（隐藏 a0 后只剩 7 个寄存器）；
  4. `struct 按值 + 9 参数` 混合；
  5. 变参 10 个实参 `sum(n,...)` 与 `printf` 9 参数。
- 原子步骤：
  - **T2a 调用方块**：`gfunc_call` 检测
    `need_block = 变参 || 显式参数数 > (8-abase)`；`sp -= block_bytes`
    （大块用 `tri_load_imm_hw` 物化），逐实参求值后存块槽；
    前 nreg 个再从块装 a0..；`t6=sp`；调用后恢复 sp。
  - **T2b 被调方溢出参数**：`gfunc_prolog` 对显式参数 i 若
    `i+abase >= 8`，从 `t6 + i*9` 取槽（大偏移物化）；
    标量存本地、struct 取址后拷贝。
  - **T2c 变参对齐**：删除 callee 寄存器 spill；prologue 把
    `t6 + nfixed*9` 存入 va_list 隐藏槽；`gen_va_start` 读取该槽；
    `gen_va_arg` 改为 `ap += 9`（对齐 trirv_cc 的块内正向）。
  - **T2d 回归**：tricpp 全语料（printf/varargs 重度使用）46/28/0 不回归。
- 验收：上述 5 组用例 tri-tcc 与 trirv_cc exit/输出一致；L2 第二列保持
  46/28/0。

### T3 45-trit 字面量全域（P1，✅ 0.1.32）

> 方言口径：字面量按 **45-trit 字**解释（raw 0..3^45−1）；有符号
> 解释为三补码（3^45−1 = −1）。这与 trirv_cc 一致：`x=3^45−1` 后
> `x/1e21` 为 0（−1/正数），不是数学正数除法。

- 红测试（先红）：
  1. `long x = 2954312706550833698642;`（=3^45−1）与
     `x == 2954312706550833698642`、`x/1e21`、`x > 3^44`；
  2. 中间值 `1477156353275416849321`（(3^45−1)/2）与 `+1` 回绕；
  3. 十/十六进制、U/L/LL 后缀；`3^45` 与更大字面量**必须拒绝**；
  4. 常量折叠与运行期一致（`return 3^45-1 + 1;`）；
  5. 全局/局部初始化、函数实参、比较。
- 原子步骤：
  - **T3a 词法**：`parse_number` 用 `unsigned __int128` 累加；超过
    3^45−1 报错；值 ≤2^64 走原路径，超 2^64 存入 `tri_big_lits[]`
    侧表并产 `TOK_CBIG`（索引在 `tokc.i`）。
  - **T3b SValue 通道**：新增 `VT_BIGLIT` 标志；`primary()` 生成
    `VT_CONST|VT_BIGLIT`、`c.i=idx`、类型按后缀（默认 9-tryte）。
  - **T3c 物化**：`load()` 遇 `VT_BIGLIT` 用 `tri_load_imm_hw`
    装载 128-bit 值；`gen_opil` 的常量融合对 BIGLIT 禁用。
  - **T3d 折叠**：`gen_opic` 对含 BIGLIT 的操作数取全 128-bit raw 值，
    按 45-trit `+ - * / % << >> & | ^` 与比较折叠；结果 <2^63 落普通
    常量，否则新建 BIGLIT；除零/越界诚实报错。
  - **T3e 转换/上下文**：cast 到窄类型先按 45-trit 语义截断；常量
    上下文（数组长度/枚举）超出 32-bit 时明确报错，不静默截断。
    **0.1.37 后审计更正**：此目标未完全达成——tri-tcc 的 case/enum
    >2^64 明确拒绝，但数组长度在 2^63/2^64/3^45−1 仍被接受；
    trirv_cc 的 case 2^31 失败 / 2^63..2^64 静默不匹配已于 **0.1.38
    根修**（45-trit `numw` + `load_imm128`）；数组长度 trirv_cc 已于
    **0.1.39 根修**（正整数字面量 + 单对象 ≤3^14 + 逐维乘积检查），
    tri-tcc 仍多处接受（CValue/尺寸通道，开放缺口）。见
    `docs/TCC-SECOND-COLUMN.md` §0.1.37 后审计、§0.1.38、§0.1.39。
- 验收：边界探针两列一致；超域字面量两列都拒绝（类/码一致）。

### T-FUZZ 差分模糊（T1/T2/T3 共用，P0，✅ 0.1.32）

- 生成器 `tools/fuzz_tcc_abi.py`：
  1. 随机参数个数 0..16、随机 int 值（含负/边界）、随机 struct
     1..4 字段，随机按值/返回组合；
  2. 随机 45-trit 字面量与 `+ - * / % == != < > << >> & | ^` 组合
     （含 3^45−1、(3^45−1)/2、超域拒绝样本）；
  3. 同一源交 **tri-tcc 与 trirv_cc** 编译，双 VM 运行，比较 exit/
     stdout；分歧即最小化落盘。
- 入册：确定性 seed=0，N≥64；ASAN 不适用（生成器 Python），
  编译产物异常/超时计入 FAIL。
- 验收：N=200（本地）+N=64（门禁）0 分歧；任何分歧先修根因，
  不改期望。

### 0.1.32 交付记录与已知边界

- **T1**：`gfunc_prolog` 对 struct 形参分配 9-圆整本地副本并从 aN/t6 块
  槽取源地址拷贝（`tri_copy_s0`）；`gfunc_sret` 对全部 struct 返回 0，
  隐藏 a0 指向调用方返回缓冲；struct 实参 `gaddrof` 传地址。
  验收：修改隔离/返回/参数+返回/含 char 整块拷贝/f().x 链式/
  返回再传参，两列 exit/输出一致。
- **T2**：调用方 `need_block = 变参 || 显式参数数 > 8-abase`，
  `sp -= block_bytes` 建参数块、t6=块基址、前 nreg 装 a/fa；
  被调方溢出参数从 **t6 块**读取（坑：曾误用下移后的 sp）；
  变参删除 callee spill，`va_start` 加载“t6+nfixed*9”指针槽，
  `va_arg` 正向 +9。验收：9/10/12 参数、sret+9、struct+9、
  变参 10、printf 9 参数全绿；tricpp L2 46/28/0 不回归。
- **T3**：词法用 `unsigned __int128` 累加，>3^45−1 拒绝；
  >2^64 值进侧表并产 `TOK_CBIG`（`VT_BIGLIT`），`load()` 用
  `tri_load_imm_hw` 物化；含 BIGLIT 的 `gen_opic` 关闭 64-bit 折叠、
  交 45-trit 运行时；`gen_cast` 处理 char 截断；`init_putv` 支持
  全局/static 9-tryte 初始化；`expr_const64` 对 BIGLIT 明确拒绝
  （数组长度/case/enum 不做静默截断）。BIGLIT 类型用 9-tryte
  `VT_INT`，保证同宽 usual conversions（unsigned 比较/除法）。
- **T-FUZZ**：随机 1..16 参数、1..4 字段 struct 按值/返回/sret+
  9 参数、随机 45-trit 字面量算术/比较、10% 超域拒绝样本；
  同一源 tri-tcc/trirv_cc 双编译双 VM 比较 exit/stdout。
- **已知边界（不阻塞 cpp 第二列；0.1.37 后审计更正）**：
  1. `(double)big` 大字面量→浮点转换明确报错；
  2. tri-tcc 的 **case/enum** >2^64 明确拒绝（`expr_const64` 对
     BIGLIT 拒绝）；**数组长度已于 0.1.44 根修**：维度 ≤3^14 +
     逐维乘积检查，2^31/2^63/2^64/3^45−1/负值/多维溢出明确拒绝；
     同时补向上栈 ABI（262144 起）与全局数据 ≤262144；
  3. trirv_cc 的 case 2^31 编译失败 / 2^63..2^64 静默不匹配——
     **0.1.38 已根修**（`N_CASE` 存 45-trit `numw`，分发走
     `load_imm128`；`trirv_cc_case_const.py` 11/11）；enum 实际支持到
     3^45−1。非字面量 case 常量现明确拒绝，不再静默按 0；
  4. 参考列 trirv_cc 两处已知偏差：`big u` 直接除（忽略 u 后缀，
     tcc 给 C 正确的无符号结果）、`(char)big` 走 8-bit（tcc 按
     ABI mod-243 给 242）；差分测试不把这些当 tcc 失败；
  5. 尚未做 BIGLIT 的 128-bit 常量折叠（运行时语义正确）；tri-tcc 的
     case/enum 常量上下文仍明确拒绝，trirv_cc 已按 45-trit 正确工作。

### T4 bitfield / _BitInt 容器（P2，✅ 0.1.33 拒绝位域；R5 已支持 _BitInt）

**2026-12-04 R5 更新**：`_BitInt(N≤64)` 已落地（`VT_BININT_EXACT` +
`_BinInt` 运行库，N>64 拒绝）；本节后续“明确拒绝 `_BitInt`”的实测记录
是 R5 之前的历史证据。**位域仍在 parse 层明确拒绝**，三进制位域仍是
独立语言扩展，不静默重定义。

- **架构判定**：C 位域是二进制字段语义，三进制字没有无歧义映射；
  `_BitInt(N)` 的 bit 宽度窄化同理。主路线 trirv_cc 在 parse 层就不支持
  （探针：位域 `L1: expect ';' got ':'`，`_BitInt` `expect ';' got 'x'`）。
  第二列跟随**已声明 C 子集**：解析层明确拒绝，不发明三进制位域、
  不静默错值、不内部断言。

#### T4 复核：地址可映射 ≠ 语义可映射（2026-12-01）

**当前行为（实测）**：

| 前端 | `struct { unsigned a:1; }` | `_BitInt(N)` |
|---|---|---|
| trirv_cc | `L1: expect ';' got ':'` | `L1: expect ';' got 'x'`（主路线仍未支持） |
| tri-tcc | `TriRV: bit-fields are not supported` | R5 前 `TriRV: _BitInt is not supported`；R5 后 N≤64 支持 |
| cpp 前端 | 类成员限 int/char，`unsigned a:1` ParseError | — |

**二进制 bit vs 三进制 trit**：bit=2 状态、步长 2^k；trit=3 状态、步长 3^k。
N 个二进制位需要 `t=ceil(N·log_3 2)` 个 trit 才装得下 2^N 个状态：

| N bit | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 16 | 32 | 64 |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 最少 trit | 1 | 2 | 2 | 3 | 4 | 4 | 5 | 6 | 11 | 21 | 41 |

3^t 个状态中只有 2^N 个合法：读写必须按 2^N 掩码，有符号域还要符号扩展。
若“一 bit 一 trit”平铺，N 位占 N trit，但二进制移位仍须乘 2^k，不能用
SLL ×3^k。

**方言运算符实测（0/1 值，trirv_cc）**：

| 表达式 | 三值本征结果 | 二进制 C 期望 |
|---|---|---|
| `1 ^ 1` | 2 | 0 |
| `1 << 1` | 3 | 2 |
| `7 >> 1` | 2 | 3 |
| `6 & 3` | 3 | 2 |
| `6 | 3` | 6 | 7 |
| `6 ^ 3` | 0 | 5 |

因此 C 位域的二进制 `& | ^ ~ << >>` **不能**直接映射到本征 TAND/TOR/
XOR/TNOT/SLL；需要掩码、×2^k 移位、二进制 NOT 的软件模拟层。

**地址/布局映射**：VM 地址单位=1 tryte（5 trit），字=9 tryte，
int 成员 9 对齐、char 1；没有 bit/trit 级指针。位域可以降为
`(容器 tryte 偏移, trit/bit 偏移, 宽度)`，或用 octet 视图
（8-bit byte = 2 tryte，`[lo=o%243, hi=o/243]`，见
`docs/trirv-octet-read-abi.md`）。C 禁止 `&bitfield` 与
`offsetof(bitfield)`，无需字段指针；load/store 是容器读改写。
**所以地址映射是可行的，也不是 blocker**；blocker 是宽度/值域/运算符/
提升规则与 ABI 布局的二进制语义。

**三条路线**：

1. **C 兼容二进制位域**：按上表装 2^N 状态，软件模拟二进制运算。
   技术可行，但这是二进制兼容层（与已退役方案 A 同源），与本征三值
   运算符冲突，必须显式开关/类型并文档化，不能静默改变语义。
2. **三进制字段 `_TritInt(N)`**：宽度按 trit，值域 3^N，运算就是本征
   TAND/TOR/XOR/TNOT/SLL；这是**新语言扩展**，不是 C 位域，需另定
   打包（5-trit tryte、trit 小端）、对齐、RMW、跨编译器 ABI。
3. **维持拒绝（当前）**：声明子集不含 C 位域/_BitInt，明确报错。

建议：C 位域保持拒绝；若需要三进制打包，另立 `_TritInt` 扩展；
若必须移植二进制结构体，另做显式二进制兼容层。不要把
`unsigned a:3` 静默重定义为 3 个 trit（C 程序员期望 0..7，三 trit
是 0..26）。
- 修复前证据：tri-tcc 位域静默接受且结果错（`s.a=5;s.b=20` 返回 31，
  期望 25）；`_BitInt(16)` 直接触发 `TRI_ADDI imm7` 断言。
- 落地（R5 前历史）：`struct_decl` 遇 `:` → `TriRV: bit-fields are not supported`；
  `parse_btype` 的 `TOK_BITINT` → `TriRV: _BitInt is not supported`。
  R5 后 `_BitInt(N≤64)` 改走 `VT_BININT_EXACT` + `_BinInt`，N>64 仍拒绝。
- 验收：`trirv_tcc_abi_e2e.py` 新增 2 个 REJECT 用例（两列都拒绝）；
  ABI 模糊 12% 样本生成位域/_BitInt/超域，要求两列都拒绝。
- 若未来要支持“三进制位域”，是独立语言扩展项目（语义/布局/ABI 需
  重新定义），不以 C 位域名复用。

### T5 第二列回归扩容（P1，✅ 0.1.33）

- 新增 10 个 C++ 用例（`test50`–`test59`）：默认实参、成员运算符
  `+ - == < >`、双类型函数模板、多继承虚分派、异常重抛/多层 catch、
  类模板默认参数+全特化、命名空间自由函数、前向指针成员、ctor/dtor
  日志、类按值+sret。
- 语料 **84（56 正例 + 28 反例）**；Python 原型、C 端口、tri-tcc
  第二列三路一致：L2 **56/28/0**，cport e2e **56 PASS / 0 FAIL / 28 SKIP**。
- 子集边界（发现但不扩语言面）：`operator*` 子集外、namespace 内
  全局变量不支持、类外方法定义/函数原型不支持、特化体数据成员解析
  失败——用例已改写为已声明子集形态。
- 模糊：`tests/trirv_tcc_cpp_fuzz.py` 对 10 个新用例随机替换整数字面量，
  Python 原型 vs tri-tcc 构建的 tricpp 逐字节比较；N=40 0 分歧
  （本地可扩 N）。

### T6 第二列 hermetic 化（P2，H1 ✅ / H2 blocked）

- **原措辞校正**：tricpp 是 C++→C 前端、自身源码是 C，不能“自己编
  自己”；自举需要 C 编译器。正确分层：
  - **H1 产物 hermetic（✅ 0.1.33）**：tri-tcc 从源码同时构建 tricpp +
    全部 guest 运行库，不链接任何 trirv_cc 产物；两次独立构建逐字节
    一致（234,119 B）；自检 + L2 样例 PASS。套件
    `tests/trirv_tcc_hermetic.py`。host tri-tcc 是种子（类比 L3 的
    stage0 gcc）。
  - **H2 guest tri-tcc 自举（blocked，2026-12-01 再审计）**：需要 guest
    版 tri-tcc 重建 tricpp。**语言面是第一硬阻塞**：tcc 自身源
    `unsigned __int128` 95 处（`tccpp.c`/`tccgen.c`/`tri-gen.c`/`tcc.h`，
    TCC_TARGET_TRIRV 下无条件使用），而 tri-tcc 不解析 `__int128`；
    `tcc.h` 的位域已于本日移除（`SymAttr`/`FuncAttr`/`sym_attr` 改
    普通字段，H1 243561 B 不变），但 `__int128` 仍在。其后是
    `errno.h`/`math.h`/`fcntl.h`/`setjmp.h`/`time.h`/`dlfcn.h` 等
    guest libc 头与实现、~10 万行 C 自编译、静态 libc/链接器、
    bootstrap 固定点。阶段顺序：① 语言面 → ② libc/OS 面 →
    ③ 链接/bootstrap；任一段都不是「补头文件」可完成。
- **T6b 硬阻塞再定性（2026-12-01，比“缺 __int128/位域”更深）**：
  TCC 自身源码是**二进制 C**（`int`/`long long` 32/64-bit、`<<`/`&`/`^`
  二进制、8-bit byte、ELF/哈希/位域）。TriRV 方言把 `& | ^ ~ << >>`
  定义为三值本征（实测 `1<<1=3`、`6^3=0`），`int` 是 45-trit。
  因此**不是补 __int128/头文件就能自举**：即使语法全通过，语义也会
  静默错编 TCC 的哈希/ELF/位运算代码。
  - 根修路线只有两条：
    A. **二进制 C 方言/兼容模式**（推荐）：显式模式提供 8/16/32/64-bit
       整数、二进制位运算/移位、byte 寻址与 ELF 视图，TCC 源码不改；
       `_TritInt(N)` 是三进制字段，不能替代。
    B. 把 TCC 源码移植到三值语义——ELFW/哈希/位域不可行，拒绝。
  - 在此之前，host tri-tcc 只能作第二列交叉编译器；H1 是 host 种子
    的产物 hermetic，不是自举。
- **已完成的前置根修**：`tcc.h` 位域全部改普通字段；新增
  `trirv_tcc_selfhost_probe.py` XFAIL 门禁（首个阻塞 guest errno.h）。
- **B1.0 已落地（2026-12-01）**：`cc/trirv_bin.c` 在 45-trit 字上实现
  8/16/32/64-bit 二进制加/减/乘/位运算/移位/比较；`trirv_bin_runtime.py`
  边界+随机 **576/576** 与 Python 二进制语义一致。同时根修 tri-tcc
  无符号 64-bit 常量 2^63..2^64−1 误走 `ADDI -1` 有符号物化
  （tri-gen load 走 unsigned raw）；H1 243561B/L2/ABI/L7 不变。
- **B1.1 已落地（2026-12-01）**：`_BinInt(8/16/32/64)` 类型
  （`VT_BININT` + 宽域，存储 9 tryte）；`+ - * & | ^ ~ << >>` 与
  比较在 gen_op/unary 降级为 `__bin_*` helper；赋值/cast 走
  `mod 2^N` 窄化。`trirv_binint_dialect.py` **15/15**（含 64-bit
  `2^64−1 * 3`、有/无符号右移、比较）。
  同时根修 `_BinInt` 常量物化：binary raw 不能按有符号负数加 3^45。
- **B2.0 已落地（2026-12-01）**：`_BinChar` 8-bit byte 容器：
  值域 0..255、存储 2 tryte（`sizeof=2`）、赋值/cast mod 256；
  数组/指针/结构体字段按 2-tryte 元素推进；全局/局部初始化写 2 tryte。
  `trirv_binchar.py` **11/11**。
- **B2.1 已落地（2026-12-01）**：`cc/trirv_binmem.c`：
  `_BinChar` 缓冲上的 8/16/32/64 小端读/写、`memcpy/memcmp/strlen`；
  `trirv_binmem.py` 用 ELF64 头字段 emulation 逐字节差分 **32/32**。
- **B2.2a 已落地（2026-12-01）**：`TRV_BINARY_INT=1` 模式把
  `int/unsigned/long` 映射到 `_BinInt(32/64)`；字面量同步映射、
  指针索引剥离 binint 缩放；运行时库用 `__TRIRV_NO_BINARY_INT__`
  排除自身重映射。根因修复：`_BinInt` 常量 0 不能走
  `tri_load_imm_hw(0)`（NOP 不清寄存器），改为小常量走立即数路径。
  `trirv_binary_int_mode.py` **8/8**（哈希 loop/指针/零/移位/乘法）。
- **B2.2b 已落地（2026-12-01）**：`TRV_BINARY_CHAR=1` 把
  `char/unsigned char` 与字符串字面量映射到 `_BinChar`（2 tryte，
  0..255，sizeof=2）；字符串初始化按 2-tryte 元素写入；数组/指针/
  结构体字段 stride 正确；与 `TRV_BINARY_INT` 可组合。
  `trirv_binary_char_mode.py` **9/9**（字符串/hash=63/结构体/255）。
- **B3.0 已落地（2026-12-01）**：`cc/trirv_bchar_libc.c` binary-char
  字符串/内存库：strlen/strcmp/strncmp/strcpy/strncpy/strchr/strrchr/
  strstr/memcpy/memmove/memset/memcmp/strdup；`trirv_bchar_libc.py`
  **13/13**。修 BINCHAR 局部数组尾部清零的 memset 计数（元素 vs
  字节），并给 `t1` 空指针守卫。
- **B3 剩余**：binary-char 版 stdio/FILE、malloc/errno、math/time/fcntl；
  ELF 字节视图。setjmp/longjmp 已于 2026-12-03 以调用点宏 + VM
  5100/5101 落地（见 `docs/GUEST-ABI-PHASE-S-V.md`）；malloc 32×2000
  压力已入 `trirv_guest_abi_subset`。
- 验收：H1 字节确定 + 无 trirv_cc 产物 + 自检/样例；H2 仅探针定性。

### B3.1–B4 / T6b 进展（2026-12-01 晚）— **未完成**

- **语言面闭合**：新增 `tinycc/tri-wide.h`（`tri_u128`：两 64-bit limb；
  host 用原生 `__int128`，guest `__TRIRV__` 用结构体 + 函数），
  tccpp/tccgen/tri-gen/tcc.h 全部去掉 `__int128` 依赖。位域此前已改
  普通字段。tri-tcc 源码现可由 tri-tcc 自身编译（binary_c profile）。
- **binary_c 根修**：`__bin_udiv/umod/sdiv/smod`（有/无符号）；规范
  二补码 raw；混合宽度/负常量/递减；常量折叠（typedef/enum 常量表达式）；
  浮点↔`_BinInt`；`gvtst_set` 对 0/1 寄存器值二次零测；`_BinChar`
  结构体字段偏移用 1-tryte byte pointer（旧 `char*` 把偏移乘 2）；
  相邻字符串字面量合并只去 1 个 NUL；`static inline` 被引用时先建
  ELF 条目（否则 `cstr_ccat` 等不生成）。
- **guest 运行面**：`cc/trirv_guest_math.c`（fabsl/floorl/powl/logl/
  ldexpl/strto*/qsort/setjmp 桩/信号量桩）、`tri_port_rt` 的
  binary_c read8/write8 分支、VM `TRV_ARGV8`/`TRV_PATH8` 双 tryte
  参数与路径、FCVT.F 整数位精确编码（`tf_from_i128`）。
- **实测**：host tri-tcc 在 `TRV_BINARY_INT=1 TRV_BINARY_CHAR=1` 下
  可构建 guest tri-tcc（约 700 KB），VM 中 `--version` 输出正常。
- **当前阻塞**：guest tri-tcc 编译真实 `.c` 挂起。根因是 TCC 内部按
  `char=1 byte` 建模，而 binary-char 的 `char` 是 2-tryte `_BinChar`：
  `memset(hash_ident,0,TOK_HASH_SIZE*sizeof(...))` 的 byte count 被
  memset 按元素（2 tryte）写 → 越界/破坏；CString/Section 偏移也混用
  byte/element。需要 byte-accurate Section/Writer，或在 TCC 内部分型
  “字符串 char（1 tryte）/二进制 byte（octet 视图）”。之后才是
  stage1→stage2 固定点。
- 探针：`tests/trirv_tcc_selfhost_probe.py`（XFAIL）现在会构建 guest
  tri-tcc、跑 `--version`、尝试编译样例，并记录上述阻塞。**不得宣称
  T6b 完成。**

## 5. 门禁与复现

- 套件：`tests/trirv_selfhost_l2_tcc.py`（慢套件；含 tri-tcc 新鲜度
  检查/重建 + ABI 探针 + 56/28 全语料）。
- 工具：`python3 tools/selfhost_tcc_column.py`（同一验收的独立入口）。
- 主路线回归：`tests/trirv_selfhost_l2.py`、`tests/trirv_cpp_frontend_e2e.py`。
- 提交边界：tinycc 仓与 trirv 仓分开提交；第二列验收记录进
  `docs/TCC-SECOND-COLUMN.md`。

## 6. 风险

| # | 风险 | 对策 |
|---|---|---|
| R1 | 为绿而放宽差分口径 | 反例比类+码；正例逐字节；ABI 探针固定字符串 |
| R2 | tri-tcc 旧二进制残留造成假绿 | 套件按 mtime 检查并在必要时 `make` 重建 |
| R3 | short/整数模型再次漂移 | ABI 探针进每次第二列套件，禁止只跑语料 |
| R4 | struct/栈实参改动破坏现有 46/28 | 每任务先跑第二列全量 + 主路线 L2/e2e |
| R5 | 两列实现互相「对齐错误」 | 以 Python 原型 + ABI 文档为第三方基准，不以任一列为真值 |


## 7. T6b 续作二（2026-12-01 深夜）— 真实 .c 已可编译，仍非自举

- **根修（宿主 tri-tcc 同样受益）**：
  - 非交换运算 `0 - _BinInt` 原实现交换操作数 → `-1` 字面量编成 1；
    现在左原生/右 `_BinInt` 时保序转换（减法/除法/取模/移位）。
  - `?:` 两分支常量与原生 int 混合时丢失 `_BinInt` 宽度/符号；
    `combine_types` 增加 `_BinInt` 公共类型分支（`-1` 分支恢复）。
  - 新增 `__tryte` 原生 5-trit 字节类型（size=1，0..242）。
- **guest 字节模型（部分）**：
  - `cc/trirv_mem_bytes.c`：`mem*` 按 tryte 字节计数（`__tryte`），
    bchar 库用 `-D__TRIRV_MEM_BYTES__` 排除重复 mem*；
  - CString/TokenSym/BufferedFile/文件名等字符计数 mem 调用改为
    `n * sizeof(char)`；TokenSym 分配/比较/拷贝修正；
  - TinyAlloc 的 buffer/p/bufend 改 `tal_byte`（guest=`__tryte`，
    host=`uint8_t`），修 guest 中 stride=2 的堆越界；
  - source 读取在 guest 走 `read8`（octet→双 tryte `_BinChar`）。
- **实测**：guest tri-tcc 可编译 `int main(void){return 7;}` 并产出
  TRV，VM 运行 exit 7（探针样例段已通过）。但样例对**源路径长度敏感**
  （长路径会因 Section/symtab 偏移错乱栈溢出），且自身源码编译仍在
  早期失败（当前 `stray '\'`；ELF symtab/strtab/Section 的
  byte 与 bchar 元素单位仍不一致）。guest 构建暂用 `TRV_NO_PREDEFS`
  跳过命令线 predefs（predefs 缓冲区在 guest 下仍被破坏）与
  `TRV_MAIN0` 单函数入口回退——都是**临时 workaround，不是语义完成**。
- **仍缺**：byte-accurate Section/symtab（或 TriRV 专用符号/重定位表）、
  guest predefs 修复、stage1 自编译、stage1≡stage2 固定点。
  验收：full gate 131 PASS + probe XFAIL；H1 宿主产物仍 hermetic。

## 8. T6b 续作三（2026-12-02）— byte-accurate 内存模型落地

- **关键转向**：guest tri-tcc 改用 **native char（1 tryte）+ binary int**，
  不再用 `_BinChar` 作为 TCC 内部 char。这样 `sizeof(char)=1`，
  Section.data / CString / strtab / ElfSym 的 offset 与指针步进一致，
  ELF symtab/strtab/哈希表恢复 byte-accurate；predefs 缓冲区也随
  `read()`（非 read8）恢复。
- **二进制 octet 输出**：text 指令流另存 `tri_text_words` 侧带（按槽
  索引，padding 清零），跳转链读写也走侧带；TRV/ELF writer 的
  `tri_write_le16/32` 改为直接 `fputc`，避免 guest native char
  装不下 243..255 被截成 `v%243`。
- **mem 字节模型**：`__tryte`（size=1）实现 byte-wise mem*；CString/
  TokenSym/BufferedFile 的字符计数拷贝乘 `sizeof(char)`；TinyAlloc
  buffer/p/bufend 用 `tal_byte`（guest `__tryte`）。
- **根修（host 同步受益）**：
  - `0 - _BinInt` 保序转换（负字面量不再变成正）；
  - `?:` 分支公共类型保留 `_BinInt`；
  - 指针索引负数：`_BinInt` raw 经 `__bin_to_native` 转原生有符号
    45-trit（修 `vtop[-n]` 动态负索引）；
  - `vrotb/vrott` 用元素循环替代 memmove（guest binint 下 size
    乘法/越界问题）；
  - case 排序改插入排序（guest qsort 不稳定），负 case 与 0 不再
    误判 duplicate；
  - syscall 6000+ 号由 VM 把负返回转 2^64+v，shim 用 `__tint`
    接回并转 int（修 open 错误返回被 3^45 取模成 81）。
- **实测**：guest tri-tcc（native char，约 698 KB）可编译
  `int main(void){return 7;}`、含负 case 的 switch 并运行正确；
  `--version`、predefs、real `main` 符号查找均正常；不再使用
  `TRV_NO_PREDEFS`/`TRV_MAIN0` workaround。
- **仍缺**：guest 全量编译 `tinycc/tcc.c` 极慢（数十 B VM 步），
  且尚未跑到结束；stage1→stage2 固定点未达成。T6b 未完成。

## 9. T6b 续作四（2026-12-02）— 浮点编码链路根修

guest 编译 `tccpp.c:2884`（2^96/2^64 字面量）报
`TriRV: float encode e-underflow`。逐层定位到 5 个独立 bug（全部已修）：

1. **guest 头文件原型缺失**：`cpp/c/port_tcc/math.h` 无 `logl`/`fabsl`
   声明，guest 编 tcc.c 时按隐式 `int` 返回截断（`logl(2^32)`≈1，
   e 估计成 1 后 underflow 循环耗尽）。顺带补齐 stdio/string/stdlib/
   unistd 的 `sprintf/fflush/vfprintf/remove/strpbrk/strerror/fdopen/
   realpath/strto*`、`brk`；guest 构建 0 implicit declaration。
2. **VM `FCVT.W.T` 非精确**：旧实现 `tf_dec`→double→截断，
   `61.0→60.999…→60`，零因 `tf_dec` 的 `mant=1.0` → 1。新增
   `tf_to_i128_trunc`：直接按 raw 的 (E,M) 整数解码
   `M×3^(E-bias-k)`，向零截断；超界饱和；Inf/NaN 沿用 0。
3. **VM `tf_add` 零元重编码**：单侧为零时旧代码用
   `tf_compose(mant=1.0, exp3)` 返回 `3^exp3`（`4.394+0.0=3.0`），
   使 guest `logl` 级数从 `sum=0` 起步全错。改为返回另一侧 raw；
   `0-b` 按翻转后的符号重装 sign 位。
4. **一元浮点负号寄存器 bug**：`tri-gen.c` `gen_opf(TOK_NEG)` 的
   zd 未过 `freg()`（tcc 槽位 8..15 溢出 3-bit 字段）且 `vtop--`
   后才 `get_reg`（复用源寄存器，FCVT.F 清零后 0-x=0）。改为 x
   仍存活时分配 + `freg(zd)` 编码。
5. **`binint_cast` 浮点常量折叠**：浮点常量走通用 CONST 分支，把
   `c.ld` 位模式当整数规范化，`(long long)61.0L` 编译期折叠成 0。
   新增浮点常量分支按真实数值转 int64 再 `tri_canon64`。

回归：新增 `tests/trirv_float_vm_cvt.py` 2/2；`trirv_float_libc_e2e`
4928/4928；`trirv_float_isa_e2e` 39/39；`trirv_binint_dialect` 31/31；
case/array/deadcode 套件全绿。guest tri-tcc 已能编译含
2^32/2^64/2^96/5.5 字面量的源文件并产出 exit 7 的 TRV。

全量自编译已重启（1.5T 步上限）；stage1/stage2 结果见后续提交。

### 9.1 stage1 已产出（2026-12-02）

在上述 5+3 个根因修复后，guest tri-tcc（native char + binary int，
699,317 B）完整编译 `tinycc/tcc.c` + 7 个 guest 运行时源文件成功：

- 步数 **363,359,576,871**（363.4B），4556 s，79.75 MIPS，exit 0；
- 产物 `tmp/probe/stage1.trv`，699,317 B，sha256
  `ff059576…64438f`；
- `stage1 -- --version` → `tcc version 0.9.28rc (TriRV Linux)`；
- stage1 编译 `one.c` → exit 7；编译 `farith.c`（2^96/2^64/5.5
  字面量）→ exit 7。

stage2（stage1 复编同一命令/源集）进行中；固定点尚未验收。

### 9.2 stage2 与固定点判据（2026-12-02）

stage1 复编同一命令/源集产出 stage2：

- 步数 **363,050,313,832**（363.05B），4593.7 s，79.03 MIPS，exit 0；
- `stage2.trv` 699,317 B，sha256 `5f164a17…89f613`；
- stage2 `--version` 正常、编译 one.c exit 7；
- **stage1 ≠ stage2**（同尺寸不同字节）。这符合自举链预期：
  stage1 是 nc_v6（宿主 tri-tcc 构建的 guest 编译器）产出，stage2 是
  stage1 自产；宿主种子与 guest 自产编译器对同一源码的代码生成存在
  差异。严格字节固定点应比较 **stage2 ≡ stage3**（stage3 由 stage2
  编译同一命令/源集）。

stage3 进行中；另新增 VM `TRV_PROGRESS_SEC=N` 心跳（SIGALRM +
SA_RESTART，默认关闭、零热路径开销，带/不带心跳产物逐字节一致），
用于长任务 steps/pc 观测。PGO 在 farith 基准无收益（76.6 vs 78.1
MIPS），未采用。

### 9.3 stage3 与固定点失败（2026-12-02）— 浮点常量自举不稳定

stage2 复编同一命令/源集产出 stage3：

- 步数 **362,886,325,924**（362.89B），4493.7 s，80.75 MIPS，exit 0；
- `stage3.trv` 699,317 B，sha256 `cdb2be38…0c3482`；
- **stage2 ≠ stage3**（147 字节差异，全部在 rodata；166,371 条代码字
  逐字节相同）。
- 行为验证：farith 编译结果 stage1=exit 7（正确），stage2/stage3=
  exit 1（错误）；同编译器重复编译确定，说明不是运行期随机。

根因（已定位到常量层）：

1. 浮点常量由 `gv` → `init_putv` 写 rodata（`tri_tf45_rodata` 是死
   路径），编码函数 `tri_tf45_raw` 的输入来自 **strtold 解析结果**。
2. guest `strtold` 对大字面量（2^63/2^64/2^32/2^96 等）用逐位
   `v*10+d` + 十次幂缩放，TF45 下累计误差达 1–16 ulp；宿主 tri-tcc
   （glibc strtold + binary128）是正确舍入。同一个字面量在
   nc_v6/stage1/stage2/stage3 中得到不同 TF45 raw。
3. 编译器自身的 `2^63`/`ln3` 等常量参与 `tri_tf45_raw` 的整数
   快路径/对数估计；这些常量逐代漂移后，stage2 的 rodata 中
   `2^64/2^32` 等常量变成 inf/0，进而 miscompile farith。
4. 因此当前不是“代码生成不确定”，而是 **十进制→TF45 转换未正确
   舍入**导致的常量池反馈不稳定。字节固定点需要：guest strtold
   对相关十进制正确舍入（大整数/大指数，建议 big-int 实现），以及
   `tri_tf45_raw` 用整数/大整数算法消除 logl/powl 依赖。

status：guest 自编译（stage1）已达成；**stage1≡stage2/
stage2≡stage3 均未达成，T6b 未完成**。

### 9.4 断环修复：无 libm 依赖的 TF45 编码 + 每 TU 方言重置

针对 9.3 的常量漂移，两处根修：

1. **`tri_tf45_raw` 去掉 logl/powl/floorl/ln3/2^63 浮点字面量依赖**：
   - 2^63 边界改为整数常量转 float（`(long double)(-9223372036854775807LL-1)`，
     精确），不再嵌入 `9223372036854775808.0`；
   - 归一化改为 while 除/乘 3（guest TF45 是精确指数移位），
     `mx = la × 3^33` 一次乘精确整数常量 5559060566555523ULL
     （<2^53；曾写 33 次乘 3，宿主 binary64 累积舍入致
     全局 `double g=2.5` 编码偏下、`(int)(g*2)=4`，门禁实证）；
   - M 用 `(uint64_t)(mx+0.5)` 整数舍入。
   编码结果只取决于解析值，guest 各代恒定。
2. **每 TU 重置 binary-int 方言**：`tri_lang_mode_reset()` 在
   `tcc_compile` 入口清 `tri_binary_int_init`。此前
   `__TRIRV_NO_BINARY_INT__`（trirv_bin.c）一旦命中会把全局
   `tri_binary_int` 永久置 0，导致其后的 guest_math/mem_bytes/
   port_rt/musl/libc 全部按原生 int 编译，与 TCC 的二进制 ABI 不符。

验证：float_isa 39/39、float_vm_cvt 3/3、float_e2e 144/144、
float_libc_e2e 4928/4928、tri_tcc_e2e 376/0。新的自举链
（nc_v9 714,680 B → stage1n → stage2n）运行中；固定点判据
stage1n≡stage2n（若宿主种子残留则 stage2n≡stage3n）。

## 10. T6b 固定点验收与后续加固决策（2026-12-02，文档先行）

状态：**stage1n 运行中；本轮只落文档，不改编译输入**。任何源码修改等
stage1n/stage2n 产物生成后再做，保证分段哈希与固定点比较可复现。

### 10.1 验收判据

- **黄金判据**：guest 代际字节不动点
  - `stage1n ≡ stage2n`（若第一代已收敛），或
  - `stage2n ≡ stage3n`（宿主种子过渡代之后的严格固定点）；
  - 加功能冒烟：`--version`、farith、边界常量（`2.5`、`2^63`、
    `2^64`、`2^96`、`1e300`）、跨 TU 方言切换。
- **诊断量，不是判据**：`nc_v9` vs `stage1n` 的 `.text/.rodata/.data`
  分段哈希。宿主 binary64/128 与 guest TF45 的十进制解析/折叠存在
  1 ULP 边界差；`nc_v9 == stage1n` 只说明种子代稳定，不单独宣告闭合。
- 判据口径：TRV1 槽制产物（本轮自举链默认 TRV1）；TRV2 松弛化由独立
  套件覆盖，不在本判据内。

### 10.2 宿主可移植性守卫（固定点后落地）

`tri_tf45_raw` 的 `mx = la × 3^33` 需要 `long double` 至少 106 bit
尾数（53 + 52.3）。macOS ARM64 是 binary128（113 bit）安全；
x86_64 SysV 80-bit（64 bit）与 Windows 64-bit（53 bit）会截断。
落地方式（host-only，不影响 guest）：

```c
/* host 路径已改为 binary64 位拆解 + bignum 精确编码，不再要求 106-bit */
return tri_tf45_bin64_exact(v);
```

guest TF45 路径仍为 raw 恒等（÷3/×3 为精确指数移位，3^33 为精确整数）。

**2026-12-02 实测更正**：本机 Apple clang 与 Homebrew clang 的
`LDBL_MANT_DIG` 都是 **53**、`sizeof(long double)=8`，不是文档原先
假设的 binary128。直接加 `#error` 会让 host 构建失败，因此该守卫
**尚未合入**；需要 `__uint128_t` 回退编码器或调整口径后再落地。

**2026-12-03 落地**：`__LDBL_MANT_DIG__ < 53` 硬拒绝；host 路径统一
改用 **binary64 位拆解 + 32-bit limb bignum** 精确编码
（`tri_tf45_bin64_exact`），不再依赖 long double 宽度。样本
2.5/100.0/100.5/1e8/1e300/-1e-300 与 140 个随机 binary64 对
`trirv_float.py` oracle 100% 一致；host seed 由旧路径 `1edc…` 变为
`842d0707…`。**精确 seed 的并行 p1 仍为 `dedc20b6…`**，说明 host
常量修正不改变 guest 自举产物。**2026-12-03 Phase S/V 后**新 seed
`nc_v26`（`ce87827b…`）的并行三代改为 **815,900 B / `10cae833…`**；
旧链 SHA 保留在 manifest 历史 stages。

**同日发现的 guest 缺口**：guest tri-tcc 对整数值浮点字面量
`100.0` / `1e8` / `1e30` / `1e300` 会编成 0（`2.5` 正常）；host
tri-tcc 编同一源码正常。该问题属于常量表示/编码路径，已记入
验收域 2/3 的待修项。

### 10.3 方言与 ABI 边界

- 短期保留 TU 级 `tri_binary_int` + `__TRIRV_NO_BINARY_INT__` +
  每 TU `tri_lang_mode_reset()`；这是 musl/TCC 的 ABI 安全网。
- 已实现函数体级 `__attribute__((trirv_native))`（token/FuncAttr/
  gen_function 保存恢复）；显式 `__tint`/`__tint2`/`_TritInt(N)`/
  `_BinInt(N)` 保持类型级；不对普通 `int` 做上下文相关语义推导。
- 函数指针跨界：native 与 binary 函数的调用约定必须完全一致
  （9-tryte 整字、a0..a7/fa0..fa7、返回槽）；方言只影响函数体内部
  算术/比较/逻辑指令选择。该约束加入 Mini-Selfhost 压力用例。

### 10.4 验证加固（固定点后落地）

新增 5–10 秒 Mini-Selfhost 门禁（单进程、多 TU、可重复）：

- 6–8 个混合文件，交替包含/不包含 `__TRIRV_NO_BINARY_INT__`；
- 边界浮点字面量 `2.5`、`2^63`、`2^64`、`2^96`、`1e300`；
- `va_list`、`setjmp/longjmp`、长分支（TRV2 松弛）；
- 同一命令连续编译两次，产物 SHA-256 逐字节一致。

### 10.5 VM 提速路线（固定点锁定后）

现状：约 73–81 MIPS；363B 步约 76 分钟。目标 1.3–1.6×（95–120 MIPS），
200+ MIPS 需更大改造，不作为既定收益。

1. **真实负载 PGO**：用 stage1n 编译 `tccpp.c` 截取 15–20 亿步采
   `.profraw`，`-fprofile-instr-use` + `-flto` 重编；farith 训练的
   PGO 已实测无收益（76.6 vs 78.1 MIPS）。
2. **只读代码段预解码缓存**：TRV1 `prog[]` / TRV2 流序指令只读
   （guest 不自修改代码）；按 PC/槽位缓存 `DecodedInsn{op,rs1,rs2,rd,
   imm,len}`，镜像加载/复位整体失效；调试器若写断点则单点失效。
   预计 1.2–1.4×，需先确认调试器实现。
3. **尾调用分派**：当前已是 computed goto（`vm_run_cg`），不是单一
   `switch`；`musttail` 需拆 handler 并改 ABI，风险高，放在最后评估。
4. 预解码 + PGO 之后再实测；不先调参。

### 10.6 当前断点

- `stage1n`（nc_v9 自编译）运行中，心跳 `TRV_PROGRESS_SEC=60`；
- 已完成：`nc_v9`（714,680 B）构建、farith exit 7、
  float_isa 39/39、float_vm_cvt 3/3、float_e2e 144/144、
  float_libc_e2e 4928/4928、tri_tcc_e2e 376/0、full gate
  132 PASS + 1 XFAIL / 0 FAIL；
- 待做：stage1n 冒烟 → stage2n → 固定点比较 → 10.2/10.4 落地。

### 10.7 自举编译时间优化：binint helper 根修（2026-12-02）

慢链 stage1n（per-TU 二进制方言修正后）在 97 分钟 / 434B 步时仍停留在
`tccgen.c`，确认瓶颈不是 VM 解码（VM 加载时已把指令预译码为 `Inst`），
而是 guest 运行时库的 `_BinInt` helper：

- `bin_mod(n)` 每次调用循环 32/64 次算 `2^n`，而 `__bin_add/sub/...`
  每次操作都调用；
- `__bin_udivmod` 逐位 64 次试商；`__bin_mul` 逐位 shift-add。

修复 `cc/trirv_bin.c`：

1. `bin_mod` 改为 `2^0..2^64` 静态查表；
2. 无符号除/余用原生 `/ %`（操作数 <2^64 <3^45，精确）；
3. n<=32 乘法原生乘后取模；n=64 拆 32-bit 高低半；
4. 左移=乘 2^k、右移=除 2^k、算术右移=带符号 floor 除法。

实测（farith 编译，nc_v9 vs nc_v10）：

| 指标 | nc_v9（旧） | nc_v10（新） | 变化 |
|---|---|---|---|
| 步数 | 6,088,915,479 | 1,518,005,601 | **4.01× 下降** |
| 墙钟 | 80.24 s | 15.13 s | **5.30× 下降** |
| 产物 | — | 逐字节一致 | 语义不变 |

回归：bin_runtime 816/816、binint 31/31、tri_tcc 376/0、full gate
132 PASS + 1 XFAIL / 0 FAIL（162.7s）。优化后的 nc_v10 正在跑
stage1o；预计自举墙钟 ~25–35 分钟。

### 9.5 stage1o 结果与“半验收”状态（2026-12-02）

stage1o（nc_v10 自编译）完成：

- 365,939,201,464 步，3705.1 s（61.75 min），98.77 MIPS，exit 0；
- 714,644 B；`--version` 正常；
- vs nc_v10：**code 段完全一致**（170,227 条指令逐字节相同），
  rodata 42 字节差异（宿主 seeds vs guest 自产常量边界）；
- 冒烟：farith exit 7；flits（2^63/2^64/2^96/ln3/2^32）exit 0；
  产物 code 一致、data 有常量级差异。

**验收状态：未通过七域验收，仅完成“构建+冒烟”。**

| 域 | stage1o 状态 |
|---|---|
| 1 固定点/确定性 | ❌ stage2o/stage3o 未比；双跑全量未做；42B rodata 未逐字节归因 |
| 2 三向差分 | ⚠️ c-testsuite 195+25 分类；C 三向 runner 10 例绿；≥150 条三向报告未归档 |
| 3 运行时语义矩阵 | ✅ setjmp（16 层+canary+64 轮浮点局部 fuzz）、va_list（int/long long/double/struct/指针 + 12 组随机布局 fuzz）、malloc（32×2000 + 1×100000）、qsort 回调和 24 层 include 已入 `tests/trirv_guest_abi_subset.py`；双编译 SHA 一致 + 双执行 |
| 4 Multi-TU/链接 | ✅ TRVOBJ v2 + 多对象链接/并行链；ELF64 ET_REL writer + reader/linker 闭环 |
| 5 ABI/ADR-40 | ✅ ADR-40 审计已实现；trirv_native 4 项；跨 TU native 矩阵待扩 |
| 6 workaround/宿主守卫 | ✅ host binary64 精确 TF45 + `<53-bit` 硬拒绝；40+140 随机 oracle |
| 7 分层门禁 | ⚠️ full gate 绿；固定点仍非每次门禁执行项 |

stage1o 是**候选固定点**，不是已验收产物；stage2o 后判定无效。

### 9.6 P 链固定点已锁（2026-12-02 15:19）

stage1o/stage2o 的 rodata 漂移与 farith exit 1 来自 TF45 编码器的宿主
常量路径。改为 guest 身份编码（`tri_tf45_raw` 的 `__TRIRV__` 分支：
`bits.u / 2^64`、`bits.u % 2^64`，不做 libm/3 的幂归一化）后重建 nc_v11，
再跑 P 链：

| 代 | 步数 | 墙钟 | 吞吐 | 大小 | SHA256 |
|---|---:|---:|---:|---:|---|
| stage1p | 363,091,884,797 | 3485.8s | 104.16 MIPS | 712,756 B | `7e2803e3…` |
| stage2p | 363,091,884,797 | 3547.7s | 102.34 MIPS | 712,756 B | `7e2803e3…` |

- 两代 steps **完全相同**；`selfhost_diff.py`：code / seg0 / seg1 全 0 字节差异；
- smoke 6/6（farith=7、flits=0、a9=45、a12=78、sret=34、va=55）；
- **`stage1p ≡ stage2p`，字节级固定点成立**；
- **stage3p（形式双跑）已完成**：363,091,884,797 steps / 3665.2s /
  99.07 MIPS / exit 0，SHA256 同为 `7e2803e3…`；`stage2p ≡ stage3p`
  code/seg0/seg1 全 0 字节差异，smoke 6/6。三代全部字节相等。

O 链（stage1o/stage2o）保留为历史诊断：stage1o code 与 nc_v10 相同、
rodata 42 B；stage2o code 与 stage1o 相同、rodata 203 B，但 farith exit 1，
smoke 5/6，已撤销。

### 9.7 q 链失败与 VM NOPRUN（2026-12-02 18:37）

全量 profile 定位到 prologue 20 槽预留区的 NOP 填充：13,647 个静态
NOP，动态约 100.98B steps（27.81%）。编译器侧 `JAL-over-padding` 在
farith 上 steps −25.5%、墙钟 −13.5%，但 `stage1q` 在最后 link 阶段
exit 1（`unresolved reference to ''`，空名 undefined symbol），未产出
镜像。prologue 审计显示 856 个函数的实际序言长度只有 16/24/28 B，
JAL 目标全部为 `pstart+20`，**不是简单的目标算错**；q 链作废。

改用 VM 加载期 NOPRUN 折叠（`-DTRIRV_NOPRUN`）：

- TRV1 连续 `ADDI x0,x0,0` 段标成 `OP_NOPRUN`，段内任意槽指向段尾；
- `v->steps` 保留原架构步数（`steps += skip-1`，`NEXT` 再 +1），
  `mtime` / `-m` 语义不变；定时器/软中断武装时退回逐条 NOP；
- farith：steps 不变、产物 SHA 不变、墙钟 20.15→17.10s（−15.1%）；
- `stage1r`（nc_v11 + NOPRUN VM）：363,091,884,797 steps（与 stage1p
  完全相同）/ 3023.5s / 120.09 MIPS；SHA 仍为 `7e2803e3…`，
  code/seg0/seg1 全 0 字节差异，smoke 6/6。**NOPRUN 不改变编译器输出，
  固定点基线仍为 p 链。**

q 失败根因已确认：宿主 tri-tcc 的 `decl_initializer()` 存在未初始化
栈局部读取。用 `-ftrivial-auto-var-init=pattern` 构建宿主后，同一组
8 TU 在 `tccgen.c:10599` 以 `0xAAAAAAAA…` 崩溃；用
`-ftrivial-auto-var-init=zero` 构建则逐字节复现 `nc_v11`。
`MallocPreScribble` 无影响（排除堆），ASAN/UBSAN 无报告（排除越界）。
JAL patch 只是改变宿主/guest 布局，让未初始化栈值从“恰好为零”变成
别的值，从而在 guest 链接期触发 +49 指令块与空名 undefined symbol。
宿主 seed 构建因此建议固定加 `-ftrivial-auto-var-init=zero`（见
manifest `build.seed_build.host_cflags`）。

`stage1s`（NOPRUN+LOADFAST）：363,091,884,797 steps（不变）/
2791.3s / 130.08 MIPS；SHA 仍为 `7e2803e3…`，smoke 6/6。相对 p 基线
3485.8s 下降 **19.9%**，相对 stage1r 再降 7.7%。

`stage1t`（再加 ARITHFAST）：同 steps，2413.2s / 150.46 MIPS；
SHA 仍为 `7e2803e3…`，smoke 6/6。相对 p 基线下降 **30.8%**，
相对 stage1s 再降 13.5%。`MUL`/`DIVU`/`REMU` 的 64-bit 快路径依据：
farith 命中 85.4% / 99.998% / 98.82%，TCC 前 15B 步 75.5% / 99.998% / 97.95%。

### 9.7 P2：TRVOBJ 目标文件与多 TU 链接（2026-12-03，自举链待复验）

`-c -o X.trvo` 现在输出 **TRVOBJ** 可重定位目标（不再要求 main）：

- text words（不含 `_start`/`__tri_syscall` 前置块）、rodata/data、bss/common 大小；
- 对象符号表（local/global/weak/UNDEF，section 相对偏移）；
- `TRI_PATCHES`（JAL/LUI 符号、加数、rd）；
- `.rela.rodata`/`.rela.data` 数据重定位记录；
- 所有 u32 字段用 **6 个 base-243 数字**（30 trit）编码，文件字节恒 0..242；
  guest 1-tryte char 与文本 `fgetc` 可直读，不依赖 write8/read8 二进制通道。

链接模式：`trirv-tcc -o prog.trv a.trvo b.trvo`（`tri_link_driver`，在
tcc 驱动之前拦截）。链接器布局 14 槽前置块 + 各对象 text，rodata/data/bss
按 9 tryte 对齐；全局强符号重复/未定义引用诚实报错；local 符号按对象 id
解析，同名 static 不串。host 与 guest（nc_v23 种子）均验证：

- 2 TU 函数调用 exit 42；
- data/rodata/全局指针 + static 同名 exit 8；
- 未定义/重复强符号 link exit 1；
- `tests/trirv_tcc_multi_tu.py` 18/18。

**状态（2026-12-03 08:36）：X 链三代固定点已锁**
`nc_v23 → stage1x ≡ stage2x ≡ stage3x`：740,285 B /
`25d5bc1c…` / 379,570,176,120 steps；stage1x 2274.7s、stage2x
2225.2s、stage3x 2162.4s（166.86/170.58/175.53 MIPS）；smoke 6/6。
stage1x 已实测自产 main/a/bin 三 `.trvo` 后链接 exit 42，并完成
main/util/bin 三对象并行编译→链接 exit 42。P2 功能/固定点闭环；
剩余为把并行构建接进 `build_selfhost.sh`（收益受 tcc.c≈39% 单 TU 约束）。

### 9.8 P2 并行多 TU 自举（2026-12-03）

`build_selfhost.sh --parallel [--jobs N]` / `make parallel`：

- 按 manifest `build.parallel.sources` 拆分 **17 个 TU**：
  `tcc.c/libtcc.c/tccpp.c/tccgen.c/tccdbg.c/tccasm.c/tccelf.c/tccrun.c/
  tri-gen.c/tri-link.c` + 7 个运行库；
- flags 去掉 `-DONE_SOURCE=1`，加 `-DONE_SOURCE=0 -fno-common`；
- 每 TU `trirv-tcc -c -o obj.trvo`，最多 `jobs` 个并发；
- 全部 `.trvo` 由同一个 guest linker 合并（14 槽前置块、段布局、符号解析、
  补丁回填），链接器补上 `__tri_syscall` 内建解析。

修复的拆分问题：`tri-isa.h` 在 `ONE_SOURCE=0` 下只给 `extern`
声明，`TRI_PATCHES/NTP/tri_text_*` 定义落在 `tri-gen.c`；链接器
`ld_resolve` 与 `tri_sym_final` 同口径解析 `__tri_syscall`。

实测（Apple M2，jobs=8）：

| 代 | 方式 | 大小 | SHA256 | 墙钟 |
|---|---|---:|---|---:|
| parallel1 | 17 TU 并行 + guest link | 815,148 B | `dedc20b6…` | — |
| parallel2 | parallel1 自编译 | 815,148 B | `dedc20b6…` | 1233.4s |
| parallel3 | parallel2 自编译 | 815,148 B | `dedc20b6…` | 1262.6s |
| parallel1_v26 | nc_v26，17 TU/jobs8 | 815,900 B | `10cae833…` | ~36min |
| parallel2_v26 | parallel1_v26，jobs4 | 815,900 B | `10cae833…` | ~48min（与 p3 并发） |
| parallel3_v26 | parallel1_v26，jobs4 | 815,900 B | `10cae833…` | 同上 |
| parallel1_fpfix | nc_v26，jobs8，TF45 精确 add/mul | 815,900 B | `dd592cd7…` | ~30min |
| parallel2_fpfix | parallel1_fpfix，jobs4 | 815,900 B | `dd592cd7…` | 与 p3 并发 |
| parallel3_fpfix | parallel1_fpfix，jobs4 | 815,900 B | `dd592cd7…` | 与 p2 并发 |
| parallel1_r2r4 | nc_v28，jobs8，R2–R4 | 818,532 B | `4ca3221d…` | ~30min |
| parallel2_r2r4 | parallel1_r2r4，jobs4 | 818,532 B | `4ca3221d…` | 与 p3 并发 |
| parallel3_r2r4 | parallel1_r2r4，jobs4 | 818,532 B | `4ca3221d…` | 与 p2 并发 |
| parallel1_r56 | nc_v29，jobs8，R5–R6 | 828,116 B | `ecc0be61…` | ~28min |
| parallel2_r56 | parallel1_r56，jobs4 | 828,116 B | `ecc0be61…` | 与 p3 并发 |
| parallel3_r56 | parallel1_r56，jobs4 | 828,116 B | `ecc0be61…` | 与 p2 并发 |
| parallel1_vla | nc_v30，jobs8，tri-tcc VLA | 828,793 B | `a33b5093…` | ~28min |
| parallel2_vla | parallel1_vla，jobs4 | 828,793 B | `2867bd60…` | 与 p3 并发 |
| parallel3_vla | parallel1_vla，jobs4 | 828,793 B | `2867bd60…` | 与 p2 并发 |
| parallel4_vla | parallel2_vla，jobs4 | 828,793 B | `2867bd60…` | p2 起固定点 |

`parallel1 ≡ parallel2 ≡ parallel3`；smoke 6/6（`split_fixed`/one 同 SHA）。
相比单 TU `stage2x` 2093.6s，**1.70× 墙钟收益**（20.6min vs 34.9min）。
`user` CPU 时间约 3194s，8 核并行度约 2.6×；瓶颈是 `tccgen.c` 单 TU
（约 10+ 分钟）和链接器 O(n²) 符号查表（约 2 分钟），不是进程数。
`make parallel` 使用当前 seed `nc_v30`（`b5b327e6…`）；`PARALLEL_OUT` 可覆盖输出。

### 9.9 目标格式定位（2026-12-03）

TriRV 1.x 原生可重定位格式定为 **TRVOBJ（`.trvo`）**：

- `-c -o X.trvo` / 多 `.trvo` 链接 / 局部/全局符号 / JAL·LUI 补丁 /
  `.rela` 数据回填均在 TRVOBJ 内闭环；
- 并行链 `parallel1≡parallel2≡parallel3` 与 X 链三代固定点均已归档；
- `.o` 的 ELF64 ET_REL writer 已实现（完整 symtab/strtab +
  `.rela.text/.rela.rodata/.rela.data`），本链接器可直接读 `.o`；
  外部 GNU 工具互操作仍是外围项（e_machine/reloc 未注册，
  `docs/TRIRV-ELF-ABI.md`），不作为自举/七域验收阻塞项；
- 外部 c-testsuite 证据：220 例 PASS 195（12 compile / 6 run /
  7 stdout 归因，见 `docs/C99-CORPUS-REPORT.md`）。

