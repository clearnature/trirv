# ADR-65：超 uint63 域字面量、40-trit 原生值与 bootstrap 宽度域

状态：**已签署（D-21b，2027-01-02 用户指令）；已实现（D-21c，2027-01-02）**；实现记录见 §9。
范围：TriRV C 语言的整数字面量、常量折叠/常量物化、`long`/`unsigned long`/`long long`/`ULL`/`LL` 域口径，以及 host stage0（64-bit）与 guest TriRV（bootstrap 63-bit/40-trit）的公共域策略。
依据：D-17 澄清、D-18 验收、D-19a/D-21a 盘点（[d19a-hostguest-constant-inventory.md](arch/d19a-hostguest-constant-inventory.md)）、D-19b/D-21b 用户裁决；[ADR-01-v2-trit40.md](ADR-01-v2-trit40.md)；[trirv-isa-spec-v1.0.md](isa/trirv-isa-spec-v1.0.md) F15。
编号说明：暂用 ADR-65；按仓库 ADR 编号规则确认（现有编号至 ADR-64）。

## 1. 背景与已确认事实

- D-17/D-18 已澄清：`tests/selfhost_l3.py` 默认 master 检查比较的是 **`stage1.trv`（host 编译 `cc/cc.c` 的编译器二进制）与 `out.trv`（guest stage1 编译 `cc/cc.c` 得到的 stage2 二进制）**，即 host/guest 自举一致性，**不是** stage2 与 stage3 的真固定点；默认 L3 无 stage3，仅 `TRV_L3_HERMETIC=1` 才有 `stage2h≡stage3h`。
- D-14 优化后（`05931d8`）stage2 在 `75,994,159,850` 步完成，但在上述自举一致性检查失败（out 1,310,975 B vs stage1 1,311,007 B）。D-19a 已把差异定位到常量物化：
  - `cc/hir.c:298` `12157665459056928800ULL`（`3^40−1`）；
  - `cc/hir/hir_loader.c:72` `9223372036854775807LL`（`2^63−1`，仅十进制溢出守卫，不是返回常量）。
- 两处 host/stage1 与 guest/out 差异均为**常量物化指令序列不同**：`hirl_num` 实测 stage1 用 10 条指令、out 用 8 条指令构造同一个 40-trit 值 `9223372036854775807`（两序列精确值相同）；`hv_word_u40_ok` 同理构造 `3^40−1 = -1`。语义相同、代码生成序列不同，导致字节级自举一致性门禁失败。
- ADR-01 v2 的现行补充裁决（2026-12-31）：
  - bootstrap 期 `long long` **63 位有效**，bit 63 恒 0；不声称 ISO C `int64_t`/`uint64_t` 合规；
  - 无符号 `[0, 2^63−1]` 精确；有符号 `|v| < 2^62` 精确；`±(2^62..2^63)` 的相位损耗如实登记；
  - 80-trit 双字是 ADR-01 v2 的正式目标（S2 工作包），当前不改物理布局。
- `3^40 = 12,157,665,459,056,928,801 ≈ 2^63.4`；`3^40` 的值域大小是 `2^64` 的 **65.91%**（ISA 规范 F15）。TriRV40 原生 40-trit 字并非完整 64-bit 容器。
- **算术修正**：`3^40−1 = 12157665459056928800`；
  - `(2^63−1) + 2934293422202152992 = 3^40−2`（少 1）；
  - `3^40−1 = (2^63−1) + 2934293422202152993 = 2^63 + 2934293422202152992`；
  - 后一拆法含 `2^63`（已越 uint63 上界），不能直接当作安全子表达式；若需拆式应重新设计并在 host/guest 双列验算。
- **运算符可移植性**（D-19a 实测）：TriRV guest 中 `&` 是逐 trit 运算（`1 & 4 = 1`，host gcc = 0），`>>` 是 ÷3^k（`243 >> 1 = 81`，host gcc = 121）；只能用 `+ - * / %` 与比较等两端一致运算来重写公共域常量比较。`(x >> 32)` / `x & 0xffffffffU` 等二进制 hi/lo 写法**不能**作为目标端方案；`x / 3 < 4052555153018976267ULL` 已在 `f_div` 小例验证 host/guest 同 sha（31 条）。

