# ADR-44：路线 B 统一编译器渐进合流架构（`trirv_cc` + `tricpp`）

* **状态**：已采纳（Accepted，2026-12-05）
* **基线锚点**：主仓 `449962d`（全量门禁 `164/164 PASS`，201.8s；`trirv_cc` 自举
  `stage2 ≡ stage1` 逐字节恒等；`tri-tcc` 并行三代固定点 seed `nc_v30`
  （754,118 B / `b5b327e6…`）→ `2867bd60…`）
* **关联约束**：ADR-43（纯三进制主线，二进制兼容层出主线）；ADR-17（TRV1/TRV2 容器政策）；
  ADR-40（空洞 tryte 读审计）
* **配套文档**：`docs/ARCH-ROUTE-B-BLUEPRINT.md`（架构设计总纲：架构图、技术标准
  STD-TRV-ABI-01/LANG-02/SELFHOST-03/CANON-04、里程碑 M0–M6、四层测试金字塔）
* **落盘说明**：正文四项决策、四条红线、分步迁移表为用户 2026-12-05 拍板内容；
  「事实修正」节与附录中的实测数字为落盘前对照仓库逐条核验的结果，凡与拍板原文
  不同处以本文件为准，并在 §七 逐条列出。

## 〇、不变量（不是工作项）

以下各项在路线 B 期间**视为给定的固定不变量**，任何步骤不得改动，亦不作为本 ADR
的验收对象：

| 不变量 | 现状（实测） |
|---|---|
| TriRV ISA（45-trit 字、tryte 寻址、TC 压缩、LR/SC/AMO） | 已固定 |
| VM 执行语义（`vm/trirv_vm.c`；读路径 tryte `%243` 归一） | 已固定 |
| 纯三进制数据模型（ADR-43）：`char` = 1 tryte、标量/指针 = 9 tryte、TF45 | 已固定 |
| 容器格式：`trirv_cc` → **TRV2**（4 tryte/指令流）；`tri-tcc` → **TRV1**（32-bit 指令字，加载期 `decode_one` 解码） | 见 §六 现状说明；TRV1 的处置**待单独决策** |

**术语纪律**：本 ADR 及后续文档中「二进制」一词**仅**指 2^n 值域语义（`_BitInt`、
位域、`_BinBig`）。可执行文件一律称「产物 / 可执行文件 / `.trv`」，不得称「二进制」。

## 一、背景与实测依据

当前前端由两部分组成：

* `cc/trirv_cc.c`：7,133 行纯 C 单文件编译器。AST `Node` **未挂载 `Type*`**（仅
  `dtypes_adt` 一处平行数组）；代码生成有 37 处 `const char *ty` 形参与 15 处
  `strcmp(ty…)` 字符串分派；20 处「类型名字符串 ↔ Type ADT」桥接（`type_from_string`
  / `canon_type` / `decl_parse`）；53 处 `exit(1)`（遇错即退）；83 个文件作用域可变
  `static`；`eval_r` 单函数 797 行。
* `cpp/c/`：cfront 式 C++ 转译器，43 个 `.c` 共 9,388 行；类型系统 `CType` 仅 7 种
  kind（void/int/char/bool/class/ref/ptr），**无数组、无函数类型、无成员指针、无
  `long`/`short`/`unsigned`、无浮点**，类以 `char *name` 字符串标识；约 150 次 API
  调用 + 178 处直接字段访问。另有 `cpp/src/` Python 原型 6,289 行。

两套类型系统互不认识：`Type*`（`trirv_type.c`）装不下 C++（无引用、无类元数据挂点）；
`CType*` 连数组都表达不了。因此「直接一次性拆除 cfront 边界」在 Type 尚未表达
类/引用/虚表/异常时必然产生语义断层——只会把文本边界换成同形状的内存边界。

三列编译实测进一步证明：`trirv_cc` 对若干标准 C99 写法明确拒绝（见附录 A），
新代码惯用法必须在合入前过三列编译，否则会在 L1 自举阶段才暴露。

**全门禁下主编译器行覆盖（2026-12-05 首次测量，Apple clang 插桩，447 个 profile）**：

| 文件 | 行覆盖 | 分支覆盖 | 函数执行 |
|---|---|---|---|
| `trirv_cc.c` | 86.0%（5581 行，781 未执行） | 69.4% | 231 / 255 |
| `trirv_type.c` | **59.3%**（835 行，340 未执行） | **45.2%** | 38 / 59 |
| 合计 | 82.5% | 66.7% | 269 / 314 |

Type ADT——本应作为地基——恰是覆盖最低的部分。这是 Step 1/2 必须以 TDD 先行的
直接依据。

