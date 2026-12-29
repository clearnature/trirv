# TriRV 位宽/语言特性支持矩阵（2026-12-04 实测）


> **ADR-01 v2 字长修订注记（2026-12-29）**：XLEN 已由 45 trit 冻结为 **40 trit**（tryte/word 9→8、MOD 3^45→3^40、TF45→TF40 重推），冻结参数表与影响面盘点见 `docs/ADR-01-v2-trit40.md`、`docs/trit40-inventory.md`。本文中 45-trit / 9 tryte / 3^45 等表述属 trit-45 时期历史叙述，暂不改写；凡涉及现行参数处一律以 ADR-01 v2 为准。

本文回答“TriRV 到底支持多少位、`_BitInt`/VLA/位域/`_Complex`/ELF
现在到哪一步”。所有“支持/拒绝”均以当前仓库实测为准，不按路线图
或外部系统的寄存器宽度类推。

## 1. 参照系校准

| 外部说法 | 实际含义 | 与 TriRV 的比较口径 |
|---|---|---|
| x86 AVX2/AVX-512、ARM SVE 的 128/256/512 位 | SIMD **向量寄存器宽度**，多个 32/64 位标量打包 | 不是通用标量整数位宽；TriRV 单字是 45 trit |
| x86/ARM 的 `__int128` | 编译器用一对 64 位寄存器软件拼装 | 不是硬件标量 128 位；TriRV guest 无 `__int128` 类型 |
| 超算 1024/4096 位 | RSA/ECC 协处理器或 GMP/MPFR 多精度软件库 | 不是 CPU 通用寄存器；TriRV 的对应物是内存多字库 |
| “Claude 支持 10^100 位” | 文本生成/沙盒 Python 任意精度整数，无大整数 ALU | 不是语言/硬件位宽；受宿主内存限制 |

结论：比较“位宽”必须先区分 **ISA 标量字 / SIMD 向量 / C 类型容器 /
软件多精度库** 四层。

## 2. TriRV 实测矩阵

### 2.1 ISA 标量

| 项 | 实测值 | 说明 |
|---|---|---|
| 单字 | **45 trit**（9 tryte × 5 trit） | `3^45 ≈ 2.95e21`，二进制容量约 **71.3 bit** |
| 双字宽乘/除 | 90 trit（`mul90_lo` / `divmod243` 等） | 原生超过二进制 128 位 |
| 地址单位 | 1 tryte = 5 trit | `char` 占 1 tryte |
| 通用标量寄存器 | 45 trit | 没有 128/256/512 位标量寄存器 |
| 栈 | 向上增长，9 tryte 对齐帧 | 与 RISC-V 向下栈相反 |

### 2.2 TF45 浮点

| 项 | 实测值 |
|---|---|
| 总宽 | 45 trit = 1 符号 + 10 指数 + 34 尾数 |
| 尾数精度 | 34 trit ≈ **53.9 bit**（略高于 binary64 的 53 bit） |
| 指数范围 | 10 trit 有符号域（约 3^±29524） |
| 实现 | `float/float.h` 整数精确 add/mul/div/sqrt/cmp；host 端 binary64→TF45 精确编码 |

### 2.3 C 语言容器（不是二进制 8/16/32/64）