## 2. 四个数值域（D-21b 已签署口径）

以 `2^64` 为占比参考（表示 C 64-bit 上下文中的取值桶；不是说 TriRV40 字覆盖 64-bit）：

| 区间 | 元素数 | 占 `2^64` | 语义与判决 |
|---|---:|---:|---|
| **E0：`[0, 2^62−1]`** | `2^62` | **25.00%** | 有符号精确域；`long`/`unsigned long`/`LL`/`ULL` 均合法 |
| **E1：`(2^62−1, 2^63−1]`** | `2^62` | **25.00%** | 无符号 63-bit 精确、有符号 raw-phase；**ULL 合法**；**LL 有符号 overflow error**（如 `2^63−1LL` 报错） |
| **E2：`(2^63−1, 3^40−1]`** | `3^40 − 2^63` | **15.91%** | 原生 40-trit 字面量；**`long` 合法**（`3^40−1 == -1 mod 3^40`）；**ULL/LL 超域 → overflow error**（如 `3^40−1ULL` 报错） |
| **E3：`(3^40−1, 2^64−1]`** | `2^64 − 3^40` | **34.09%** | 真正超出单个 40-trit 字；**全部 overflow error**（TriRV80 才支持） |

**关键裁决点**：

- `3^40−1ULL` → **overflow error**（ULL 是 63-bit 无符号域，上限 `2^63−1`）；
- `3^40−1`（`long`）→ **合法**（原生 40-trit；`== -1 mod 3^40`）；
- `2^63−1LL` → **overflow error**（有符号 LL 精确上限是 `2^62−1`）；
- **兼容** `tests/algebraic_anchors.py:22`：`long x = 12157665459056928800; return x == -1;` 是 `long` 而非 `ULL`，合法、不受影响；
- 不能笼统“超 uint63 就报错”：E2 的原生 40-trit `long` 值必须保留；E3 才是“超 40-trit”；
- 三段划分细化为四段（E0/E1/E2/E3），各自按后缀与类型判决，见 §3。

## 3. 字面量类型与后缀矩阵（D-21b 签署口径）

C 类型选择（C11 6.4.4.1）与 TriRV 域交叉后的签署口径：

| 字面量后缀/写法 | 目标类型/域 | 判决（D-21b） |
|---|---|---|
| 无后缀十进制（上下文可容纳于 `long`） | `long` 原生 40-trit | 落入 E2 仍**合法**（如 `3^40−1`）；落入 E3 报 overflow error；按 C 类型选择优先规则与目标域判定 |
| `L` / `UL` | `long` / `unsigned long` 原生 40-trit | 原生 40-trit 域；`3^40−1` 合法（`== -1 mod 3^40`）；超过 `3^40−1` 报 overflow error |
| `LL` | `long long` 有符号（bootstrap 63-bit） | `[- (2^62−1), 2^62−1]` 精确合法；**`2^63−1LL` 及 `(2^62−1, 2^63−1]` 的值 → overflow error**；E2/E3 报 overflow error |
| `ULL` | `unsigned long long`（63-bit 无符号） | `[0, 2^63−1]` 合法（含 E1 的 `2^63−1`）；**`3^40−1ULL`/E2/E3 → overflow error** |
| 十六进制/二进制/八进制 | 按 C 规则选型 + 上述类型域 | 域判决与十进制同口径；`0xa8b8b452291fe820` 作为 `long` 字面量合法，带 `ULL` 后缀进入 ULL 域判定 |
| 常量折叠 | 编译期与运行期同值 | 按上述类型域归一/拒绝；不得出现 host 64-bit 与 guest 63-bit 的不同结果 |
| `cpp/c/port_tcc/limits.h`、`stdint.h` 宏 | 端口宏定义值 | 按目标类型语义解释；宏本身定义不视为 C 编译器源码字面量，但其展开值若被用于 `LL`/`ULL` 需按本表校验 |

**已确认兼容/待实现验证点**：