## 二、四项核心架构决策

| 决策项 | 拍板结论 | 架构与工程约束 |
|---|---|---|
| **1. 阶段 1 验收边界** | **`Type` ADT 统一 + Typed-HIR 仅在 C 侧落地，`tricpp` 暂留 cfront 边界** | 先扩充 `trirv_type.c` 并消除 `trirv_cc.c` 的字符串分派，建立 C 侧发射恒等闸门；待 `Type` 覆盖引用、类/虚表元数据后再迁移 `cpp/c/`，避免不可逆的大爆炸重写。 |
| **2. 差分基线第三列** | **冻结 `449962d` 的 77 正例 + 53 反例语料产物为 Golden 基线** | 固化 130 条 `.cpp` 语料的降级 C 文本 SHA256、VM 退出码及反例诊断类别码（`E0/N8/K1–K3/R1`）为只读 Golden；`cpp/src/` Python 原型退役为只读历史参考，停止双写维护。 |
| **3. `_BitInt` 与 `_BinBig`** | **移出路线 B 主线，严格遵守 ADR-43** | 统一编译器主线仅保留 `_BitInt(1..64)` 标量快路径，`N > 64` 维持编译期诚实拒绝；多肢二进制大数（`_BinBig`）不进入编译器中端 Pass。 |
| **4. 虚表初始化方式** | **采用 `create()` 内运行期惰性装配，不修改 `trirv_cc`** | 避开 `trirv_cc` 对「函数地址作全局初值」的 `UNSUPPORTED` 限制；零初始化静态虚表结构体并由 `create()` 首次调用填充函数指针，保持自举固定点零扰动。 |

## 三、四条不可逾越的工程红线

1. **禁止语法伪装宏**：严禁使用 `#define CLASS`、`#define VIRTUAL`、`#define FOREACH`
   等宏模拟 C++ 语法；结构体嵌入与虚表调用（`p->base.vptr->run(...)`）必须保持
   显式直白。
2. **毒化节点替代跨层 `setjmp`**：新编写的统一类型检查与 Typed-HIR Pass 统一返回
   静态错误占位节点（`kTypeError` / `kExprError`）实现错误恢复与多错误报告，禁止
   跨层使用 `setjmp`/`longjmp`。（事实注：既有 `cpp/c` 已于 0.1.17 退役 setjmp，
   改为 token 预扫描；本条对新代码是约束，对旧代码无需替换。）
3. **虚表仅用于多态扩展点**：仅在存在多实现变体的边界（IR Pass 管线、目标文件
   发射器、诊断器）使用首成员嵌入 + 显式 `vtable`；高频核心节点（Token、`Type`、
   `Symbol`、HIR 指令）保持扁平 `struct` + `enum` 标签联合体。
4. **自举约束优先于代码优雅（三列硬闸门）**：任何新文件或改动合入前，必须同时
   通过以下三列编译；若触发语言子集限制，一律修改新源码写法，**禁止为迎合编码
   风格去改动 `trirv_cc` 或 `tri-tcc` 破坏既有固定点**：
   * 列 1（宿主标准 C99）：`gcc -std=c99 -pedantic -Wall -Wextra -Werror`
   * 列 2（主路线自举）：`trirv_cc -I cpp/c/port -I cc`
   * 列 3（第二列参考）：`tri-tcc -I cpp/c/port`

   列 1 附加项：`-fsanitize=address,undefined`（ASan/UBSan 只能在宿主跑，是列 1
   的附加检查，不属三列之一）。

## 四、分步迁移表与差分闸门

每步退出闸门全绿方可进入下一步；任一闸门红即停，不得带病推进。

