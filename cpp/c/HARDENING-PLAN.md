# 0.1.7+ 硬化计划（架构先行·原子分解）

> 2026-11-29 定稿。0.1.6 已交付功能面（46/46 字节恒等）；0.1.7 起
> **不新增语言功能**，只做诊断/容量/契约/覆盖/规模硬化。版本号按
> 0.1.7→0.1.12 连续排，不跳 0.2。

## 0. 实测缺口台账（本轮勘察，非推测）

| # | 缺口 | 实证 | 归属 |
|---|---|---|---|
| G1 | 65 成员类 `tricpp` 转译 **SIGBUS 崩溃** | `mems[64]` 无界写（phase_c 无守卫） | 0.1.8 |
| G2 | 65 局部变量/65 形参：Python 接受，C 报 `E0 未声明标识符` | `Scope.vars[64]` 静默截断 | 0.1.8 |
| G3 | 257 类：`Sema.classes[256]` 越界写（本样例未显形=未定义行为） | phase_a 无界写 | 0.1.8 |
| G4 | 65 静态成员：`statics[64]` 越界写（本样例未显形） | phase_c 无界写 | 0.1.8 |
| G5 | 65 虚槽：`vslots[64]` 静默丢弃（虚表/分派错） | phase_c 有界但静默 | 0.1.8 |
| G6 | funcs/templates/cls_insts 超限静默丢弃 | 各 `if (< MAX)` | 0.1.8 |
| G7 | 诊断：28/28 接受拒绝对齐、SemaError 码全对齐；C 无 `[类]` 前缀；test41b 文案少类名 | 本轮 28 反例逐条比对 | 0.1.7 |
| G8 | CLI/IO 行为合理但无正式测试（usage/缺文件/坏输出/NUL 均 exit 2） | 手工探针 | 0.1.9 |
| G9 | 行覆盖 81.8%，tricpp 主入口 40.4%；无分支覆盖/helper 单测 | COVERAGE.md | 0.1.10 |
| G10 | `ch_tail`/`items_append` 每次尾走（O(n²) 风险）；无规模基准 | 代码审查 | 0.1.11 |
| G11 | tricpp 为宿主 gcc 构建；三进制自举**未立项** | ARCHITECTURE L8 | 0.1.13+ 自举带 |

## 1. 架构决策

**D1 容量策略 = 动态容器**（不是提高静态上限、也不是静默截断）。
理由：Python 原型无容量上限，差分恒等要求任意规模输入；静默截断会
产生错误诊断或内存破坏（G1/G2 已实证）；显式 E0 拒绝会与原型在
规模维度分歧。设计：
- `Sema.classes/funcs/templates/class_templates/cls_insts` → `PtrVec`
  （`void **v; int n, cap;` + push/contains，几何扩容）。
- `ClassInfo.mems/statics` → 元素数组 `{T *v; int n, cap;}`（**堆块**，
  `ClassInfo` 本体不含 inline 数组——realloc 不移动 ClassInfo）；
  `vslots` → `char **` 动态；加 `nmems/…` 保留现名。
- `Scope.vars` → 每作用域独立动态数组（父链查找语义不变）。
- DC/CM helper 注册表保留 64 固定上限（编译器内部资源，超限 abort，
  文档化——每 TU 64 个动态 cast 不现实）。
- 增长只发生在 build/check 阶段、指针发布给 lower 之前；lower 只读。

**D2 诊断类别与 Python 异常类同名**：C stderr 统一前缀
`[SemaError] CODE: …` / `[ParseError] L…: …` / `[LexError] L…: …`；
码（E0/N8/K1/K2/K3/R1）逐字对齐；文案内容不要求逐字节（现行规范）。

**D3 TDD 次序**：每版先入册「红测试」再改实现；验收=红→绿 +
46/46 字节恒等零回归 + ASAN/模糊 + 门禁。

**D4 版本原子性**：每版一个可推送断点；不跨版夹带功能。

## 2. 原子版本分解