- `algebraic_anchors.py:22` 的 `long 3^40−1 == -1` 合法；
- `cc_case_const.py` 中 `long` 的 `9223372036854775807`、`12157665459056928800` 等按 `long` 40-trit 处理；
- `tcc_abi_e2e.py` 的 `long`/`unsigned long` 3^40−1 组保持合法；
- `3^40−1ULL`、`2^63−1LL` 的拒绝用例由 D-21 实现阶段新增/核对（本 ADR 只签署语义，不改测试/实现）；
- `tests/cpp_ir_gate_negative.py` 已登记的“>64 位字面量 XFAIL”与 `tcc` 端口测试需在实现阶段按本矩阵复核。

## 4. 方案选择（D-21b）

| 方案 | 内容 | 判决 |
|---|---|---|
| **方案 1：report error** | 超出对应类型精确域的字面量在编译期报告 overflow error；按类型/后缀/进制判定 | **✅ 选用（主案）** |
| 方案 2：截断/回绕 | 按指定模数截断并写明规则 | ❌ 不选 |
| 方案 3：TriRV80/80-trit | 完整 80-trit 路径 | ❌ 不选（超出 P1 当前范围） |
| 方案 4：词法/常量折叠层 2-limb 精确 64-bit 解析 | 不等完整 TriRV80 ABI/codegen，先做精确 2-limb 解析/折叠 | **保留为未来备选（不选为主案）**；记为“未来若 ULL 需要 64-bit 精确解析时启用”；其与硬边界 8 的冲突与成本在 D-21a §4 已量化 |

### 方案 1 的实现边界（后续 D-21 实现任务）

- 本 ADR **不实施**字面量拒绝；D-21 实现任务按本表逐步落地；
- 必须逐项核对/迁移上述兼容矩阵测试，不得把 `long` 的 40-trit 回绕语义误伤；
- host stage0 由 gcc/clang 64-bit 编译，gcc 不会按 TriRV 域自动拒绝；需编译器前端/常量折叠层实现规则，并与 S1 源码纪律配合；
- 硬边界 8：D-21 实现若触及 HIR，需另行获得明确例外（D-19c 的例外仅限 D-19c 范围）。

## 5. host stage0 与 guest 的公共域策略（D-21b）

| 策略 | 内容 | 判决 |
|---|---|---|
| **S1：编译器源码公共精确域子集** | 编译器源码使用 host/guest 都可精确表示的值（`long` 40-trit、`< 2^62`、除法比较等公共运算）；不直接写入 **E1 以上且会触发 63-bit 语义差异**的大字面量 | **✅ 选用** |
| S2：host 构建显式模拟 guest 语义 | 构建系统/预处理器统一常量归一化 | ❌ 不选（工程量大） |
| S3：接受 host/guest 差异，改门禁 | L3 改成行为等价/仅 hermetic | ❌ 不选（放弃字节级一致性） |

- S1 与 D-19b 选 A 一致：D-19c 的 `cc/hir.c`/`cc/hir/hir_loader.c` 两处改写就是 S1 的落地。
- 公共域写法只能用 `+ - * / %` 与比较；`>>`/`&` 在 TriRV guest 非二进制语义，不可用于公共域重写（见 §1）。
- 注意：改写编译器源码只消除 **编译器自身源码** 的 host/guest 代码生成分歧；用户程序中仍包含大字面量（如测试 `f_u40`/`f_s64`）时，编译器对这些字面量的物化行为仍受 D-21 的 `report error` 规则约束（后续实现）。

## 6. 兼容矩阵（复用 D-19a 常量清单）

### 6.1 现有测试与期望值（D-21b 已确认口径，待实现逐项验证）

