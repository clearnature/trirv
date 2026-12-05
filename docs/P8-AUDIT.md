# P8 复核：自有 ELF psABI/loader 与 C23/libc 剩余清单（2026-12-04；§3 于 2026-12-05 更新）

## 1. 结论（一页）

| 项 | 状态 | 证据 |
|---|---|---|
| TriRV 自有 ELF64 ET_REL writer | **闭环** | `tests/trirv_tcc_elfobj.py` PASS；`trirv_tcc_writer.py` PASS |
| TriRV ELF64 ET_REL reader/linker | **闭环** | 两对象链接执行 exit 49；`.o`/`.trvo` 可混合链接 |
| 自有 psABI 结构合法性 | **通过结构检查** | `llvm-readelf` 识别 ELF64/REL/RISC-V(243)/节/symtab/rela |
| ET_EXEC + VM 直接 ELF loader | **未实现，非主线目标** | VM 仅加载 TRV1/TRV2；`.elf` 是检查镜像 |
| 外部 GNU ld/loader 互操作 | **非目标** | e_machine 未注册、reloc type 自定义（readelf 显示 Unknown） |
| C11/C23 目标集（tri-tcc 第二列） | **32/32 PASS** | `tools/c11_c23_probe.py --strict` |
| C11/C23 目标集（trirv_cc 主线） | **31 PASS / 0 FAIL / 1 XFAIL**（2026-12-05；此前 1/15 正例、0/3 反例） | `tests/trirv_c11_c23_cc.py`；见 §3.2 |
| c-testsuite | **196 PASS + 24 精确分类 / 0 unexpected** | `tests/c_testsuite_expectations.json` |
| guest libc/ABI 基础 | **通过现有门禁** | musl 48/48、crt 29/29、real musl 11/11、guest ABI 11/11 |

P8 的“复核”结论：**自有 ELF 对象/链接闭环与 tri-tcc C23 目标集已收；
ET_EXEC/VM ELF loader、外部 GNU 互操作、trirv_cc C23 与 libc 剩余项
是明确的后续/非目标清单，不是未审计的黑洞。**

## 2. 自有 ELF psABI / loader

### 2.1 已闭环

```bash
python3 tests/trirv_tcc_elfobj.py     # ELF ET_REL 对象 + reader/linker
python3 tests/trirv_tcc_writer.py     # TRV1 与 ELF 同源双 writer
```

- `-c -o X.o` 无 `main` 也可生成 ET_REL；
- `.text/.rodata/.data/.bss/.symtab/.strtab/.shstrtab/.rela.*` 齐全；
- 两个 `.o` 经 `tri-tcc a.o b.o` 链接后 VM 执行 exit 49；
- `.text` 与 TRV 指令体逐字节一致（writer 契约）。

`llvm-readelf -h -S -s -r` 实测（`tmp/p8/a.o`）：

```
Type: REL (Relocatable file)   Machine: RISC-V   （e_machine=243 占位）
.text PROGBITS AX align4; .data WA; .symtab/.strtab/.shstrtab;
.rela.text 1 entry，Type=Unknown（TriRV 自定义 reloc）
```

### 2.2 未实现 / 非目标

- **ET_EXEC + VM 直接加载 ELF**：VM 只认 `TRV1`/`TRV2`；`.elf`
  当前是 ET_REL 检查/后续 loader 产物，不是执行格式。
  原因：TriRV 自有 psABI 尚未注册 e_machine/reloc；先把 ET_REL +
  本链接器（输出 TRV1）作为执行闭环，避免同时冻结两套可执行格式。
- **外部 GNU ET_REL 互操作**：GNU `ld` 不认识 e_machine=243 与
  custom reloc；`readelf` 显示 `Unknown` 是未注册 ABI 的预期行为。
  该能力需外部标准注册/工具链支持，单仓库不能单方面完成，列为非目标。
- **自有 loader 若要做**：入口应是“自有 ELF ET_EXEC → TRV1 映射”
  的 host 工具，或 VM 增加 ELF program-header 加载器；需先冻结
  e_machine/reloc/段权限，当前不阻塞主线。

## 3. C23 清单

### 3.1 tri-tcc 第二列（目标集）

```bash
python3 tools/c11_c23_probe.py --strict
# C11/C23 目标集（tri-tcc）: 32 PASS / 0 FAIL
```

语料 `tests/corpus/c11_c23/`：22 正例 + 10 拒绝（2026-12-05 由 15+3 扩充：
前向声明/块作用域 typedef/块内类型定义/枚举常量表达式、C23 预处理指令
`#elifdef`/`#elifndef`/`__VA_OPT__`/宏展开的 `#include`、`restrict`/`_Noreturn`/
`__typeof__`，以及 `#error`/未知指令/`#embed`/标签冲突/不完整类型/重定义/
出作用域 typedef 的拒绝）。同一批语料两列共跑——**门禁标签从此带编译器名**。