| 步骤 | 变更范围 | 具体交付物 | 退出闸门 |
|---|---|---|---|
| **Step 0** | 基线冻结与基础工具模块 | 1. 落库本 ADR；2. 生成并锁定 **130 条** Golden 清单（降级 C SHA256 + VM 运行退出码 + 反例诊断类别码）；3. 编写纯 C `Arena` 与基础设施头（按附录 A 改写柔性数组与虚表）；4. **补齐 e2e 表缺登记的 13 条语料**（见 §七-6） | 1. Golden 校验脚本 `130/130 PASS`；2. `Arena` 单测过三列编译 + 列 1 ASan；3. e2e 表 77 正 / 53 反与 strict oracle 口径一致 |
| **Step 1** | `cc/trirv_type.c` 语义容量扩充 | 在现有单链表结构驻留（`type_same`）基础上扩展：`TY_LVAL_REF`、`TY_RVAL_REF`、`TY_MEMPTR`、类/虚表元数据挂点（与字段位域偏移隔离，不污染纯类型等价性）。**TDD 先行**：每新增 kind 先写失败测试。 | 1. 现有 `trirv_type` 单元测试全绿；2. 新增引用/成员指针驻留与兼容性测试过三列编译；3. `trirv_type.c` 行覆盖 ≥ 90%、分支 ≥ 80%（基线 59.3% / 45.2%） |
| **Step 2** | AST `Node` 挂载 `Type*` 与类型规则收口 | 为 `trirv_cc` AST `Node` 补齐 `Type *type` 字段，收口 `usual_arith_conv` / `assign_conv` / `compatible`，逐步替换 `dtypes_adt` 平行数组，保留 `type_to_legacy_str()` 过渡垫片。 | 1. C 侧 `trirv_cc` 编译现有全部 C 测试套件与 `tri-tcc` 差分 0 分歧；2. L3 自举 `stage2 ≡ stage1` 逐字节恒等，堆峰值保持安全余量 |
| **Step 3** | 消除 `trirv_cc.c` 字符串分派 | 将代码生成阶段全部 37 处 `const char *ty` 形参与 15 处 `strcmp(ty…)` 替换为基于 `TypeKind` 枚举的 `switch` 分派；删除 `type_to_legacy_str()` 垫片。 | 1. 重构前后对全量 C 语料与 Golden 77 正例降级 C 产出的 `.trvo`/`.trv` 字节级校验一致；2. `164/164` 全量门禁 PASS |
| **Step 4** | 引入 C 侧 Typed-HIR 中端 | 在 `trirv_cc` 的 Typed AST 与 45-trit 寄存器后端之间插入 Typed-HIR 与 Pass 管线（运行期装配虚表），完成 C 路径闭环。 | 1. 启用 Typed-HIR 后，全量 C 测试集 + `trirv_cc` 自举 `stage2 ≡ stage1` 逐字节一致；2. `c-testsuite` 与 L7 跨后端差分 0 回归（**c-testsuite 须可复现，见 §七-7**） |
| **Step 5** | `cpp/c/` 接入共享 `Type*` 替换 7-kind `CType` | 将 `cpp/c/` 中 150 处 `CType` API 调用与 178 处字段访问逐步切换至 `trirv_type.c` 的统一 `Type*` 与 `StructDef` 元数据（`tricpp` 仍输出降级 C 文本过 Golden 闸门）。 | 1. 130 条 `.cpp` 语料降级 C 输出与 Step 0 Golden 清单 **100% 字节恒等**；2. L1 unity amalgam 构建与 L2 VM 自译全绿 |
| **Step 6** | 拆除 cfront 边界，`tricpp` 直出 Typed-HIR | `tricpp` 直接构建共享 Typed-HIR 节点送入 Step 4 中端与后端，废除 C 源码文本生成路径（Golden 改为比对运行结果与诊断码）。 | 1. Golden 77 正例运行结果、53 反例诊断类别码与 Step 0 基线一致；2. `TRV_AUDIT_CANONICAL` 审计运行零触发（**该模式须先设计实现，见 §七-8**） |

**依赖关系**：0 → 1 → 2 → 3 → 4 → 5 → 6 严格串行；Step 5 依赖 Step 1 的类型容量与
Step 4 的中端存在；Step 6 依赖 Step 5 完成。

## 五、每步的 TDD 与模糊测试要求

* **TDD 先行**：每步先写失败测试（红），再实现（绿），再重构。Step 1/2 的测试必须
  覆盖每个新增 `TypeKind` 的：构造、驻留幂等、`type_same` 等价/不等价、
  `type_compatible` 规则。
* **发射恒等差分**：Step 2/3/4 每次改动，对全量 C 语料比对改动前后的 `.trv` 字节；
  Step 5 比对 130 条降级 C 的 SHA256。
* **模糊**：Step 1 对 `Type` 构造做随机组合模糊（对标现有 `trirv_cc_type_fuzz.py`），
  不变量 = 驻留幂等（`intern(intern(t)) == intern(t)`）与 `type_same` 对称性。
* **宿主降级 C 对拍**（cpp 侧，每加语料必跑）：降级 C 在宿主 clang 上编译运行，
  独立于 VM 的第三证伪面。已知宿主专属差异不计目标语义缺陷（见 §七-9）。

## 六、容器格式现状（TRV1 / TRV2）

实测（2026-12-05）：

| 产物 | 容器 | 指令在磁盘上的形态 | 字节范围 |
|---|---|---|---|
| `trirv_cc`（主路线） | TRV2 | 4 tryte/指令的 tryte 流 | 全部 0..242 |
| `tri-tcc`（第二列） | TRV1 | 32-bit 指令字（`vm/trirv_vm.c:2301` `fread(&raw,4,1,f)` → `decode_one`） | 含 243..255 |

