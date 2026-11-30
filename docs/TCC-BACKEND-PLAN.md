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
| varargs | `gfunc_prolog`、`gen_va_start/gen_va_arg` | a[areg..7] spill；ap 向下步进 9 | 无 |
| 链接 | `tri-link.c` | 静态函数前向声明按名回退 | — |
| 浮点 | `tri-gen.c` TF45 | FLW/FSW、rodata 常量池 | 未在第二列语料覆盖 |

## 2. 语义不变量（第二列验收基线）

1. **数据模型**：`sizeof(char)=1`，`sizeof(short|int|long|long long|
   void*)=9`；`short≡int`（不窄化）。同一探针在两列必须逐字符相同。
2. **参数 ABI**：所有实参占 9 tryte，按声明顺序**向下**排
   （`&b = &a - 9`）；返回值在 a0；ra/s0 固定存 `s0-9/s0-18`。
3. **varargs**：`va_list` 指向首个未取 9-tryte 槽；`va_arg` 取后
   `ap -= 9`；被调方负责把寄存器实参 spill 到帧内，调用方不留影子区。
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
     BIGLIT 拒绝）；但 **数组长度**并非全部拒绝：2^63/2^64/3^45−1
     实测接受并运行，属第二列真实缺口。trirv_cc 已于 0.1.39 改为
     正整数字面量 + 单对象 ≤3^14 + 逐维乘积检查，超限明确拒绝；
  3. trirv_cc 的 case 2^31 编译失败 / 2^63..2^64 静默不匹配——
     **0.1.38 已根修**（`N_CASE` 存 45-trit `numw`，分发走
     `load_imm128`；`trirv_cc_case_const.py` 11/11）；enum 实际支持到
     3^45−1。非字面量 case 常量现明确拒绝，不再静默按 0；
  4. 参考列 trirv_cc 两处已知偏差：`big u` 直接除（忽略 u 后缀，
     tcc 给 C 正确的无符号结果）、`(char)big` 走 8-bit（tcc 按
     ABI mod-243 给 242）；差分测试不把这些当 tcc 失败；
  5. 尚未做 BIGLIT 的 128-bit 常量折叠（运行时语义正确）；tri-tcc 的
     case/enum 常量上下文仍明确拒绝，trirv_cc 已按 45-trit 正确工作。

### T4 bitfield / _BitInt 容器（P2，✅ 0.1.33：明确拒绝）

- **架构判定**：C 位域是二进制字段语义，三进制字没有无歧义映射；
  `_BitInt(N)` 的 bit 宽度窄化同理。主路线 trirv_cc 在 parse 层就不支持
  （探针：位域 `L1: expect ';' got ':'`，`_BitInt` `expect ';' got 'x'`）。
  第二列跟随**已声明 C 子集**：解析层明确拒绝，不发明三进制位域、
  不静默错值、不内部断言。

#### T4 复核：地址可映射 ≠ 语义可映射（2026-12-01）

**当前行为（实测）**：

| 前端 | `struct { unsigned a:1; }` | `_BitInt(16)` |
|---|---|---|
| trirv_cc | `L1: expect ';' got ':'` | `L1: expect ';' got 'x'` |
| tri-tcc | `TriRV: bit-fields are not supported` | `TriRV: _BitInt is not supported` |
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
- 落地：`struct_decl` 遇 `:` → `TriRV: bit-fields are not supported`；
  `parse_btype` 的 `TOK_BITINT` → `TriRV: _BitInt is not supported`。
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
  - **H2 guest tri-tcc 自举（blocked，0.1.37 后审计重排）**：需要 guest
    版 tri-tcc 重建 tricpp。**语言面是第一硬阻塞**：tcc 自身源
    `unsigned __int128` 60 处 / 6 文件（`tccpp.c`/`tri-gen.c`/`tcc.h`
    在 `TCC_TARGET_TRIRV` 下无条件使用），而 tri-tcc 不解析
    `__int128`；`tcc.h` 的 `SymAttr`/`FuncAttr`/`sym_attr` 位域又被
    T4 明确拒绝。其后才是 `errno.h` 等头文件与 fcntl/sys/stat/mman/
    dlfcn/setjmp/time 宿主 libc 面、~10 万行 C 自编译、静态 libc/
    链接器、bootstrap 固定点。阶段顺序：① 语言面 → ② libc/OS 面 →
    ③ 链接/bootstrap；任一段都不是「补头文件」可完成。列为独立工程，
    不在本轮宣称完成。
- 验收：H1 字节确定 + 无 trirv_cc 产物 + 自检/样例；H2 仅探针定性。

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