| 类型 | tri-tcc `sizeof` | trirv_cc | 说明 |
|---|---:|---|---|
| `char` | **1** | 1 | 1 tryte，0..242；不是 8-bit byte |
| `short` | **9** | 9 | 同宽；2026-12-05 起 trirv_cc 里是**独立类型**（`_Generic`/`typeof` 可区分） |
| `int` | **9** | 9 | 45 trit，不是 32-bit |
| `long` | **9** | 9 | 同上 |
| `long long` | **9** | 9 | 同上 |
| 指针 | **9** | 9 | 45-trit 地址 |
| `float`/`double` | **9** | 9（**无浮点后端**；TF45 排期 M3 之后接入。2026-12-06 用户拍板的边界：**同类型载体搬运放行**——声明、原型、指针、`sizeof`、`va_arg`、同类型赋值/传参/返回（`double a = b;`、`double f(double)`），float 与 double 同为 9-tryte 载体、互赋是原样拷贝；**编译期响亮报错**（`TRV-TEMP-FLOAT-GUARD`）的是浮点字面量、浮点算术 / 一元负号 / `++` / 复合赋值、关系与相等比较、真值判断、整数↔浮点转换（`(double)1`、`(int)d`、`double a = 1;`）） | tri-tcc = TF45 |
| `long double` | **9** | 9（≡ `double`，同一套载体搬运边界；`long double _Complex` 拼写已与 `_Complex long double` 等价） | |
| `_BitInt(N)` | N≤64：**9**；N>64 拒绝 | N≤64：**9**；N>64 拒绝 | 二进制语义：tri-tcc 存 `_BinInt` 运行库；trirv_cc 对象存原始位型（0..2^N−1），载入还原符号 |
| `__int128` | 拒绝（`__int128` undeclared） | 非 guest 类型 | 编译器实现内部仅 host 使用 |

注意：`_BitInt(N)` 的 `sizeof=9` 是 TriRV 的容器 ABI；N 只决定
值域/截断/运算宽度，不改变 9-tryte 存储。

### 2.4 软件大数层

`libc-musl/musl/bignum.c`：

- 肢基 **B = 3^13 = 1594323**，小端多肢；调用方缓冲容量决定上限；
- 已测：`200!`、`2^127−1`、`3^1000`、`(3^500+123)(3^500+77)`、
  `2^521−1`（M_521）、大乘逐肢对 Python oracle；
- API：`bn_from_int` / `bn_mul_small` / `bn_div_small` / `bn_sub_one` /
  `bn_mul_big` / `bn_cmp` / `bn_base_str`（base 3/12；原生默认 12，
  `bn_12_str`/`bn_3_str` 为常用包装）；十进制只在外部 oracle/兼容层。
- 256 肢容量约 `3^3328 ≈ 2^5272`，但这是**库容量**，不是 C 类型；
- 它不是 `_BitInt` 内核：没有二进制按位与/或/异或/移位/`mod 2^N`，
  也没有编译器 ABI/类型提升。

### 2.5 语言特性与格式