guest 内存两种路径下均为 tryte（规范 0..242；读路径另有 `%243` 归一）。**TRV1
磁盘上的指令字不是三进制表示**，与「产物亦为纯三进制」的口径存在差距。
本 ADR **不**对此作决策——它是 ADR-17「tri-tcc 继续产出 TRV1」的既有政策，
变更须单独立项（见 §七-10）。

## 七、落盘前事实修正（相对拍板原文）

| # | 拍板原文 | 核验事实 | 处理 |
|---|---|---|---|
| 1 | 基线锚点 `tri-tcc` 固定点 `dedc20b6…` | `dedc20b6…` 是 `nc_v25` 时代的并行链；当前最新为 seed `nc_v30` → `2867bd60…`（`docs/SELFHOST-ARCH-TDD-FUZZ.md:417–420`） | 锚点已改为 `nc_v30` / `2867bd60…` |
| 2 | 附录 A：柔性数组 `tri-tcc` ✗ | tri-tcc **编译通过**（rc=0）；仅 `trirv_cc` 拒（`object size exceeds limit`） | 结论不变（禁用），事实列已改对 |
| 3 | 「严禁使用 `<ctype.h>`（如 `isxdigit`）」 | `cpp/c/port/ctype.h` 存在；`trirv_cc.c` 自身即 `#include <ctype.h>`；`isxdigit` 在 guest 头中**无声明** | 改为「仅限 guest 头已声明的函数」 |
| 4 | 「`strtol`、`sscanf` 等 **guest libc 缺失符号**」 | `strtol`/`strtoll` **有定义**（`cc/trirv_guest_math.c:298/352`），`sscanf` 有定义（`cpp/c/port/tri_port_rt.c:372`），guest 头有声明。真正的问题是它们**不在自举链接单元内**（自举只链 `trirv_libc`），链接时 unresolved | 改为「不在自举链接单元内的符号」 |
| 5 | 「`Arena` 单测过三列编译与 ASan」 | ASan 只能在宿主运行 | 明确为列 1 附加项 |
| 6 | Golden「77 正 + 53 反」 | 口径正确，但 e2e 表当前只登记 **70 正 + 47 反 = 117**；`test50/51/52/53/55/56/59`（7 正例）与 `test21/35b/62/63/64/65`（6 反例）共 13 条未登记期望值 | 列入 Step 0 交付物第 4 项 |
| 7 | Step 4 闸门「`c-testsuite` 差分 0 回归」 | c-testsuite 位于 `tmp/c-testsuite`（不入库），缺失时门禁 **SKIP**；干净 clone 上不运行 | 闸门保留，但须先把语料获取做成可复现（纳入 Step 0/4 前置） |
| 8 | Step 6 闸门「`TRV_AUDIT_CANONICAL` 零触发」 | 现有 `TRV_AUDIT_CANONICAL` 只审计**读**（空洞读，200 例）；对**写**的不变式断言尚不存在 | Step 6 前须设计实现写侧断言，闸门方可执行 |
| 9 | （拍板原文未涉及）宿主降级 C 对拍口径 | 全正例在宿主 clang 上运行：**73/77** 与 clang++ 一致；`test38_exinherit`、`test47e_eh_eightint` 为宿主 ABI/EH 布局差异（`__ex_buf` 按宿主 int 宽度拷贝），`test31_casts` 为宿主 malloc 声明冲突 | 该三项属宿主专属，不计目标语义缺陷，不入 Golden；strict oracle `GEN_FAIL`/`GEN_DIFF` 名单已入册 |
| 10 | （拍板原文未涉及）TRV1 容器的指令字表示 | `tri-tcc` 产出的 TRV1 以 32-bit 指令字存放（含 243..255 字节），VM 加载期 `decode_one` 解码；ADR-17 规定「TRV1 永久可读、tri-tcc 继续产出 TRV1」 | 本 ADR 不决策。是否令 tri-tcc 改出 TRV2（使磁盘上的指令亦为三进制）须单独立项修订 ADR-17 |

## 八、已知的工程管理缺口（本 ADR 范围外，须另行立项）

以下为 2026-12-05 勘察中发现、不属路线 B 但影响其闸门可信度的问题，记录备查：

1. **门禁不使用 `cc/bin/trirv_cc`**：套件经 `tests/_build_cache.build_host_cc()` 按源码
   内容哈希现编；`cc/bin/trirv_cc` 是手工拷贝的产物，与源码是否一致无门禁保证。
