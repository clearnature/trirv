# M4：CType → Type* 映射方案与第一步指令

状态：**已批准**（2026-12-14 用户裁决）。基线普查取自只读盘点（`5fe25c1`）；§五末附 W1a 拆枚举撞车的具体重构指令。行号与计数取自 `5fe25c1`。
计数工具：[`tools/cpp_ctype_census.py`](../tools/cpp_ctype_census.py)（本批新增，M4 的进度尺）。
并行纪律见 [`M3-M4-PARALLEL.md`](M3-M4-PARALLEL.md)，IR 契约见 [`arch/typed-hir.md`](arch/typed-hir.md)。

## 一、结论

**可行，而且比蓝图立项目时估的更机械。** 三条依据：

1. **类型层是一个窄门面。** 7 种类型、12 个函数、5 条不变式（`cpp_types.c`，176 行）。
   42 个文件都只通过它和类型打交道，没有第二套类型逻辑。
2. **共享 ADT 已备齐对应物。** 整数、字符、布尔、空类型、指针、限定符都有公开构造子；
   引用与类元数据有 M1 预留的 API。两个库的外部符号零冲突（`type.c` + `arena.c` 59 个，
   `cpp/c` 193 个）。
3. **所有权不用改。** `cpp/c` 全目录只有 4 处 `free`，没有一处释放类型；`ctype_copy` 的 14 处调用
   可以直接退化成恒等。

要先拆的一颗雷：**枚举名撞车**。`CTypeKind` 的 `TY_VOID / TY_INT / TY_CHAR / TY_BOOL / TY_PTR`
与 `type.h` 的 `TypeKind` 同名不同值，两个头文件进同一个编译单元就编不过。所以不能直接接 ADT，
第一步是改名并把表示私有化。

起点闸门是绿的：Golden 回归在当前树 **130 条，20 PASS / 0 FAIL**（`tests/routeb_golden.py`，
2026-12-14 实跑）：77 条正例的降级 C 文本 SHA256 逐条恒等、退出码一致，53 条反例的拒绝码与诊断类别一致。

## 二、现状盘点

### 2.1 站点普查（`python3 tools/cpp_ctype_census.py --by-file`）

| 类 | 内容 | 小计 |
|---|---|---|
| A 构造 | `ctype_int` 31、`ctype_class` 20、`ctype_ref` 9、`ctype_ptr` 9、`ctype_char` 7、`ctype_bool` 4、`ctype_void` 2 | **82** |
| B 投影与比较 | `type_name` 16、`ctype_copy` 14、`ctype_equal` 6、`ctype_kind_name` 1 | **37** |
| C 种类常量 | `TY_REF` 64、`TY_CLASS` 55、`TY_PTR` 43、`TY_INT` 16、`TY_CHAR` 14、`TY_BOOL` 9、`TY_VOID` 8 | **209** |
| D 字段直取 | `->kind` 189、`->name` 86、`->pointee` 84、`->is_const` 29 | **388** |
| E 类型标记 | 类型名 `CType` 出现处（声明、形参、返回值） | **263** |
| 合计 | 分布在 51 个文件中的 42 个 | **979** |

计数重的文件：`cpp_types.c` 126、`cpp_sema_expr.c` 96、`cpp_sema_call.c` 87、`cpp_sema_op.c` 63、
`cpp_sema_stmt.c` 59、`cpp_lower_call.c` 44、`cpp_sema_find.c` 44。

口径说明：只数代码，不数注释；只扫 `cpp/c` 顶层（`port*` 是三列编译的头文件垫片）。
D 类是启发式（基表达式是本函数里声明的 `CType` 变量，或 `CType` 成员链），用两个只属于 `CType` 的
字段校准过：`->pointee` 数出 84，与不限变量的全量精确计数相同；`->is_const` 数出 29，全量 32。
这把尺子的用法是同一口径前后对比，不当作精确的语义计数。

蓝图立项目时写的是「150 处 `CType` 调用与 178 处字段访问」。现在的对应数是调用 119（A + B）、
字段访问 388。字段访问是主体。

### 2.2 类型层本体（`cpp/c/cpp_types.h`、`cpp_types.c`）

7 种：`TY_VOID / INT / CHAR / BOOL / CLASS / REF / PTR`。结构是四个字段：`kind`、`is_const`、
`pointee`、`name`。不变式在构造层强制，违反即 `abort`：

| 编号 | 不变式 |
|---|---|
| I1 | 引用的引用不可表达 |
| I2 | `const void` 不可表达 |
| I3 | 匿名类不可表达 |
| I4 | 引用的 const 派生自被引用方，不能单独设置 |
| I5 | kind 投影只发生在边界层（`type_name`） |

