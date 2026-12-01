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

| 优先级 | 任务 | 验收 | 状态 |
|---|---|---|---|
| P0 | 补上游不变量：nocode 下不登记重定位 | deadcode 5/5；ABI/L2_tcc/H1 全绿 | ✅ 0.1.41 |
| P1 | 抽 `TargetInfo`：字宽/地址单位/对齐/字符位宽 | 无行为变化，差分恒等 | ✅ 2026-12-01（见 §9） |
| P2 | 常量模型：目标字宽/任意精度，替换 `CValue` 64-bit 假设 | 45-trit case/enum/数组常量统一 | ✅ 2026-12-01（case/enum 45-trit 两列统一；见 §10。CValue 内部的 64-bit 槽仍由 BIGLIT 侧表承载） |
| P3 | 布局/位域策略：binary bitfield 与 ternary field 分域 | T4 设计评审 + ABI 表 | ✅ 2026-12-01（`docs/TRI-FIELD-ABI.md`；二进制位域仍按 T4 拒绝，三进制字段待 P5） |
| P4 | 对象/链接 writer 接口 | ELF/TRV 双实现 | ✅ 2026-12-01（`TriObjImage` + writer 接口；TRV1 逐字节不变，ELF64 ET_REL 产物；见 §11。ELF 非 VM 直载格式） |
| P5 | 方言类型：`_TritInt(N)`/binary view 显式化 | 新语法/ABI/TDD | ✅ 2026-12-01 v2：`_TritInt(N)` N∈[1,45]，mod 3^N + 符号，赋值/cast 窄化，指针/字段/数组/全局初值；binary view 由 octet API 显式承担（见 §12） |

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

## 9. P1 落地：TargetInfo（2026-12-01）

- `tinycc/tcc.h` 新增 `TargetInfo`：radix、word_trits、unit_trits、
  units_per_word、addr_unit_trits、char_trits/char_bits_view、
  ptr/short/int/long/llong/long_double 尺寸与对齐、
  `char_is_unsigned`、`stack_grows_up`、`stack_base`。
- `tri-gen.c`：
  - pass-1 宏 `TRI_RADIX/TRI_UNIT_TRITS/TRI_UNITS_PER_WORD/TRI_WORD_TRITS/
    TRI_ADDR_UNIT_TRITS/TRI_CHAR_TRITS/TRI_P20/TRI_UNIT_VALUES/TRI_WORD_MOD`
    成为单一来源；`PTR_SIZE/LDOUBLE_SIZE/MAX_ALIGN/XLEN` 全部派生；
  - pass-2 `tri_target` 描述符镜像同一组值，`tcc_target_info()` 查询；
  - 帧/参数块/拷贝/rodata/浮点常量/大偏移补码等处的 9/45/243/3^45
    改为宏或描述符值，行为不变；
  - 预定义宏新增 `__trirv_radix/word_trits/unit_trits/units_per_word/
    addr_unit_trits/char_trits`。
- CLI：`trirv-tcc -print-target-info` 输出 18 个字段；非 TriRV 目标
  输出 `radix=2`。
- TDD：`tests/trirv_tcc_targetinfo.py` 25 项（描述符 18 字段 + 6 个
  预定义宏 + guest sizeof/字宽探针）。
- 差分验收（P1 完成判据）：
  - L2 第二列：57 正例字节恒等 / 33 反例类码一致 / 0 FAIL；
  - ABI 28/28；H1 两次构建 **243561 B** 逐字节一致；L7 57/57；
  - full gate **121/121 PASS**（新增 targetinfo 套件）。
- 结论：P1 完成；P2–P5 未完成，阻塞点见 §5 表格，不得宣称整体
  进制中立已完成。

## 10. P2 落地：45-trit case/enum（2026-12-01）

- tri-tcc `case_t` 增加 `q1/q2`（45-trit raw）与 `b1/b2`（BIGLIT 端点标记）；
  `tri_case_expr` 统一取 raw；`case_cmp` 按 switch 类型做 45-trit
  有/无符号比较；range 合并用模 3^45 的 next；`gcase` 大端点经
  BIGLIT 侧表物化（`tri_vpush_case_raw`），小端点保留 `vpush64`。
- tri-tcc enum：`Sym.enum_big/enum_big_uns` 存 BIGLIT 索引/无符号位；
  正/负大值、隐式 `+1`、2^63..2^64−1 提升、成员类型选择全部走
  45-trit；`expr_const64` 不再处理 case/enum 大值。
