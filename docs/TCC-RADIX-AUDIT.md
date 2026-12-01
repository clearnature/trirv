# TCC 后端进制中立性审计（2026-12-01）

状态：审计完成；死代码补丁 bug 已在 0.1.41 根修（tinycc 仓）。
对象：`tinycc/tri-gen.c`（TriRV 后端）、`tccgen.c`/`tccpp.c`（通用层）、
TriRV 方言与 ABI。

## 1. 结论

1. **`return` 后死代码 bug 不是 TCC 原始架构问题，也不是「三进制本身」
   的问题，而是 tri-gen 移植适配层的补丁记账 bug。**
   上游 `tccgen.c` 的 `greloca()` 明确有：
   ```c
   if (nocode_wanted && s == cur_text_section) return;
   ```
   tri-gen 自建的 `tri_add_patch()` / `tri_add_patch_idx()` 绕过了
   `greloca`，却漏掉这条不变量；又用 `ind - 4` / `ind - 8` 登记
   被 `o()` 抑制（未发射）的指令槽，槽位落到上一条指令上。
   `return 5; side();` 时，死 `side` 调用的补丁正好落在 return 跳转槽，
   链接器把 return 改写成 call side。
2. 上游架构本身能正确处理死代码：同一份 TCC 源码构建的宿主 arm64
   `tcc` 对 `int f(){ return 5; side(); }` 只发射 `mov w0,#5`，不发射
   side 调用，也没有 side 重定位。
3. 修复：`tri_add_patch*` 增加 `if (nocode_wanted) return;`（4 行），
   与 `greloca` 不变量对齐。TDD：`tests/trirv_tcc_deadcode.py` 5/5。
4. **当前 TriRV 分支不是「进制中立」架构**：它是「二进制宿主 + TCC
   通用前端 + TriRV 专用后端 + 三值方言补丁」的组合。目标后端按 ISA
   硬编码是 TCC 的正常设计（x86/ARM/RISC-V 同理）；问题在通用层仍
   残留二进制/字节/64-bit 假设，且方言把 `& | ^ ~ << >>` 定义为
   三值本征，不是 C 二进制语义。

## 2. 上游不变量与我们的偏离

| 层 | 上游 | 我们的偏离 | 分类 |
|---|---|---|---|
| 死代码抑制 | `CODE_OFF` + `o()` 抑制 + `greloca` nocode 守卫 | `tri_add_patch*` 无守卫，`ind-4` 别名上一槽 | 适配 bug（已修） |
| 目标后端 | 每 ISA 一个 `*-gen.c`，硬编码指令编码/寄存器 | `tri-gen.c` 硬编码 45 trit/9 tryte/5 trit、TRV1 | 正常后端分工 |
| 常量 | `CValue` 64-bit | 45-trit 字面量需 BIGLIT 侧表；case/enum 仍 64-bit | 通用层二值假设 |
| 类型尺寸/布局 | 字节/bit、ELF align | tryte 尺寸 + 9 对齐 + `__tint2` 特例 | 适配补丁，未抽象 |
| 位域 | `VT_BITFIELD`、bit_pos/bit_size | 明确拒绝（T4） | 语义域冲突 |
| 对象格式 | ELF/COFF/Mach-O | TRV1/TRV2 自定义 | 后端/链接层替换 |
| char/字节 | 8-bit byte | char=1 tryte；octet 视图=2 tryte/8-bit | 双视图 |
| 位运算/移位 | 二进制 C | 三值本征 TAND/TOR/XOR/TNOT、×3^k | 语言方言 |

## 3. 硬编码清单（代表性，非穷尽）

- `tri-gen.c`：`45`（字 trit）、`9`（tryte/字）、`5`（tryte trit）、
  `243`、`1594323`（3^13）、`3486784401`（3^20）、LUI/ADDI 分段、
  `TRI_T6`、TRV1 writer、全部寄存器编码。
- `tccgen.c`/`tccpp.c`：`CValue.v/ull` 64-bit、`type_size` 的
  byte/bit 假设、`VT_BITFIELD`/`bit_pos`、`CHAR_BIT`、ELF relocation、
  `align`、`setjmp`/varargs 的 64-bit/字节假设。
- TriRV 方言：`& | ^ ~ << >>` 三值本征、`char=1 tryte` 但
  `CHAR_BIT=8`/octet 视图、`__tint2` 4-tryte 特例、`sizeof(int)=9`。
- 前端/BIGLIT：`expr_const64`、case/enum 的 64-bit CValue、数组尺寸
  的 int 通道（0.1.39 已守 3^14 + 逐维乘积）。

## 4. 中性和进制无关的目标架构

建议把「目标描述」从后端代码里抽出来，形成显式 `TargetInfo`：