**C++ 子集没有浮点类型。** 稿子里「把 bool / int / float 映射到 `type.h`」里的 float 今天
不存在映射对象；要等 C++ 侧引入浮点，届时走 RFC。

### 2.3 构建与三列

`tricpp` 由 `cpp/c/*.c` 多文件构建（`tests/_build_cache.py`，`-std=gnu11`）。三列：宿主、tri-tcc
（`-D__TRIRV__=1` 等由构建脚本显式传入，`tests/selfhost_l2_tcc.py`）、trirv_cc（L1 编译、L2 自译）。
`type.c` 与 `arena.c` 在 M1 收官时已三列编译全绿。

## 三、映射表

| `CType` 构造 | 现状语义 | 共享 ADT 上的落点 | 备注 |
|---|---|---|---|
| `ctype_int(c)` / `ctype_char(c)` / `ctype_bool(c)` | 基本类型加 const 标志 | `type_basic(TY_INT / TY_CHAR / TY_BOOL)`，带 const 时再 `type_qualified(…, TQ_CONST)` | 顶层限定驻留成独立类型 |
| `ctype_void()` | void，无 const | `type_basic(TY_VOID)` | ADT 允许带限定的 void；I2 由门面保持 |
| `ctype_class(name, c)` | 类，名字可含 `::` | `type_struct_incomplete(ctx, name, 0)` 按标签驻留，再加限定 | 布局与成员仍在 sema 的 `ClassInfo`，见 §七-4 |
| `ctype_ref(p)` | 引用，const 派生自 `p` | `type_ref(ctx, p, 0)` | M5 预留 API，见 §七-1 |
| `ctype_ptr(p)` | 指向 `p` 的指针 | `type_ptr(ctx, p, 0)` | 被指方的限定随 `p` 走 |

ADT 里没有同名种类的两个 C++ 概念：类（55 处 `TY_CLASS`）与引用（64 处 `TY_REF`）。它们的判定
换成 `type_kind(t) == TY_STRUCT`（或标成类之后用 `type_is_class`）与 `type_is_ref(t)`。

## 四、语义差异与处理

| 差异 | `CType` | `Type*` | 处理 |
|---|---|---|---|
| 相等 | `ctype_equal`：按 kind、const、名字、被指方递归比较 | 同一 `TypeCtx` 内同构类型驻留成同一指针 | `ctype_equal(a, b)` 退化为 `a == b`。6 处调用可删 |
| const 的位置 | 每个节点一个 `is_const` 字段 | 限定符 `type_quals`，取值 `TQ_CONST / VOLATILE / RESTRICT` | 读 const 走门面的 `ctype_is_const`。ADT 没有公开的 `type_is_const`，见 §七-2 |
| 所有权 | 构造时 `calloc`，`ctype_copy` 深拷贝，从不释放 | 归 `TypeCtx`，整池回收 | `ctype_copy` 退化为恒等。14 处调用可删 |
| 类的身份 | 名字字符串 | `TypeCtx` 内按标签驻留 | 同名即同指针，语义不变 |
| 不可表达的组合 | 构造层 `abort` | ADT 更宽，表达得了 | 门面保留 5 条不变式，非法组合仍在门面 `abort` |
| 拼写投影 | `type_name` 返回类名或基本类型名 | 不经字符串桥接 | 门面自己按 `type_kind` 与结构标签拼，不调 `type_to_string` |

拼写必须逐字节不变：降级 C 文本与 Golden 恒等是 M4 的退出闸门，`l_type_c`（`cpp_lower_emit.c:82`）
和它的 13 处调用一个字节都不能动。

## 五、步骤与验收

每步一批本地提交，每批过 Golden 130、三列编译、L1 / L1′ / L2；普查数只降不升。

| 步 | 做什么 | 为什么单独成步 | 普查读数 |
|---|---|---|---|
| **W1a 改名与私有化** | `CTypeKind` 的 7 个记号换成私有前缀；`CType` 定义收进 `cpp_types.c`，对外是不透明句柄；字段读取改走 4 个访问函数（实现仍是读字段） | 拆掉枚举撞车，并把 388 处字段直取从 42 个文件收口到一个文件。此后换底只动 `cpp_types.c` | D 类 388 → 0；C 类换成新前缀，计数不变 |
| **W1b 换底** | `cpp_types.c` 的实现换成 `Type*`：`typedef Type CType;`；构造走 ADT；`ctype_copy` 变恒等、`ctype_equal` 变 `==`；三个构建列加进 `type.c`、`arena.c` | 一步换掉类型系统本体，但只碰一个文件 | A、B 不变（仍是门面调用）；表示已是共享 ADT |
| **W2 判定下沉** | 209 处种类常量与访问函数的调用点改用 ADT 判定（`type_kind`、`type_is_ref`、`type_quals`、`type_base`、结构标签） | 让 C++ 前端直接说 ADT 的语言 | C 类 209 → 0；A、B 按实际保留量下降 |
| **W3 门面瘦身** | 删 `ctype_copy`、`ctype_equal`、`ctype_kind_name`；保留构造函数与 `type_name`（C 文本拼写） | 门面只剩「C++ 不变式 + 拼写」两件事 | B 类降到只剩 `type_name` |
| **W4 收尾** | `cpp/src` 退役；蓝图、`M4-pending`、账本落账；冷缓存全量 | —— | —— |