| 测试/位置 | 用例/期望 | 与 ADR-65 的关系 |
|---|---|---|
| `tests/algebraic_anchors.py:22` | `long x=12157665459056928800; return x==-1;` 期望通过 | **合法**（`long` 原生 40-trit，E2）；不被 report error 误伤 |
| `tests/cc_case_const.py` | `case 9223372036854775807`、`case 12157665459056928800`、`enum E{A=12157665459056928800}` 等 | 按 `long` 40-trit/E2 语义；实现时核对类型 |
| `tests/tcc_abi_e2e.py` | 3^40−1 的相等/除法/取模/十六进制/全局 static/unsigned long 等 | `long`/`unsigned long` 原生 40-trit 合法；`ULL` 大字面量按 E2 报错规则核对 |
| `tests/tcc_case_biglit.py` | `12157665459056928800`/`9223372036854775807` 的 switch/case/枚举 | 按 `long` 与后缀域判定 |
| `tests/cc_array_size.py` | `char a[12157665459056928800]` 等期望 REJECT | 对象尺寸上限规则继续生效；不因字面量规则回退 |
| `tests/cc_const_eval.py`、`tests/cc_int_lit.py` | 常量求值/整数字面量拒绝边界 | D-21 实现的主要新增/修订测试面 |
| `tests/hir_dual.py`、`tests/cc_hir_verify_lock.py` | HIR 常量值校验/双轨一致性 | D-19c 改写涉及 HIR 文件；D-21 报错规则亦需覆盖 HIR 值域 |
| `tests/cpp_ir_gate_negative.py`、`tests/cpp_ir_dual.py` | C++ HIR 准入门禁/双轨；含“已知 >64 位字面量 XFAIL 保留” | C++ 列需按后缀/域复核；`cpp_ir_gate.c` 的 `6078832729528464400LL` 属 E1（LL 合法） |
| `tests/selfhost_l3.py` / `_selfhost_master.py` | `stage1.trv==out.trv`（host/guest 自举一致性） | D-19c 目标是恢复该门禁；S3 不选 |

### 6.2 D-19a 扫描到的 `cc/` 高值字面量（去注释/字符串）

| 位置 | 字面量 | 域 | 活跃性/实测 |
|---|---|---|---|
| `cc/hir.c:298` | `12157665459056928800ULL` | E2 (`3^40−1`) | **guest 活跃；host/guest 物化不一致**（`hv_word_u40_ok`，−6 条；`f_u40` 34 vs 21）；D-19c 改写 |
| `cc/hir.c:301` | `6078832729528464400ULL` | E1（`(3^40−1)/2`） | guest 活跃；小例 `f_s40` host/guest 同 32 指令同 sha；**D-19c 不动** |
| `cc/hir/hir_loader.c:72` | `9223372036854775807LL` | E1（`2^63−1`，LL 有符号 overflow 边界） | **guest 活跃；溢出守卫常量物化不一致**（`hirl_num` 10 vs 8 条；`f_s64` 36 vs 34）；D-19c 改写（守卫，不是返回值） |
| `cc/cg/be_cg_hir.c:1933,1936,1937` | `9223372036854775807ULL`/`9223372036854775808ULL`/`...LL` | E1/E2 | 在 `#ifdef __TRIRV__ ... #else` 的**宿主专用**分支，不进入 guest 输出 |
| `cc/cg/be_float.c:164,198-217` | `0x8000000000000000ULL`、`0xbff0...` 等 | E1/E2/E3 | 在 `#ifndef __TRIRV__` 的**宿主专用**浮点函数/自检表；guest 走 `declit.c`，不进入 guest 输出 |
| `cpp/c/cpp_ir_gate.c:468,483` | `6078832729528464400LL` | E1 | C++ 前端独立闭包（不在 `cc/cc.c` L3 闭包；`f_ll` host/guest 同 32 指令同 sha）；C++ 兼容列 |
| `cpp/c/port_tcc/limits.h:15-20`、`stdint.h:28-30` | `ULLONG_MAX=3^40−1`、`ULONG_MAX=UINT64_MAX=2^64−1`、`INT64_MAX=2^63−1` 等 | E1/E2/E3 | 端口宏定义，不是 C 编译器源码字面量；按 §3 目标类型语义解释 |

扫描统计：`cc/` 24 条高值字面量（3 条 guest 活跃 + 21 条宿主专用），`cpp/c/` 11 条，`float/float.h` 1 处 `<< 127`（host `__int128`，不在 C 编译器闭包）；`cc/` 未发现高值移位/限制宏使用。原始校验产物在 `tmp/p1-0/d19a_scan_clean.txt`、`tmp/p1-0/d19a_probes/`。