```c
struct TargetInfo {
    int radix;              /* 2 / 3 / mixed */
    int word_bits_trits;    /* 目标字宽（trit 或 bit） */
    int addr_unit;          /* 地址单位：tryte / byte */
    int unit_bits_trits;    /* tryte=5 trit / byte=8 bit */
    int unit_per_word;      /* 9 / 8 */
    int trit_bit_order;     /* little-endian trit/bit 顺序 */
    int char_bits;          /* 8 / 5 */
    int ptr_size, int_size, long_size, ...
    int (*align_of)(CType*);
    int (*size_of)(CType*);
    int (*bitfield_layout)(...);   /* 二进制 bit / 三进制 trit 策略 */
    int (*load_store)(...);        /* RMW/符号扩展 */
    int (*abi_call)(...);          /* 寄存器/栈/sret/varargs */
    int (*object_write)(...);      /* ELF / TRV1 */
};
```

配套原则：

1. **常量值域跟目标字走**：通用层不要用 64-bit `CValue` 承载目标字；
   用目标字宽或任意精度，并在目标层做范围/符号检查。
2. **布局回调**：`sizeof/align/offsetof/bitfield` 由目标策略决定，
   通用层不出现 byte/bit 常量。
3. **语义域显式**：二进制位域与三进制字段是**不同类型域**，运算符、
   值域、掩码、符号扩展由类型决定；禁止同一 `unsigned a:N` 在不同
   进制下静默改变含义。
4. **ABI 回调**：参数寄存器数、栈槽宽度、sret、varargs、对齐由目标
   描述提供；不在 tccgen 里写死 8/16/64。
5. **对象/链接抽象**：ELF 与 TRV 通过统一 writer 接口；重定位种类、
   符号表、分段策略属于目标/格式层。
6. **混合进制**：允许一个目标同时有 binary view（octet/bitfield）与
   ternary native domain，但必须显式类型/标志/转换，不做隐式走私。

## 5. 路线图

| 优先级 | 任务 | 验收 |
|---|---|---|
| P0 | 补上游不变量：nocode 下不登记重定位（已完成） | deadcode 5/5；ABI/L2_tcc/H1 全绿 |
| P1 | 抽 `TargetInfo`：字宽/地址单位/对齐/字符位宽 | 无行为变化，差分恒等 |
| P2 | 常量模型：目标字宽/任意精度，替换 `CValue` 64-bit 假设 | 45-trit case/enum/数组常量统一 |
| P3 | 布局/位域策略：binary bitfield 与 ternary field 分域 | T4 设计评审 + ABI 表 |
| P4 | 对象/链接 writer 接口 | ELF/TRV 双实现 |
| P5 | 方言类型：`_TritInt(N)`/binary view 显式化 | 新语法/ABI/TDD |

## 6. 栈 ABI（0.1.44 根修）

- **TriRV ABI**：栈基址 262144，向高地址增长；trirv_cc 序言
  `sp += framesize`，s0 = 旧 sp + 18，局部正偏移。
- **tri-gen 偏离**：照搬 RISC-V 的向下栈（`sp -= d`，s0=旧 sp，
  局部负偏移）；小帧落到数据区侥幸工作，1M 局部数组直接下溢到
  3^45 附近（exit 135）。
- **修复**：tri-gen 改为向上栈——保存槽 [S,S+18)，s0=S+d+18，
  局部负偏移落在 [S+18,S+d)；epilog `sp=s0-(d+18)` 恢复；
  调用参数块改为 [S,S+block)、sp+=block、t6=S；补丁/参数偏移
  支持有符号 sp 相对量。数据区顶 >262144 在 link 层拒绝
  （避免与栈基址重叠）。
- **分类**：TCC 上游/RISC-V 架构假设向下栈；TriRV ABI 向上栈。
  这是**兼容/适配问题**，不是三进制本身；中性目标描述应把
  `stack_grows_up` / `stack_base` 作为 TargetInfo 字段。
- TDD：`trirv_tcc_array_size.py` 12/12（1024/1M/3^14 运行，
  超界/2^31/2^63/2^64/3^45−1/负值/多维乘积拒绝，全局 300k 拒绝）。

## 7. 类按值语义（0.1.42）

- C 签名 `struct T p` 的按值复制不调用用户 copy ctor，也没有参数作用域
  dtor；探针 `take(T a)` 5 vs clang 50。
- **0.1.42 守卫**：类值形参的类型含用户拷贝构造或析构 → Python/C sema
  显式 `E0` 拒绝；普通类按值、普通 `T b=a` 拷贝初始化不受影响。
- **exact support 设计**（后续）：callee 形参改指针
  `struct T *__arg_p`，函数体建局部 `struct T p;`，按用户 copy ctor
  或结构赋值初始化，并在所有出口调用 `T_dtor(&p)`；调用侧传地址；
  原型/vtable 函数指针类型同步。**不采用 self-copy**（`T_ctor_copy(&p,&p)`）
  因为对地址/身份敏感的 copy ctor 不精确。

## 8. 当前结论

- 死代码 bug：**适配层不变量丢失，已根修**；不是 TCC 架构缺陷，不是
  三进制不可支持。
- 架构现状：**不是进制中立**；目标后端硬编码合理，通用层二值假设
  需要 `TargetInfo`/值模型/布局策略逐步抽离。
- 混合进制：**可以支持，但必须显式分域**；C 位域走二进制兼容层，
  三进制字段走新类型，二者不共享隐式语义。