W1b 完成时，蓝图 M4 退出闸门的实质已经满足：类型表示是共享 ADT，降级 C 文本与 Golden 恒等。
W2 与 W3 是把前端里残留的私有词汇（7 种类的视图）清掉，让 C++ 前端直接用 ADT 的判定说话。

W4 的依赖面见 [`M4-W4-PREASSESS.md`](M4-W4-PREASSESS.md)：真正的阻塞不是两个工具脚本，而是
`cpp/transpiler.py` 作为 C 移植的字节恒等 oracle 被 `lower_diff` / `cpp_cport_lower` 门禁使用。
退役顺序固定为「先冻结 oracle 输出 → X1–X2 由 IR 直出接替 → 最后删目录单独成批」；`cpp/src`
在 X1 前保持冻结。Golden 流程里的 PyVM 是跑 `.trv` 的 Python 虚拟机，不是 Python 前端，不受影响。

**蓝图 M4 的退出闸门不变**：130 条降级 C 文本与 Golden 逐字节恒等；L1 / L2 自译全绿。

### 5.1 第一步重构指令：W1a（拆枚举撞车 + 私有化 `CType`）

本节是 2026-12-14 批准下发给 M4 探路线的第一步可执行指令。**领地硬约束**：本步只改 `cpp/c/` 与
`tests/`（如需要），**不碰 `cc/` 任何文件**，不引入 `type.h`。

1. **改名拆枚举撞车（`cpp/c/cpp_types.h`）**：将 `CTypeKind` 的 7 个枚举常量统一改为私有前缀
   `CTY_*`：
   - `TY_VOID` → `CTY_VOID`
   - `TY_INT` → `CTY_INT`
   - `TY_CHAR` → `CTY_CHAR`
   - `TY_BOOL` → `CTY_BOOL`
   - `TY_CLASS` → `CTY_CLASS`
   - `TY_REF` → `CTY_REF`
   - `TY_PTR` → `CTY_PTR`
   全 `cpp/c/` 209 处同步替换；改完 `grep -rn '\bTY_' cpp/c/`（除 `port*`）应为 0 命中。
2. **私有化 `struct CType`（`cpp/c/cpp_types.h` + `cpp_types.c`）**：
   - `cpp_types.h` 只保留前向声明 `typedef struct CType CType;`（不暴露结构体定义）；
   - `struct CType` 结构体本体迁入 `cpp_types.c`；
   - 在 `cpp_types.h` 公布只读访问器（实现在 `cpp_types.c`，按 `docs/CODING-STYLE.md` 命名与格式）：
     - `CTypeKind ctype_kind(const CType *t);`
     - `int ctype_is_const(const CType *t);`
     - `const CType *ctype_pointee(const CType *t);`（若现有调用点要非 const，给 `CType *ctype_pointee(CType *t);`）
     - `const char *ctype_name(const CType *t);`（与已有的 `type_name` 区分：本函数返回类原始名 `t->name`，不投影拼写）
   - 若 `cpp/c` 中存在写字段点（`t->is_const = ...` 等），先普查全部左值写点，能改为构造调用则改，否则只留显式受控 setter，记入 W1a 提交说明。
3. **收口 388 处字段直取**：把 `cpp/c` 其余 41 个文件里全部 `->kind` / `->name` / `->pointee` / `->is_const`
   （基表达式为 `CType *`）替换成上述 4 个访问器调用。
4. **同步按 `docs/CODING-STYLE.md` 清理 `cpp/c` 的扩展**：顺手把 `cpp/c` 内的 3 处
   `__attribute__((noreturn))`（`cpp_sema.h:80`、`cpp_lower.h:71`、`cpp_types.h:38`）改为 ISO 标准
   `_Noreturn`（trirv_cc 与 tri-tcc 均已识别）。
5. **退出验收（全绿才算 W1a 完成）**：
   - `python3 tools/cpp_ctype_census.py`：D 类（字段直取）`388 → 0`（仅 `cpp_types.c` 内部合法访问，不暴露到外部文件）；
   - `tests/routeb_golden.py`：130 条（77 正例 SHA256 恒等 + 53 反例拒绝一致）20 PASS / 0 FAIL；
   - 宿主严格编译（`-std=c23 -pedantic -Wall -Wextra -Werror` 或既有构建脚本零警告）；
   - 三列编译与自译（L1 / L1′ / L2 / `selfhost_l2_tcc.py`）全绿。