## 7. D-21b 签署记录（2027-01-02 用户指令）

1. **域与后缀**：按 §2/§3 的四段域与后缀矩阵；关键语义 `3^40−1ULL` error、`3^40−1`（long）合法、`2^63−1LL` error；兼容 `algebraic_anchors.py:22`。
2. **方案**：选 **方案 1（report error）**；不选方案 2/3；方案 4（2-limb 精确解析）保留为未来备选，不选为主案。
3. **stage0 策略**：选 **S1**（编译器源码公共精确域子集）；S2/S3 不选。
4. **D-19 联动**：D-19b 选 A + 批准硬边界 8 例外（仅 `cc/hir.c` + `cc/hir/hir_loader.c`，仅“大常数比较改写为除法/公共域比较”，不改 HIR 编码/节点/语义）；D-19c 另行实施与验证。
5. **D-17 文档术语**：D-19 处置时一并把脚本/文档中的“master 固定点失败”改称为“host/guest 自举一致性”；本 ADR 不改测试/脚本。
6. **D-20**：签署时默认 75e9；D-19c 完成后已按 D-20 上调至 90e9（见 [l3-step-budget.md](arch/l3-step-budget.md) §十九），本 ADR 不调整预算。

## 8. 本 ADR 明确不做

- 不修改 `cc/`、`cpp/c/`、`tests/`、`vm/` 或默认 `STAGE2_STEPS`（D-19c 是独立实施任务，按 D-19b 的授权范围执行）；
- 不在此实现 `report error` 的字面量拒绝逻辑，不新增/修改测试；
- 不改变 HIR 编码/节点/私有格式；
- 本 ADR 文档随 D-19c/D-20 一起提交（用户已批准）；`report error` 实现另立任务。

## 9. 实现记录（D-21c，2027-01-02）

- **词法层 report error**：[cc/lex/lex_pp.c](../cc/lex/lex_pp.c) 在整数字面量后缀处按本 ADR 四段域检查：
  - `ULL`：`uv / 8 >= 1152921504606846976`（`>= 2^63`）→ `literal overflow`；
  - `LL`：`uv / 4 >= 1152921504606846976`（`>= 2^62`）→ `literal overflow`；
  - `L`/`UL` 保持原生 40-trit 域 `<= 3^40-1`；无后缀保持 3^40-1 字域；E3 仍由原 40-trit 预乘守卫拒绝；仅用 `/` 与比较，无位运算。
- **兼容迁移**：`cpp/c/cpp_ir_gate.c` 两处 `6078832729528464400LL` → `6078832729528464400L`（用户批准；值不变，走原生 40-trit `long` 域，避免 C++ 文件被新 LL 域拒绝）。
- **测试与验证**：
  - `tests/cc_int_lit.py` 扩展四段域/后缀矩阵：**47 PASS / 0 FAIL**；
  - `cpp_ir_gate_negative` **105/0**、`cpp_ir_dual` **1061/0**、`hir_general_c` golden 3 条重冻后 **221/0**；
  - `selfhost_std_lock` **266/0**；全量 Tier1 **313 套 / 312 PASS / 0 FAIL / 1 XFAIL（T6b）/ 1321.0s**；
  - 默认 `90e9` L3 复测（master key `5be897479946b80852cc74ef`）：rc=0、`stage1==out=1,311,842 B`、sha256 `cd5523ae7ab5bb6b1f3acad20f6eac78de14a805b64da775fa30ab37afa44575`、`steps=76,090,862,791`、`halted=1`、`exit=0`、电池 29/0×2。
- 本批未改 HIR 编码/节点；未改 `tcc`/tinycc 与其他 C++ 文件；A 组其余文件在本次实现中无需改动（字面量校验前置在词法层）。详见 [P1-0-baseline.md](isa/P1-0-baseline.md) §13、[l3-step-budget.md](arch/l3-step-budget.md) §二十。