2. **深度/栈安全契约依赖编译优化级别**：`-O0` 插桩版下该套件因宿主栈帧增大而 FAIL
   （164 → 163），说明该契约测到的是宿主栈而非 guest 栈行为。
3. **`c-testsuite` 外部语料不入库**（同 §七-7）。
4. **C23 覆盖现状**：`trirv_cc` 实测 0/10（`_Static_assert`/`_Generic`/`_Alignas`/
   `nullptr`/`typeof`/`constexpr`/数字分隔符/`0b`/属性/`_Atomic`），tri-tcc 18/18
   （`docs/P8-AUDIT.md` §3.2）。C23 的「完整」口径与现有
   `docs/TRIRV-COMPLETE-FUNCTIONALITY.md`（「完整 = 声明目标集全覆盖，非所有 ISO C」）
   存在口径差，待决策。

## 附录 A：三列自举可接受 C99 写法规范（实测验证，2026-12-05）

| C99 构造 | `gcc -std=c99 -pedantic` | `trirv_cc` | `tri-tcc` | 强制替代写法（合入前必守） |
|---|---|---|---|---|
| 首成员嵌入 + 显式虚表调用（`p->base.vptr->fn(...)`，运行期装配） | ✓ | ✓ | ✓ | **允许直接使用**（基类结构体必须位于派生类首字段） |
| `<stdint.h>` / `<stddef.h>` / `<stdlib.h>` / `<string.h>` | ✓ | ✓ | ✓ | **允许使用**，列 2/3 须显式 `-I cpp/c/port` |
| `<ctype.h>` | ✓ | ✓ | — | 仅限 guest 头已声明的函数（`isalpha` 等）；`isxdigit` **无声明，禁用** |
| `strtol` / `strtoll` / `sscanf` | ✓ | 可编译 | — | **禁用**：有定义但不在自举链接单元内，链接时 unresolved |
| 柔性数组成员（`uint8_t data[];`） | ✓ | **✗**（`object size exceeds limit`） | ✓ | **禁止**。改用 `malloc(sizeof(Header) + cap)` 后以 `(uint8_t *)(hdr + 1)` 访问尾部数据区 |
| 匿名 `union` / 匿名 `struct` 成员 | ✓ | **✗**（`L1: expect ';' got …`） | ✓ | **禁止**。嵌套联合体/结构体必须具名（`union { … } u;`） |
| 函数地址作静态/全局初值（`static const VT k = { run };`） | ✓ | **✗**（`UNSUPPORTED: 函数地址作数据初值暂不支持`） | ✓ | **禁止**。`static VT k;` 零初始化，`create()` 首次调用时逐字段赋值（含 `NULL` 钩子） |
| 指定初始化器（`.field = val`） | ✓ | **✗**（`tok[…]='='`） | ✓ | **禁止**。改用常规赋值语句逐字段初始化 |
| Unity 构建静态函数重名（amalgam 模式） | ✗ | ✗ | ✗ | 所有文件内 `static` 辅助函数必须带模块前缀（`arena_`、`type_`、`hir_`、`ctor_`…）。实证：`tu_ckey_of`、`join_params` 两处重名在 L1 才暴露 |
| `lo_printf` 实参中的编号副作用 | — | 危险 | 危险 | C 实参求值序未定义；有编号副作用的函数须先落局部变量 |
| 堆分配失败静默继续 | — | 危险 | 危险 | 编译器内所有 `malloc`/`realloc` 必须判空，OOM 时打印诊断并 `exit` |

## 附录 B：Golden 清单规格（Step 0 交付物）

* **范围**：`cpp/tests/*.cpp` 全部 **130** 条（77 正例 / 53 反例），以 `449962d` 的
  `cpp/c` 产物（`tricpp`）为冻结对象。
* **每条记录**：文件名、类别（正/反）、降级 C 文本 SHA256、VM 退出码（正例）、
  诊断类别码（反例：`E0/N8/K1/K2/K3/R1`）、诊断类别（`SemaError/ParseError/LexError`）。
* **存储**：`tests/golden/routeb-449962d.json`（只读；更新须走 ADR）。
* **校验**：`tests/trirv_routeb_golden.py`——重跑 130 条，比对三项；任何不一致 = FAIL。
  Step 5/6 之后降级 C 字节恒等项按步骤定义调整。
* **口径说明**：Golden 的 130/130 指上述三项；它与「降级 C 在宿主 clang 上运行」
  的 73/77 是两个不同对拍面（后者有 2 条宿主 ABI 差异 + 1 条 malloc 声明冲突，
  属宿主专属，见 §七-9）。