### 0.1.7 诊断面收口——✅ 已交付（2026-11-29）
- **a 测试先行**：`tests/trirv_cpp_cport_reject.py` —— 74 语料：
  正例双接受；反例接受/拒绝 + 异常类 + SemaError 码逐条对齐
  （文案不计）。现状预期 `test41b` 仅文案差、类别已对齐。
- **b C 前缀对齐**：sema/parse/lex 三处 stderr 加 `[类]` 前缀。
- **c test41b 文案补类名**（`Box2__T`），保持 ParseError 类别。
- **验收**：reject 套件全绿；门禁 83 套；46/46 无回归。

**实测**：`trirv_cpp_cport_reject.py` **74 PASS / 0 FAIL**（28 反例
类+码逐条对齐；test41b 文案已补 `Box2__T`，类别 ParseError 一致）；
三道错误出口统一类前缀；46/46 字节恒等与 82 套旧门禁零回归。

### 0.1.8 容量与内存安全——✅ 已交付（2026-11-29）
- **a 红测试**：`tests/trirv_cpp_cport_capacity.py` —— 64/65 成员、
  64/65 局部、64/65 形参、256/257 类、64/65 静态成员、64/65 虚槽、
  300 函数；期望=Python 接受 且 产物逐字节恒等（当前 65 成员 SIGBUS）。
- **b** PtrVec + Sema 五容器。
- **c** ClassInfo mems/statics/vslots 动态。
- **d** Scope.vars 动态。
- **e 验收**：capacity 全绿；46/46 + 82 套零回归；ASAN 容量用例；
  模糊扩到 N=500（加入容量型变异）。

**0.1.8 实测**：新增 `tests/trirv_cpp_cport_capacity.py` **12 项全绿**
（64/65 成员、64/65 局部、65 形参、256/257 类、64/65 静态、64/65
虚槽、300 函数——全部与原型逐字节恒等）；65 成员/65 静态 SIGBUS
与 65 局部/形参静默截断全部消除；46/46 字节恒等零回归；
ASAN 容量用例 0 错误；模糊 N=500 双接受 136（字节恒等）双拒绝 364、
分歧/崩溃/挂死 0；行覆盖 82.0%（新增 cpp_sema_vec.c 100%）。

### 0.1.9 驱动/IO 契约——✅ 已交付（2026-11-29）
- CLI 矩阵（无参/少参/多参/未知子命令）、缺文件、坏输出路径、
  空文件、NUL/二进制输入、`input==output`；统一 exit 码与 stdout
  静默；usage/版本文案；全部入册 `trirv_cpp_cport_cli.py`。

**实测**：12 项契约全绿（no_arg/one_arg/three_args/unknown_mode/
--version/--help/缺文件/坏输出/空文件/NUL/input==output/成功静默）；
新增 `--version`（cpp_constants.h 单头）与 `--help`；成功路径 stdout
静默；空文件 `[ParseError]`、NUL `[LexError]`。

### 0.1.10 覆盖与单测——✅ 已交付（2026-11-29）
- helper 单测：ctype 不变式（已有）、mangle 编码表、class_size、
  lexer 边界；诊断码覆盖矩阵（E0/N8/K1/K2/K3/R1/Parse/Lex 各≥1 例）；
  分支覆盖率报告；行覆盖目标 ≥85%（含 selftest 运行面）。

**实测**：覆盖运行面扩到 selftest-types/units + 74 语料 × lex/parse/
build/dump + 46 translate/28 check；**行覆盖 4343/4968=87.4%，
分支 2757/3987=69.1%**；`tricpp selftest-units` 15 断言（mangle 表/
class_size/类型渲染）+ 诊断码矩阵 E0/N8/K1/K2/K3/R1 各一例全绿
（补语料未覆盖的 K1/K2/R1）；新增两套件入册。

### 0.1.11 规模/性能与终审模糊——✅ 已交付（2026-11-29）
- 合成大 TU 基准（500 类、2000 函数、2 万行）：编译时间/峰值 RSS；
  修 O(n²) 尾插（ch_tail 尾缓存 / items 尾指针）；UBSAN+ASAN+LSAN；
  模糊 N=1000；深度/链长边界复验。