## 六、IR 直出试验轨

蓝图把「直出 Typed-HIR」划给 M5。并行期把它作为 M4 的**试验轨**提前探路，但不替代 M4 的退出闸门：
默认输出仍是 C 文本，Golden 守的还是它；试验轨用独立开关，判据比字节恒等更硬——**最终 `.trv`
逐字节相同**（同一条语料，C 文本路径与 IR 直出路径的产物对比）。

分级开闸按 Golden 语料实测量（`cpp/tests/*.cpp`，130 条：77 正例 + 53 反例）：

| 级 | 特征 | 正例 | 反例 | 试验轨的退出 |
|---|---|---|---|---|
| T0 | 无模板、继承、虚函数、异常 | 42 | 39 | IR 直出的 `.trv` 与 C 文本路径逐字节相同 |
| T1 | 继承 | 5 | 3 | 同上 |
| T1p | 模板（不含更高阶） | 7 | 4 | 同上 |
| T2 | 虚函数 | 6 | 3 | 同上 |
| T3 | 异常 | 17 | 4 | 先走既有 terminate 路径；非局部退出要新节点，走 RFC |

反例到不了后端，不进试验轨。合计正例 77。

试验轨的第一件事是量 IR 覆盖率：把 77 条正例的降级 C 走一遍 C 前端，统计 IR 节点与语句种类的
出现次数。它回答一个问题——按现有 C++ 子集，M4 需不需要为 C++ 语义新增 IR 节点。
[`arch/typed-hir.md`](arch/typed-hir.md) §六的推断是「除异常展开外不需要」，要靠这次实测证实。

## 七、风险与未决

1. **锁 L11 的口径**。24 个 C++ 预留 API 现在的约束是「`cc/cc.c` 里 0 个调用点」。W1b 用到
   `type_ref`（以及类标定）时，调用点在 `cpp/c`，锁扫不到，但「不得被生产路径调用」的本意会被绕过。
   W1b 同批要把锁的口径写清：C 编译器的生产路径仍 0 调用，C++ 前端的使用单独登记。
2. **缺公开的 `type_is_const`**。`type.c` 里的 `quals_has` 是内部函数。两条路：门面里用
   `type_quals` 现算，或走 RFC 给 ADT 加公开访问器。倾向前者（不改契约文件）。
3. **驻留需要上下文**。`Type*` 归一个 `TypeCtx`。`tricpp` 是一次成批的命令行程序，一个进程一个
   上下文即可；服务化驻留是 M5 的事（`M5-pending.md` 已登记 `type_ctx_free` 接入）。
4. **类的成员与布局不在类型里**。今天在 sema 的 `ClassInfo` 里，按名字字符串索引。要不要搬进
   `TypeStruct` 的字段表是 M5 的决定，M4 不动。
5. **三列链接**。给 `tricpp` 加进 `type.c`、`arena.c` 要在三个构建列都成立，尤其 trirv_cc
   列（先出 `.trvo` 再链接）。W1b 开工前先做一次三列最小探针。
6. **普查是启发式**。W1a 把字段直取清零之后，D 类的误差不再影响读数；在此之前以 `->pointee` 的
   精确值做校准。

## 八、验证状态

**已验证（M4-03，2026-12-14，`tools/three_col_module_probe.py`）**：把 `cc/type.c` +
`cc/arena.c` 链进 `tricpp`，三列全部 build + 自检通过：

| 列 | 构建 | `--version` | `selftest-types` |
|---|---|---|---|
| 宿主（gcc，45 个编译单元独立编译后链接） | PASS | PASS | 7/0 PASS |
| `trirv_cc`（amalgam + 两个模块，链 libc/musl/rt） | PASS | PASS | 7/0 PASS |
| tri-tcc（源码列表 + 两个模块，`-I cc`） | PASS | PASS | 7/0 PASS |

结论：W1b 换底不需要新的构建魔法；`<stdckdint.h>` 的三个转发路径（`port_host` / `port` /
`port_tcc`）按列顺序生效，符号无冲突。S2 窗口只需把这一步固化进 `_build_cache.py` 的缓存键与
`selfhost_build.py` / `selfhost_l2_tcc.py` 的源码列表。

**仍未验证**（W1b 开工前）：

- `type_qualified` 对不完整结构体（类的落点）的行为；
- `type_ref` 与 `type_is_ref` 在 `cpp/c` 的引用不变式（I1、I4）下是否逐条成立；
- IR 覆盖率实测（§六）。