| 特性/格式 | tri-tcc | trirv_cc | 状态 |
|---|---|---|---|
| VLA | **支持** | **局部 N 维（≤8）+ N 维 VMT 形参**；3D/4D 已测 | 向上栈 + 每层 stride 槽；双前端 VLA/VMT 18 项 + 边界 18 项 |
| 位域 | 拒绝（`TriRV: bit-fields are not supported`） | 拒绝（2026-12-05 起消息说明原因与替代：int/`_BitInt(N)` 成员） | 二进制位语义未接入 |
| `_Complex` | 拒绝（`_Complex is not yet supported`） | **加减轻量**（pair ABI/size 18/`__real__`/`__imag__`） | 乘除/`conj` 未实现 |
| `_BitInt(N≤64)` | 支持 | **支持**（2026-12-05；`bi.c` 69 项与 clang -std=c23 逐值一致） | tri-tcc：`VT_BININT_EXACT` + `_BinInt`；trirv_cc：存储/转型/返回/静态初值处回绕，两个位精度操作数运算按常用算术转换结果类型回绕 |
| `_BitInt` 负数**全局**初始化 | **错编**（`_BitInt(4) g=-7` 读回 −4；2026-12-05 三列差分定位，未修） | 正确 | |
| `_BitInt(N>64)` | 拒绝（`maximum width is 64`） | 拒绝（同消息） | 需新二进制多肢类型（ADR-43 出主线） |
| `.trvo` TRVOBJ v2 | 支持 | — | 自举/并行链原生可重定位格式 |
| ELF64 ET_REL | 支持 `.o` writer + 本链接器 reader/linker | — | 内部闭环；external GNU 互操作未注册 |
| ELF64 ET_EXEC / loader | 无 | — | VM 只加载 TRV1/TRV2；`.elf` 仍是 ET_REL 检查镜像 |
| 缺失 `#include` | 报错 | **硬报错** `file:line: fatal error`（2026-12-04） | `cc_include.py` 14 项 |
| `volatile` | 支持 | **支持**（Type ADT quals，访存不合并） | `cc_honest_reject.py` |
| `#pragma pack` / `packed` | `packed` 属性待补拒绝 | **拒绝** | 二进制布局语义；tri-tcc 侧改动需重跑固定点链 |
| 浮点字面量 `0.5`/`1e-3` | 支持 | **未支持**（词法期诚实拒绝；2026-12-05 起消息指明「无浮点后端」；2026-12-06 起补齐 `1.` / `1f` 两个形态，并与语义层拦截共用统一诊断 `TRV-TEMP-FLOAT-GUARD`；门禁 `cc_float_guard.py` 135 项） | C++ 前端浮点透传的前置条件 |
| 浮点值的算术 / 比较 / 整浮转换（不带字面量） | 支持 | **未支持**（2026-12-06 起语义层响亮拒绝：此前 `double a = 1, b = 2; a / b` 静默按整数算、宿主 0.5 guest 0；同类型载体搬运放行，见 2.3 的 `float`/`double` 行） | 随 TF45 接入解除 |
| C11 `_Generic`/`_Alignas`/`_Alignof`/`union`/匿名成员/柔性数组/指定初始化/复合字面量/`typeof` | 支持 | **支持**（2026-12-05；`tests/c11_c23_cc.py`） | `_Alignas` 非 static 局部拒绝 |
| C23 `auto`/`constexpr`/`[[attribute]]`/`thread_local`/`nullptr`/`bool`/`0b`/`'`/`#elifdef`/`__VA_OPT__`/`__has_include` 族 | 支持 | **支持**（2026-12-05） | 浮点字面量是主线唯一 XFAIL |
| pp `#error` / 未知指令 / `#include_next` | 报错 | **报错**（2026-12-05；此前**静默忽略**） | `#error` 生效、`#elifdef` 不再落到 `#else` |
| `_Atomic` | — | **拒绝**（单线程 VM，非目标） | 准确消息（此前 `expect ';' got …`） |
| 全局静态初值常量折叠 | 支持 | **支持**（地址常量/三元/比较） | `cc_static_init.py` 53 项 |
| 变参调用 | 支持 | **支持**（TRVO 带变参标志；实参个数检查；函数指针调用布置参数块） | `cc_varargs.py` 16 项 |
| C99 变参宏 `...`/`__VA_ARGS__` | 支持 | **支持**（含 GNU `args...`、`, ## __VA_ARGS__`；2026-12-05。此前形参表遇 `...` 原地死循环——c-testsuite 00083/84/85/97 >300s 不返回，语料门禁跑 tri-tcc 未覆盖） | `cc_pp.py` 26 项 |
| `switch` 内 `continue` | 支持 | **支持**（2026-12-05 根修：此前跳未初始化标签槽，VM 静默 exit 0；`break` 另有 sp 过度回卷） | `cc_switch_ctrl.py` 33 项 |
| VLA 局部标记 | 支持 | **确定性**（2026-12-05 根修：`LOC` 表扩容后 `VLA_MARK` 悬空指针，ASan 实证 heap-use-after-free；4 个 VLA 兄弟块即稳定复现，输出字节随机） | 同上 B 组：连编 5 次逐字节 |
| 声明/标签作单语句体 | 拒绝 | **拒绝**（2026-12-05：`if (c) int x;` 曾静默编过，名字泄漏到外层块） | 同上 C 组 |
| 赋值/`++` 目标左值检查 | 拒绝 | **拒绝**（2026-12-05：`a + b = 5`、`f() = 7`、数组整体赋值曾静默编过）；const 写保护仍未做（const 解析后丢弃） | `cc_pp.py` 外；见 PITFALLS |
| 复合赋值左值单次求值 | 支持 | **支持**（2026-12-05 根修：`*getp() += 5`、`p[i++] += 1` 的地址副作用曾执行两次——静默错编；按语句站点分配帧内地址槽） | `cc_compound_lvalue.py` 27 项 |
| 调用点活跃临时 ≥8 | 支持 | **支持**（2026-12-05 根修：`TPOOL[7]==a0` 为活跃临时时，调用后恢复临时把返回值冲掉——`v[0]+(…+(v[7]+f()))` 宿主 136、trirv_cc 44）；深度 15 临时池耗尽诚实拒绝 | `cc_expr_depth_vla.py` 56 项 |
| VLA 维度表达式 | 支持 | **支持**（2026-12-05 根修两处：维度含调用的函数曾被当叶子——ra 不存、形参被冲掉；`int v[2 * n]` 曾被当定长数组错拒） | 同上 |
| `_Complex` 上下文 | 部分 | `c = a ± b` / `c ±= …` / `return a ± b` 支持；其余上下文（声明初始化式、实参）此前静默错编，现**诚实拒绝** | `cc_compound_lvalue.py` C 组 |
| VMT 形参维度以常量开头 `int p[2 * n]` | 支持 | **拒绝**（parse error，诚实） | 未入契约 |

