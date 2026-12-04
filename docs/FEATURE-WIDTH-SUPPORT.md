# TriRV 位宽/语言特性支持矩阵（2026-12-04 实测）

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
| 实现 | `float/trirv_float.h` 整数精确 add/mul/div/sqrt/cmp；host 端 binary64→TF45 精确编码 |

### 2.3 C 语言容器（不是二进制 8/16/32/64）

| 类型 | tri-tcc `sizeof` | trirv_cc | 说明 |
|---|---:|---|---|
| `char` | **1** | 1 | 1 tryte，0..242；不是 8-bit byte |
| `short` | **9** | 9 | TriRV 子集把 short 提升为 9-tryte |
| `int` | **9** | 9 | 45 trit，不是 32-bit |
| `long` | **9** | 9 | 同上 |
| `long long` | **9** | 9 | 同上 |
| 指针 | **9** | 9 | 45-trit 地址 |
| `float`/`double` | **9** | 9 | TF45 |
| `long double` | **9** | 拒绝 | trirv_cc 未接入 |
| `_BitInt(N)` | N≤64：**9**；N>64 拒绝 | 未支持 | 二进制语义，存 `_BinInt` 运行库 |
| `__int128` | 拒绝（`__int128` undeclared） | 非 guest 类型 | 编译器实现内部仅 host 使用 |

注意：`_BitInt(N)` 的 `sizeof=9` 是 TriRV 的容器 ABI；N 只决定
值域/截断/运算宽度，不改变 9-tryte 存储。

### 2.4 软件大数层

`libc-musl/musl_tri/bignum_tri.c`：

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
| 位域 | 拒绝（`TriRV: bit-fields are not supported`） | 拒绝 | 二进制位语义未接入 |
| `_Complex` | 拒绝（`_Complex is not yet supported`） | **加减轻量**（pair ABI/size 18/`__real__`/`__imag__`） | 乘除/`conj` 未实现 |
| `_BitInt(N≤64)` | 支持 | 未支持 | `VT_BININT_EXACT` + `_BinInt` |
| `_BitInt(N>64)` | 拒绝（`maximum width is 64`） | 未支持 | 需新二进制多肢类型 |
| `.trvo` TRVOBJ v2 | 支持 | — | 自举/并行链原生可重定位格式 |
| ELF64 ET_REL | 支持 `.o` writer + 本链接器 reader/linker | — | 内部闭环；external GNU 互操作未注册 |
| ELF64 ET_EXEC / loader | 无 | — | VM 只加载 TRV1/TRV2；`.elf` 仍是 ET_REL 检查镜像 |
| 缺失 `#include` | 报错 | **硬报错** `file:line: fatal error`（2026-12-04） | `trirv_cc_include.py` 14 项 |
| `volatile` | 支持 | **支持**（Type ADT quals，访存不合并） | `trirv_cc_honest_reject.py` |
| `#pragma pack` / `packed` | `packed` 属性待补拒绝 | **拒绝** | 二进制布局语义；tri-tcc 侧改动需重跑固定点链 |
| 浮点字面量 `0.5`/`1e-3` | 支持 | **未支持**（解析期诚实拒绝） | C++ 前端浮点透传的前置条件 |
| 全局静态初值常量折叠 | 支持 | **支持**（地址常量/三元/比较） | `trirv_cc_static_init.py` 53 项 |
| 变参调用 | 支持 | **支持**（TRVO 带变参标志；实参个数检查；函数指针调用布置参数块） | `trirv_cc_varargs.py` 16 项 |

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
| P1（已完成） | tri-tcc VLA | `trirv_tcc_vla.py` 12/12（含 VMT 形参/typeof）；c-testsuite 00207 PASS |
| P2 | 位域（8/16/32/64 存储单元；独立位域元数据） | 结构体布局/读写/有符号扩展测试；trirv_cc 差分 |
| P5 | `_Complex float/double` | 加减轻量 10 项已交付；乘除运行时后续 |
| P4 | `_BitInt(65..4096)` 新 `_BinBig` 多肢类型 | 128/256/512/1024/4096 双编译器差分 |
| P5 | trirv_cc 对齐 P1–P4 | 两前端同源差分 |
| P6 | 自有 ELF psABI + loader；GNU 工具结构兼容 | `readelf/nm` 结构；VM 直载；GNU ld 互操作单列外部依赖 |

阶段之间必须重建自举链与全量门禁；不能把“前端接受语法”当作
“语义/ABI 已完成”。

## 5. 当前验证状态（2026-12-04）

- 门禁：**148/148 PASS**；热 78.8s、冷 339.1s。
- c-testsuite：**196 PASS / 24 精确分类 / 0 unexpected**；00207 VLA
  已由 honest_reject 转为 PASS。
- 自举：seed `nc_v30` 754,118 B / `b5b327e6…`；
  `parallel2_vla ≡ parallel3_vla ≡ parallel4_vla` = 828,793 B /
  `2867bd60…`（p1 首代桥接 `a33b5093…`）。
- 仍未支持：tri-tcc 位域/`_Complex`/`_BitInt(N>64)`；trirv_cc
  `_BitInt`/VLA/位域/`_Complex`；外部 GNU ELF loader/ld 互操作。
- 2026-12-05 更新：门禁 **161/161 PASS**（291.4s；L3 stage2 固定点纳入
  默认口径）。trirv_cc 第一批补齐与两例自举根因见
  `TRIRV-COMPLETE-FUNCTIONALITY.md` P9 执行记录；stage1 自编译堆峰值
  76.1%（38,271,519/50,266,112 tryte，AST/token 释放前为 99.86%+溢出）。