已覆盖：`_Static_assert`、`_Generic`、`_Alignas/_Alignof`、匿名
struct/union、灵活数组成员、指定初始化、复合字面量、`typeof`、
`typeof_unqual`、`nullptr`、数字分隔符、二进制字面量、C23 关键字、
`_BitInt(N≤64)`。

显式拒绝（按契约）：`_Complex`（tri-tcc）、`_BitInt(N>64)`、
`_Alignas` 降低对齐。C23 自举仍是独立实验档（`-std=c23`），不混入
当前固定点基线。

**tri-tcc 侧已定位缺陷（2026-12-05，三列差分同源探针；未修）**：带负数的
有符号 `_BitInt` **全局**初始化错编——`_BitInt(4) g = -7;` 读回 −4、
`_BitInt(4) g = 9;` 读回 −4、`_BitInt(3) a[3] = -4` 读回 −1（clang 与
trirv_cc 逐值一致）。无符号与正值正确。属 tinycc 列，另行处理。

### 3.2 trirv_cc 主线（2026-12-05 实现；共享语料 31 PASS / 0 FAIL / 1 XFAIL）

2026-12-04 实测主线 1/15 正例、0/3 反例（`_Static_assert` 按普通调用链接失败、
`_Generic`/`_Alignas`/`typeof`/`constexpr`/`[[…]]` 解析失败、`_Complex` 被静默
接受等）。2026-12-05 按用户指令「trirv_cc 支持 C23，立刻实现」在 `cc/trirv_cc.c`
落地，与 tri-tcc 共用 `tests/corpus/c11_c23/` 语料：

```bash
python3 tests/trirv_c11_c23_cc.py
# C11/C23 目标集（trirv_cc 主线）: 31 PASS / 0 FAIL / 1 XFAIL（已知缺口，不计入 PASS）
```

编译器之间的期望差异在 `expectations.json` 的 `trirv_cc` 对象里**显式登记**
（tri-tcc runner 忽略该字段），不靠隐式豁免。

| 特性 | trirv_cc 主线现状 |
|---|---|
| `_Static_assert`（带/不带消息） | 支持 |
| `_Generic` | 支持；整型变体是**不同类型**（`short`/`long`/`long long`/`unsigned…`），控制表达式做左值转换与数组/函数退化，重复 `default` 拒绝 |
| `_Alignas` / `_Alignof` | 支持：全局、成员、局部 static、抽象数组类型；规则同 tri-tcc（成员槽对齐与 N 取 lcm，降对齐拒绝）。**非 static 局部**拒绝（无栈重对齐，诚实报错） |
| `union` 类型、匿名 struct/union 成员、柔性数组成员 | 支持（此前全文连 `union` 关键字都没有） |
| 指定初始化器（`.x=`、`[i]=`、链式 `.a.b=`、顺延、覆盖、合并） | 支持，解析期脱糖为位置列表；语义对照宿主 clang |
| 复合字面量（数组/标量/struct；`static`/`constexpr` 限定按语法接受） | 支持 |
| `typeof` / `typeof_unqual` / `__typeof__` | 支持 |
| `nullptr`、`bool/true/false`、`static_assert`、`alignof/alignas`、`thread_local`（≡ static） | 支持（不依赖头文件的内建等价物） |
| 数字分隔符 `1'000`、二进制字面量 `0b1010` | 支持 |
| `auto`（类型推断） | 支持：逐声明符推导、数组/函数退化、同一声明须一致；文件作用域与 typedef 中拒绝 |
| `constexpr` 对象 | 支持：值表（可依赖 constexpr/枚举常量）、只读（赋值拒绝）、可用于数组维度与静态初值 |
| `[[attribute]]` | 语法上接受并跳过（maybe_unused/nodiscard/deprecated/fallthrough/noreturn/likely…）；影响布局的 `packed`/`aligned`/`vector_size` 拒绝 |
| `_BitInt(N)` | **N=1..64 支持**（C23；对象存原始位型，载入还原符号；两个位精度操作数运算按位宽回绕，与标准整型混合按 int）。N>64 拒绝（ADR-43），N≤0、有符号 N<2、非常量宽度拒绝 |
| 标签与作用域（C89 起的基本面，改动前即缺） | 支持：`struct S;` 前向声明、块内类型定义、**单一标签命名空间**（`struct T`/`union T`/`enum T` 同名报错）、重定义诊断、块内标签遮蔽外层（类型串带唯一名）、**块作用域 typedef**（可遮蔽、出块不可见）、枚举值为整型常量表达式、不完整类型当完整类型用/`sizeof`/成员一律诊断 |
| 预处理指令 | `#error` 生效（此前**静默忽略**）；未知指令/`#embed`/`#include_next` 诊断（此前静默忽略）；`#elifdef`/`#elifndef`（C23；此前落到 `#else` 取错值）；`__VA_OPT__`；`#include` 操作数经宏展开；`#line`；`#warning` 打印；`__has_include`/`__has_c_attribute`/`__has_builtin`/`__has_attribute`；`__STDC_VERSION__=202311L` 等标准宏；数组维度可为常量表达式 |
| `restrict`/`__restrict`/`__restrict__`、`_Noreturn` | 语法接受（无相应优化） |