#### 2.5.1 C++ 前端（`cpp/`，运行在纯三进制 VM 语义之上）

| 特性 | 状态 | 验收 |
|---|---|---|
| 类/继承/多继承/虚/RTTI/异常/模板（0.1.0 子集） | 支持 | 语料 57 正例 / 33 反例 |
| 第一档（2026-12-05）：`template<class T>`、`bool/true/false`、字符字面量、三目、前缀/后缀 `++`/`--`、复合赋值、`switch/case/default`+`break`/`continue` | **支持** | 语料 +11 正例（clang++ oracle 逐例一致，trirv_cc ≡ tri-tcc）/+18 反例 |
| 第二档（2026-12-05）：隐式默认构造 / 隐式非平凡析构合成；子对象生命周期（规范化初始化清单、成员初始化列表、构造中途异常展开、逆序析构）；EH 两段式降级重做（守卫区递归守卫、效果语句两段化、handler 快照、析构包装器） | **支持** | 语料 +9 正例 / +2 反例（共 77 正 / 53 反）；clang++ oracle 逐例一致；**VM + 宿主降级 C 双面对拍**；`cpp_frontend_e2e.py` 241 项；L2 自译 77/53 双列字节恒等 |
| 前置缺口：数组、多声明子、`do-while`、`enum`、`long/short/unsigned`、`sizeof`、局部 `static`、`struct` 别名、普通类外联方法定义 | 未支持（诚实拒绝） | 30 探针实测接受 4 |
| 第三档：虚析构函数；第四档：`nullptr`/`auto`/范围 `for` | 待做 | — |
| 异常已知边界：catch 按值（E0，仅类引用/基本型）、析构体异常逃逸=terminate 134、异常对象 ≤72 tryte | 诚实边界 | test83–85 / test47b |

> 2026-12-05 第二档起，异常「try 体顶层语句以外形态」的静默错编已关闭（x1–x33
> 探针 29/29 对齐 clang++）——降级 C 在**宿主 clang** 上的运行值对拍是独立于 VM
> 的第三个证伪面（本轮 4 个新缺陷中 3 个由它首次暴露）。

> 纯三进制主线（ADR-43）：位域、`_BitInt`、外部 GNU ELF 属于可选
> 二进制兼容分支，不作为 trirv_cc 主线的发布阻塞项；原生大整数用
> `_TritInt(N)` / `bignum_tri`。

## 3. 对“直接复用 bignum / 纯前端降级”的校正

1. **`_BitInt(1..4096)` 不能直接复用 `bignum_tri`**：
   - `_BitInt` 要求二进制位宽、二进制按位/移位、`mod 2^N` 和 C 类型
     提升/ABI；`bignum_tri` 是 base-3^13 的有限 API 整数库。
   - 需要新的 `_BinBig` 多肢二进制类型 + 运行库（加法进位、乘法、
     除法、按位、移位、`mod 2^N`、符号扩展），再谈 65..4096。
   - 6 位宽度域（bit20–25）存不下 4096；类型元数据也要扩展。
