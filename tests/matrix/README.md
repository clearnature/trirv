# 模块形态矩阵（`tests/matrix/`）

**规则**（用户 2026-12-10 裁决，架构治理硬规则 3 的落地约束）：形态矩阵**按模块维护，不按缺陷**。
一个模块一个 `.c` 文件，里面是三态齐全的形状：正例 × 边界 × 错误形态（外加能力上限）。
修一个缺陷不是新开一个以缺陷命名的套件，而是到所属模块的矩阵里加形状；每批缺陷修复后，矩阵红项归零是验收条件。

## 文件格式

每个模块文件是一个合法的 C11 程序，自带头部说明（它代表哪个模块、穷举版在哪个套件）：

| 段 | 写法 | 运行器怎么核 |
|---|---|---|
| 正例 / 边界 | `#define MATRIX_SHAPES(X)` 里一行一个 `X(名字, 函数名)`；函数返回 0..255 的读数 | 期望值 = clang 编译整个文件跑出的读数（宿主 oracle，不手写）；trirv_cc 上每个形状单独编一个程序（文件最前面加一行 `#define MATRIX_ONLY 函数名`），VM 退出码与宿主读数逐形状比对 |
| 错误形态 | `/* @reject 标题 \| 诊断子串` 换行写完整程序，以 `*/` 结束 | 宿主与 trirv_cc 都必须拒绝；trirv_cc 的诊断含子串，且不产出文件 |
| 能力上限 | `/* @limit 标题 \| 诊断子串`，同上 | 宿主接受、trirv_cc 硬报错（诊断 + 非零退出 + 不产出文件） |

两类标签都**反向核对**：`@reject` 被宿主接受、`@limit` 被宿主拒绝，都算用例标错。
边界形态也必须被双方接受——两边都拒不算过（2026-12-10：`cc_init_matrix.py` 的「设计器链到上限」两项曾因两边都拒而空过）。

## 索引

| 模块 | 文件 | 正例 / 边界 | 错误形态 | 能力上限 | 穷举版套件 | 不变量 |
|---|---|---|---|---|---|---|
| 聚合体初始化（初始化落位引擎） | [`aggregate_init.c`](aggregate_init.c) | 25 / 13 | 5 | ——（见 `boundary.c`） | `cc_init_designator.py` 529、`cc_init_matrix.py` 632、`cc_zero_contract.py` 19、`cc_fstatic_init.py` A/B/C/E（A 含 P5 `_Complex` 载荷对拍；W4.1d A1 后 6 个 `_Complex` 形态移出，拒绝锁在 `tests/cc_complex.py`） | `INVARIANTS.md` I-1…I-11、I-31、H-7 |
| 字符串初始化（char 系数组 × 字符串字面量） | [`string_init.c`](string_init.c) | 6 / 3 | —— | —— | `cc_init_matrix.py` 的 S02 组 36 项 | `INVARIANTS.md` I-11 |
| 声明符文法 | [`declarator.c`](declarator.c) | 12 / 3 | —— | ——（形参个数见 `boundary.c`） | `cc_declarator.py`、`cc_c_constructs.py`、`cc_param_count.py` | G-1、H-2 |
| 类型限定词 | [`type_qualifier.c`](type_qualifier.c) | 8 / 3 | —— | —— | `cc_volatile_agg.py` 28、`cc_type_matrix.py` 57 | G-1、H-2 |
| 汇编布局（标签定点 / 长分支弛豫 / 函数地址展开） | [`asm_layout.c`](asm_layout.c) | 3 / 4 | —— | —— | `cc_relax_fixpoint.py` 80 | `INVARIANTS.md` I-29；[`arch/asm-fixpoint.md`](../../docs/arch/asm-fixpoint.md) |
| 能力边界（跨模块的上限） | [`boundary.c`](boundary.c) | 0 / 5 | 4 | 4（设计器链 33 步、设计器路径深度 42、展开槽数 72000、宏形参 17） | `cc_init_matrix.py` 的边界 / 能力上限组、`cc_param_count.py`、`cc_int_lit.py` | G-1、I-7、H-2、I-32 |
| 条件表达式结果类型 | [`cond_expr.c`](cond_expr.c) | 3 / 3 | —— | —— | `cc_cond_type.py` 12（`--red` 16） | `INVARIANTS.md` I-33、G-COND-TYPE |
| 比较 / 逻辑结果类型 | [`cmp_expr.c`](cmp_expr.c) | 3 / 3 | —— | —— | `cc_cmp_type.py` 14（`--red` 18） | `INVARIANTS.md` I-34、G-CMP-TYPE |
| 浮点转 `_Bool` | [`bool_conv.c`](bool_conv.c) | 3 / 3 | —— | —— | `cc_f2bool.py` 17（`--red` 21） | `INVARIANTS.md` I-35、G-F2BOOL |
| C23 关键字 / 属性（W3.8） | [`c23.c`](c23.c) | 6 / 6 | —— | —— | `c11_c23_cc.py` 40、`c23_features_diff.py` 63、`matrix/c23.c` | `INVARIANTS.md` N-M4-6；`docs/arch/m4-c23.md` |
| TF45 浮点数据流（W3.8） | [`float.c`](float.c) | 5 / 5 | —— | —— | `cc_float_*.py`、`float_grid.py`、`matrix/float.c` | `INVARIANTS.md` N-M4-1（转 M3）；`docs/arch/m4-float-dataflow.md` |
| ABI / 调用约定（W3.8） | [`abi_callconv.c`](abi_callconv.c) | 6 / 4 | —— | —— | `abi_lock.py` 40、`cc_hir_f4_lock.py` 25、`matrix/abi_callconv.c` | `INVARIANTS.md` N-M4-2/4（转 M3）；`docs/arch/abi-boundary.md`、G-M4-4 |