**XFAIL / 明确缺口（Zero Silent Miscompile：全部有诊断，不静默）**

| 缺口 | 现状 |
|---|---|
| 浮点后端 | **无**：`float`/`double` 的运算是 45-trit **整数**运算（`(double)1/2` 得 0），`sizeof` 为 9。浮点字面量 `1.5`/`1e5`/`.5` 解析期报错并指明原因；语料 `14_c23_keywords.c`（`auto x = 1.5`）即 XFAIL。TF45 浮点在 tri-tcc；trirv_cc 的 P5 `_Complex` 建立在该整数模型上，接浮点后端时须重做 |
| `_Atomic` | 拒绝（单线程 VM，无内存序模型；路线 B 非目标） |
| 位域 | 拒绝（成员是 9-tryte 槽；ADR-43），消息指向 `_BitInt(N)`/int 成员 |
| 宽/UTF 字符串 `L"…"`/`u"…"`/`U"…"`/`u8"…"`、标识符里的通用字符名 | 拒绝并说明原因（无宽字符运行时） |
| `enum E : T`（C23 固定底层类型）、`#embed` | 拒绝 |
| `_Alignas` 非 static 局部 | 拒绝（需运行期栈重对齐，待评估） |
| `typeof(_Alignas 对象)` | 拒绝（对齐不在类型串里） |
| `__LINE__`/`__FILE__` | 未内建；`#line` 只影响诊断行号 |

自举约束（本次实测，供后续扩特性参考）：自举编译器的堆开销与自身源码体积
成正比，guest 堆上限 67,043,328 tryte。改动前基线自编译「解析末 53.5M → 代码
生成通过」；本次新增 ~13% 源码后一度在代码生成阶段 OOM（`[trirv libc] out of
memory`，exit 134）。已在编译器内收回：token 数组词法后收缩到实际长度、预处理
文本词法后即释放、类型串按实际长度分配。**加功能时若 L3 报 exit 134，先看堆。**

## 4. libc 剩余清单

c-testsuite 5c727565（220 例）：

- 196 PASS；
- 24 精确分类（0 unexpected）：
  - `target_model_diff` 7：三值位运算/移位目标模型差异；
  - `honest_reject` 2：诚实拒绝；
  - `libc_gap` 10：浮点 printf/数学、FILE 读写、wchar 等；
  - `host_abi_assumption` 5：宿主 ABI 假设。

已通过的大型 libc/ABI 面：musl+busybox 48/48、crt0+musl 29/29、
真 musl 源码 11/11、musl string 7/7、guest ABI（setjmp/va_list/
malloc/qsort/include）11/11、read8/fread8 二进制读。

`libc_gap` 的 10 例是后续清单，不代表编译器/ABI 回归；逐例状态以
`tests/c_testsuite_expectations.json` 为准（runner：
`tools/c99_corpus.py`，门禁：`tests/trirv_c99_corpus.py`）。

## 5. P8 退出判定

- **已完成**：自有 ELF ET_REL psABI 结构 + reader/linker 闭环；
  C11/C23 目标集两列共跑（tri-tcc 32/32；trirv_cc 主线 31 PASS / 0 FAIL /
  1 XFAIL，2026-12-05）；libc 24 分类清单入档。
- **非目标（不阻塞）**：外部 GNU ELF ld/loader 互操作；ET_EXEC 直接
  VM 加载；`_Atomic` 全语义；`libc_gap` 中涉及宿主 ABI/浮点 printf/wchar
  的用例。
- **可选后续**：ET_EXEC loader 单独立项；trirv_cc 浮点后端（XFAIL 的唯一
  来源，同时决定 P5 `_Complex` 的重做）；`_Alignas` 非 static 局部；
  按 `tests/c_testsuite_expectations.json` 收缩 libc 分类。

复现：

```bash
python3 tests/trirv_tcc_elfobj.py
python3 tests/trirv_tcc_writer.py
python3 tools/c11_c23_probe.py --strict       # tri-tcc 列
python3 tests/trirv_c11_c23_cc.py            # trirv_cc 主线（XFAIL 分列）
python3 tests/trirv_c99_corpus.py
python3 tests/run_all_tests.py --jobs 4     # 165+ 套
```