- trirv_cc enum：两处解析器 `int em_val` → `tri_wide`（顶层与
  `parse_type`），枚举常量 45-trit 全精度；修掉旧的 32-bit 截断
  （`3^45−1` 旧 exit 82 是截断伪值，现 `(int)A` 与直接字面量一致 = 255）。
- TDD：
  - `trirv_tcc_case_biglit.py` **11/11**（两列 2^64/3^45−1/多 case
    排序/unsigned/合并/隐式 enum/负 enum/enum switch）；
  - `trirv_tcc_case_range.py` **5/5**（GNU range、负/混合 range、
    相邻合并、重复拒绝）；
  - `trirv_cc_case_const.py` **11/11**。
- 回归：L2 第二列 57/33、ABI 28/28、H1 243561B 双构建一致、
  L7 57/57、full gate **122/122 PASS**（热 59.9s；编译器变更后
  观测缓存失效的冷跑 281.7s 同样全绿）。
- 说明：`CValue` 仍只有 64-bit 槽，大值经 `VT_BIGLIT` 侧表承载；
  「45-trit 常量语义统一」已达成，但「CValue 全域 128-bit 化」
  未做，不宣称后者。

## 11. P4 落地：对象镜像 + 双 writer（2026-12-01）

- `tri-link.c` 抽出 `TriObjImage`（`inst[]` 指令流、`seg[]` 数据段、
  `main_addr`）与 `TriObjWriter` 接口；布局/补丁/reloc 回填留在
  镜像构建阶段，writer 只做序列化。
- writer 1 `tri_write_trv`：TRV1，格式与 0.1.44 逐字节一致
  （H1 243561 B 双构建；L2 57/33；L7 57/57）。
- writer 2 `tri_write_elf`：ELF64 `ET_REL`，`e_machine=243`
  （EM_RISCV 占位），7 个 section：`.text/.rodata/.data/.symtab/
  .strtab/.shstrtab`；`main` 为 GLOBAL|FUNC；`.text` 字节与 TRV
  指令体逐字节相同。
- 分派：输出名 `.o`/`.elf` → ELF，其余 → TRV（默认行为不变）。
- TDD：`tests/trirv_tcc_writer.py` 20 项（双编译、TRV magic/exit、
  ELF 头/段/symtab、`.text` 与 TRV 指令体恒等）。
- 边界：ELF 是检查/后续 loader 用对象，**不是** VM 直载格式；
  不宣称「ELF 可执行 TriRV 程序」。

## 12. P5 v2 落地：任意宽度 `_TritInt(N)`（2026-12-01）

- 新关键字 `_TritInt`（`tcctok.h`），`parse_btype` 解析
  `_TritInt ( 常量 )`，N∈[1,45]；类型用 `VT_TRITN`（bit28）+ 6 位
  宽域（N+8，避开 struct/enum/asm 的 1..6 值）编码，不新增 CType 字段。
- 语义：
  - 值域 mod 3^N；有符号默认（N-trit 半阈值），`unsigned _TritInt(N)`
    走无符号 mod；
  - 窄化发生在赋值/初始化/显式 cast（`gen_tritn_narrow`：REMU 3^N，
    有符号再按 `rem > (3^N-1)/2` 减 3^N，比较结果 0/1 无分支）；
  - 算术先按 int 提升，写回 `_TritInt` 时再窄化；
  - 指针/数组/结构体字段/函数参数与返回/全局初值均保留 N
    （`VT_STRUCT_MASK` 清理点与 `__tint2` 4-tryte 路径显式排除 tritN）。
- ABI：存储统一 **9 tryte**；字段打包到 `ceil(N/5)` 需要新的窄容器
  与逐 N 存取，列为后续优化，不影响值语义。
- TDD：`tests/trirv_tcc_tritint.py` **16/16**：sizeof、5/11/20/45
  回绕、负值、unsigned、11→5 转换、int 提升、指针、结构体字段、
  数组、全局初值、0/46 拒绝。
- binary view：继续走 octet 显式 API（`read8/write8/fread8`），
  不引入隐式二进制位域（T4 拒绝策略不变）。
- 回归：L2 57/33、ABI 28/28、H1 243561B、L7 57/57 全绿。
- 边界：`trirv_cc` 尚未实现 `_TritInt(N)` 方言（P5 是 TCC 第二列
  的中立化交付）；两列字节恒等待主路线跟进，不宣称。