2. **VLA 不是纯前端**：TCC 通用 VLA 假定向下栈；TriRV 向上栈必须
   分离基址/栈顶（本日已实现），并处理嵌套作用域、goto/break/return。
3. **位域不是“布局后加掩码”即可**：TCC 的 `BIT_POS/BIT_SIZE` 与
   `_BinInt` 宽度共用 `VT_STRUCT_MASK`；需独立位域元数据 + 二进制
   读写降级，且要定义与 trirv_cc 一致的布局 ABI。
4. **`_Complex` 不是 `struct {double,double}` 一行宏**：要改类型系统、
   提升、参数/返回 ABI、常量、`__real__/__imag__`、乘除运行时。
5. **外部 GNU ELF 互操作不是只补 writer**：
   - `e_machine=243` 是 EM_RISCV 占位，TriRV 无注册号；
   - reloc type 是本仓库自定义，GNU `readelf` 显示 Unknown；
   - GNU `ld` 不认识 TriRV 指令/重定位，无法链接；
   - 可实现**自有 psABI 的 ELF loader** 和标准结构导出，但“GNU ld/
     loader 直接消费”需要外部 ABI 注册与工具链支持，不能由本仓库
     单方面完成。

## 4. 分阶段落地建议

| 阶段 | 内容 | 验收 |
|---|---|---|
| P0（已完成） | 本矩阵 + 现状测试 | 实测数字与拒绝消息入档 |
| P1（已完成） | tri-tcc VLA | `tcc_vla.py` 12/12（含 VMT 形参/typeof）；c-testsuite 00207 PASS |
| P2 | 位域（8/16/32/64 存储单元；独立位域元数据） | 结构体布局/读写/有符号扩展测试；trirv_cc 差分 |
| P5 | `_Complex float/double` | 加减轻量 10 项已交付；乘除运行时后续 |
| P4 | `_BitInt(65..4096)` 新 `_BinBig` 多肢类型 | 128/256/512/1024/4096 双编译器差分 |
| P5 | trirv_cc 对齐 P1–P4 | 两前端同源差分 |
| P6 | 自有 ELF psABI + loader；GNU 工具结构兼容 | `readelf/nm` 结构；VM 直载；GNU ld 互操作单列外部依赖 |

阶段之间必须重建自举链与全量门禁；不能把“前端接受语法”当作
“语义/ABI 已完成”。

## 5. 当前验证状态（2026-12-05）

- 门禁：**148/148 PASS**；热 78.8s、冷 339.1s。
- c-testsuite：**196 PASS / 24 精确分类 / 0 unexpected**；00207 VLA
  已由 honest_reject 转为 PASS。
- 自举：seed `nc_v30` 754,118 B / `b5b327e6…`；
  `parallel2_vla ≡ parallel3_vla ≡ parallel4_vla` = 828,793 B /
  `2867bd60…`（p1 首代桥接 `a33b5093…`）。
- 仍未支持：tri-tcc 位域/`_Complex`/`_BitInt(N>64)`（及 `_BitInt` 负数全局初始化错编）；
  trirv_cc **浮点后端**/位域/`_Atomic`/宽字符串/`#embed`/`enum : T`；外部 GNU ELF loader/ld 互操作。
- 2026-12-05 更新（二）：门禁 **164/164 PASS**（340.2s）。C++ 第一档语料
  68 正例 / 51 反例；strict oracle 119 语料 0 未分类；trirv_cc 既有缺陷
  #8–#12 见 `TRIRV-COMPLETE-FUNCTIONALITY.md` P10。
- 2026-12-05 更新：门禁 **161/161 PASS**（291.4s；L3 stage2 固定点纳入
  默认口径）。trirv_cc 第一批补齐与两例自举根因见
  `TRIRV-COMPLETE-FUNCTIONALITY.md` P9 执行记录；stage1 自编译堆峰值
  76.1%（38,271,519/50,266,112 tryte，AST/token 释放前为 99.86%+溢出）。