**实测**：500 类/2000 函数（约 2500 行）与原型逐字节恒等，tricpp
0.04s；1000 类/4000 函数 0.12s、峰值 RSS 30.6MB（无 O(n²) 显形）；
**规模测试挖出并修复**：parser 残留 `[dbg]` 每 1000 token 的调试打印
（大 TU stderr 污染）；规模套件增加预热（macOS 新二进制首次执行
扫描 0.5–25s 属环境噪声，性能只测稳定态）；
UBSAN 全语料 0 错误；模糊器构建升级 ASAN+UBSAN，**N=1000**
双接受 266（字节恒等）/双拒绝 734，分歧/崩溃/字节差/挂死全 0；
新增 trirv_cpp_cport_scale.py 入册。

### 0.1.12 0.1.x 收口（不称 0.2）——✅ 已交付（2026-11-29）
- 全量回审报告、ARCHITECTURE/计划更新、82+ 套门禁全绿、里程碑记录；
  功能冻结（C 移植带结束）。自举/三进制原生运行从 0.1.13 起另开自举带。

**0.1.12 收口实测（功能冻结）**：

| 验收面 | 实测 |
|---|---|
| 正例字节恒等 | **46/46**（tricpp vs transpiler.py 逐字节） |
| 双管线语义 | gate_diff/e2e **46 PASS / 0 FAIL / 28 SKIP** |
| 诊断类别 | reject **74/74**（异常类+SemaError 码） |
| 容量边界 | 12/12（64/65 成员/局部/静态/虚槽、256/257 类、300 函数） |
| 驱动契约 | 12/12（version/help/usage/缺文件/坏输出/NUL/input==output） |
| helper 单测 | 15/15（mangle/class_size/渲染）+ 诊断码 6/6 |
| 规模 | 500 类/2000 函数逐字节恒等，0.04s；1000/4000 0.12s/30.6MB |
| 模糊 | 门禁 500 例 + 终审 1000 例（ASAN+UBSAN）：0 分歧/崩溃/挂死 |
| 覆盖 | 行 **87.4%**、分支 **69.1%**（selftest 全入口运行面） |
| 门禁 | **88 套全绿**（~510s） |

**已知保留偏差（文档化）**：诊断文案不逐字节（类+码对齐）；
gate 语义比对用 PyVM（C VM 在独立审计中 46/46 与 PyVM exit 相同）；
宿主构建依赖 gcc/clang，三进制执行在 trirv_cc→TRV→VM；自举从 0.1.13 起。

## 3. 每版 DoD（统一）

1. 红测试先入册且可复现；2. 实现后该套件绿；3. 46/46 字节恒等与
   gate_diff/e2e 46/0/28 零回归；4. ASAN 与模糊无新增异常；
5. commit `verify:` 行写实测数字；6. 推送。

## 4. 风险

- **realloc 指针失效**：动态数组只存元素值/索引；ClassInfo 内嵌数组
  改为堆块指针；增长阶段不把元素地址交给外部。
- **Scope 生命周期**：每作用域独立堆数组，不释放（单 TU 进程级）；
  父链查找逻辑不变，删除 64 截断。
- **诊断前缀改动**：同步更新 reject/capacity 套件与审计脚本解析。
- **覆盖目标诱导刷测试**：只补真实边界与错误面，不写无断言测试。

## 5. 首个会话执行单（0.1.7，可直接照做）

1. `cpp_sema_build.c sema_error`、`cpp_parser.c parse_err`、
   `cpp_lexer.c lex_error` 加类前缀。
2. `parser_tmpl.c p_ext_class_member` 文案补 `cls_flat`。
3. 新 `tests/trirv_cpp_cport_reject.py`：74 条对齐（类+码）。
4. 门禁入册（83 套），跑全量。
5. 提交 `0.1.7` 并推送。