运行器：[`tests/cc_matrix.py`](../cc_matrix.py)（已登记进全量清单，167 项；`TRV_CC_BIN=<二进制>` 可指定别的编译器）。
宿主列默认 `clang -std=c11`；`c23` 模块在 `HOST_STD` 中用 `-std=c23`（与服务端 C23 目标一致）。
在旧编译器（`6e9a685`）上 62 PASS / 9 FAIL，新编译器（`6df1b58`）71 / 0。
2026-12-10 六项缺陷批 2：加 18 个形状（`aggregate_init` 9 个、新建的 `string_init` 9 个）→ 89 项；在批 2 之前的编译器（`6a23ac7`）上 71 PASS / 18 FAIL，新编译器 89 / 0。

2026-12-13 汇编布局模块新增 7 项：旧编译器 `4795732` 为 89/7，修复后 96/0。整份模块共同布局，单一错跳可能令该模块所有入口都被拒；独立程序的静默错跳由定点专锁 B 段验证。

2026-12-13 B4.5-a 静态浮点代表形态增加 4 正例 + 3 边界，矩阵从 96 增至 103；P5 `_Complex` 静态载荷修复再加 3 正例 + 3 边界，矩阵 109/0，`aggregate_init` 为 28/16。复数聚合体同级 double 的既有 raw 载荷语义与 Clang 数值语义不同，留在 `cc_fstatic_init.py` 与自动初始化逐 tryte 对拍，不拿宿主作 oracle。W4.1d A1（2026-12-24）撤销 P5 复数子集后，6 个 `_Complex` 形态移出矩阵（25/13），拒绝断言在 `tests/cc_complex.py`。DEF-INT-LIT-01 再在 `boundary.c` 加 1 个 @reject，模块矩阵增加两项拒绝检查，总计 111 项。

2026-12-13 DEF-COND-TYPE-01 新建 `cond_expr` 模块（3 正例 + 3 边界），登记条件表达式结果类型的 _Generic / 值拷贝回归；DEF-FCMP-TYPE-01 再建 `cmp_expr` 模块（3 正例 + 3 边界），登记比较/逻辑结果类型；DEF-F2BOOL-CAST-01 再建 `bool_conv` 模块（3 正例 + 3 边界）；矩阵增至 129 项。DEF-COMPOUND-AGG-01 在 `boundary.c` 加 3 个聚合体复合赋值 @reject，矩阵增至 135 项。

## 静态数据缺陷的红是模块级的

每个形状程序都是整份模块文件加一行 `#define MATRIX_ONLY` 编出来的，别的形状函数里的 static 数据照样编进去。
所以一个形状的 static 数据编不过（链接期重定位越界之类），**这个模块的形状程序全部编不过**——
`string_init` 模块在修 DEF-INIT-STR-02 之前的编译器上 9 个形状全是「编译被拒」，就是这个原因，不是 9 个形状各坏各的。
按提交二分看到「某个模块整片编译被拒」时，先找模块里哪一个 static 数据坏了。
运行期路径（局部自动对象）的缺陷不受这个影响，红是逐形状的错值（`aggregate_init` 的 9 个）。

## 上限的口径

设计器有两条不同的上限，别混：**设计器链步数 ≤ 32**（一条链里设计器的个数）和**设计器路径深度 ≤ 41**（一条路径经过的层数；
匿名 struct 嵌套 k 层时，`.v` 这一步的深度是 k + 1）。后者是硬上限，不扩容量（用户 2026-12-10 裁决四）：正例「深度 41 = 嵌套 40 层」、
反例「深度 42 = 嵌套 41 层」，诊断 `designator nesting depth exceeds 41`。

## 加形状的时候

1. 找到所属模块的文件；没有对应模块就新建一个，并在上面的索引表和运行器的 `MODULES` 里登记。
2. 新特性至少 3 个正例 + 3 个边界例；读数取 0..255、与字长无关（不要让 `sizeof` 参与算术：宿主 `int` 4 字节、TriRV 9 tryte；
   也不要写 `& 255`——TriRV 的 `&` 是逐 trit 取 min）。
3. 跨宽度别名读数（`int` 与 `char[4]` 共用一块）宿主不是 oracle，这类形状放套件里按目标编码算期望，不放这里。
4. 错误形态的诊断子串要稳定：写诊断里不会随输入变的那半句。
5. 三对应：形状 ↔ 不变量条目 ↔ 代码位置。图在 `docs/arch/`，不变量在 `docs/INVARIANTS.md`，硬门禁在 `docs/hard-gates.md`。
