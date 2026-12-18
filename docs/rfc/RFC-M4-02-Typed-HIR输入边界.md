# RFC-M4-02：Typed-HIR 外部输入边界（`tricpp → .hir → trirv_cc --hir`）

状态：**受理（2026-12-17 M3 侧复核通过；条件绑定实现批次）；T0a/T0b-1/T0b-2 已落地（2026-12-18 推送，`4eb4f94`/`6a7055e`/`643db93`；`cpp_ir_dual` 541/0；堆 45.90%）** ｜ 提交：2026-12-17 ｜ 来源线：M4 ｜ 相关：X1 合同、M4-10、typed-hir.md §四.4、
RFC-M4-01、`docs/arch/x1-t0-plan.md`

## 一、输入特征

X1 要求 `tricpp`（`cpp/c`）在 `TRV_CPP_IR=1` 时把 C++ 直接降成 Typed-HIR，最终 `.trv` 与
C 文本路径（`tricpp → C → trirv_cc → .trv`）逐字节相同。T0 最小源例（`test48_div_zero.cpp`）降级 C 是
5 行：`int main(void) { int z = 0; return (7 / z); }`——一个函数、一个局部、一条赋值、一个二元
运算、一条返回。它已是现有 `HirOp`/`HirStmtOp` 能表达的全部形状。

规模（按 `M4-TYPE-MAP-FEASIBILITY.md` §六口径实测，正例 42/5/7/6/17 = 77）：

| 级 | 文件 | 函数 | 降级 C 规模 | C 侧 `TRV_HIR_EXPR=1` 双轨覆盖 |
|---|---|---|---|---|
| T0 | 42 | 206 | 1,012 行、47 struct、105 顶层对象、47 字符串（全在 `_ti` 数组） | 188/206 = 91.3%（27 文件全 IR、15 文件部分） |
| T1 | 5 | 33 | — | 33/33 |
| T1p | 7 | 34 | — | 33/34 |
| T2 | 6 | 47 | — | 47/47 |

T0 的 18 个回退函数集中在聚合体按值传参/返回、`var-local:agg`、`bin:mul-lit-chain`、
`incdec` 等（详见 `x1-t0-plan.md` §1.2）。

## 二、现有契约为什么表达不了

节点种类够（[`ir-coverage-x0.md`](../arch/ir-coverage-x0.md)：28 种 AST 全可映射，除异常外不需新节点），
缺的是**生产者–消费者边界**与**若干契约字段**。行号取 HEAD `7899e79`：

1. **无外部消费者**。`cc/cc.c` 的 `parse_program`（:18086）→ `lower_function_now`（:16121）→
   `gen_func`（:14955）→ `gen_stmt_r`（:12612）只吃 C AST。`hir_tree_lower`（:13875）、`hr_lower`
   （:14615）、`hr_emit_expr`（:14087）、`hr_build_slots`（:14856）、`gen_tree_body_via_hir`
   （:14938）全是文件内 `static`；`cc/hir.h:222-227` 的 `HirModule` 没有构造者、没有消费者；
   `main`（:17958）无 `.hir`/`--hir` 输入模式；`cc/hir.c:215` `hir_verify` 返回 `-1`。
2. **无序列化格式**。`tricpp` 与 `trirv_cc` 是两个进程；`HirNode`/`HirFunction`/`HirModule` 只在
   内存里存在过。
3. **`tricpp` 未链 `cc/hir.c`**。`tests/_build_cache.py:99-100`、`tests/selfhost_build.py:58-62`、
   `tests/selfhost_l2_tcc.py:61-63`、`tools/gate_diff.sh:41` 的构建列只有 `cpp/c/*.c` +
   `cc/type.c` + `cc/arena.c`；`hir_conv_classify`（判据 5 的唯一入口）在 `cc/hir.c` 里够不着，
   生产者若自带一份转换语义违规。
4. **模块级表缺失**。`HirModule`（`cc/hir.h:222-227`）只有 `fns`、`objs`；缺完整 struct 布局表
   （`tricpp` 的类 `TypeStruct` 不完整、成员布局在 sema `ClassInfo`）、字符串池对象（T0 的 `_ti`
   是 `char[]` 全局，但 T2 有通用字符串字面量）、参数名、链接名/别名。
5. **槽表与节点编码未入契约**。`HirSlot`（`cc/hir.h:190-194`）只有 `ty/kind/align`，槽号现等于
   `CG.LOC` 下标（`cc/cc.c:14846-14866`），隐藏槽（`__sretptr`、VMT stride、`__argbase`）与槽序
   未写；此外发射器依赖 7 处私下编码：`H_S_STORE.c` 声明初始化标记（`cc/cc.c:13908`）、
   `H_S_EVAL.sub=1/2`+`u.slot=±1` 自增（:13867）、`H_S_STORE.sub=1` 解引用地址（:13861）、
   `H_CONST.sub=-1` sizeof 折叠（:14648）、`H_BIN.sub=-1` 三目（:14659）、`H_CALL.sub=1` 间接调用
   （:14696）、`H_BIN.sub=-2` rwcopy（:14728）。外部生产者照 `cc/hir.h` 写不出这些。
6. **整函数驱动缺入口**。`gen_func` 的帧布局还依赖 AST 侧 walker（`collect_decls` :12932、
   `max_args`、`call_argblk_walk`、`sret_slot_walk`、`farith_slot_walk`、`collect_fn_consts`）；
   `hr_emit_expr` 只发一条 `HirNode`，没有「按 `HirFunction` 建帧并发函数」的公开路径。

## 三、建议的变更

建议采用**规范文本 HIR + `trirv_cc --hir` 输入模式**（方案 B；A/C/D 对比见
[`x1-t0-plan.md`](../arch/x1-t0-plan.md) §二）：

```text
tricpp (TRV_CPP_IR=1) ──写──► in.hir (HIR 1 文本)
trirv_cc --hir in.hir out.trv [-l lib.trvo]
  hir_io 流式读 → HirModule + 类型/struct/对象/字符串表
  → gen_func_hir（按 HirSlot 建 CG.LOC，复用帧布局/寄存器分配/序言尾声）
  → 既有 hr_emit_expr → 既有 assemble/write_trv2
```

**请求 M3 侧的消费者落点（同一批，提交带 `RFC-M4-02`）**：

| 位置 | 内容 |
|---|---|
| `cc/hir.h` | 不扩 `HirStmtOp`、不新增构造器函数符号（RFC-M4-01 §七-1 的 +840k 台阶）。把 §二-5 的 7 处节点编码与 `HirSlot` 槽序（形参→隐藏 sret/argbase→局部）写进注释契约；`HirModule` 增补 `types`/`strings` 表字段（或独立 `HirProgram` 容器），形态以 M3 侧复核为准 |
| `cc/` 新文本读取器 | 解析 `HIR 1` 文本为内存 `HirModule`；流式按函数读（`ir-heap-probe.md`：整程序驻留 11.5%–19.1% 不可接受）；只接受契约内 op/sub/字段，未知即报错，无静默回退 |
| `cc/cc.c` `main` | 识别 `--hir`（或等价输入模式），跳过 C 预处理/词法/语法；全局对象/字符串布局仍走既有 `assign_glob_addrs`/`gen_glob_data`/`reloc_resolve`；**CC 侧开关对应**：`--hir` 模式即 C 侧 `TRV_CPP_IR` 的消费端开关（`TRV_CPP_IR=1` 是 tricpp 生产者侧变量，`--hir` 是 trirv_cc 消费者侧唯一入口，不新增环境变量别名） |
| `cc/cc.c` `gen_func_hir` | 按 `HirFunction.slots` 建 `CG.LOC`，复用 `gen_func` 的帧公式、寄存器分配、序言/尾声、参数装载、`A0_DIRECT`/`FUNC_EPILOGUE`；函数体走既有 `hr_emit_expr`；标签创建顺序与 C 路径一致 |
| `cc/hir.c` | 把 `hir_conv_classify` 保持在唯一入口；**按用户 2026-12-17 裁决纳入「HIR 暴露接口」最小集：`hir_verify` 真实现（至少 T1–T5/T9/T10 的最小类型关口，读 `HirFunction` 的 `ty/slots/body`，违规返回条数；完整 T6–T8/T11/T12 仍归 M3-10 F4）》——不再是 stub 返回 `-1`；`HirModule` 构造 API 同 `cc/hir.h` 行 |
| 构建 | `cc/hir.c` + `wide.h` 链进 `tricpp`（`tests/_build_cache.py` `SHARED_SRCS`、`tests/selfhost_build.py`、`tests/selfhost_l2_tcc.py`、`tools/gate_diff.sh`），使生产者能调用 `hir_conv_classify` 并共享 `Type` ADT |
| 依赖 | 敷设型 `gen_func_hir` 需要 `hr_emit_expr` 本身已覆盖 T0 全部形状——当前 T0 18 个回退函数需先由 M3 F3-a 余下片或 T0c 处理（见 §五） |

**文本格式示意（`HIR 1`，一节一记录，便于 diff；具体拼写由 M3 侧定稿）**：

```text
HIR 1
TYPE 1 int
TYPE 2 ptr 1
STRUCT Vec 18 2:9:VAL
STR 0 7 "Vec"
GLOB Vec_ti 8 0 1 0 5665630000000000  # name size align is_static is_extern hex
FUNC main 0 0                     # name is_static no
SLOT 0 local 1 9                  # slot kind type align
LOCAL 2 0 0                       # slot name? / flags
CONST 1 0                         # value
STORE 2 1                         # dst src
RET 2
ENDFUNC
```

## 四、对 C 侧的影响

| 判据 | 结论 | 证据 |
|---|---|---|
| 1 C 侧产物不变 | 未测 | 本 RFC 只提需求；消费者落地批须跑 diffid 48/0 + 4/4 + ASan/UBSan 0、L3 固定点、`hir_dual` 829/0（ABI-1a 后）、Golden 130 20/0 |
| 2 堆不越线 | 条件绑定（2026-12-17 实测修订） | 当前自举峰值 21,518,982 = 42.81%（ABI-1a 后）；≤48.5% 余量 2,860,082。文本读取器 + `gen_func_hir` 约 300–600 净行，按 720–1,940 tryte/行估约 +0.43M…+1.16M（中位 +0.86M）。**实测修订（见条件 4）**：首批 T0a 源码净增 649 行（全源码口径；消费侧 `cc/cc.c`+`cc/hir.c` 净增 528、增删合计 538）/ 21,518,982 → 22,162,347（= 44.09%，Δ +643,365 = 991 tryte/行）；大请求站点 18 个不变（无新 G-ALLOC-CLIFF 站点）、绝对峰值 ≤48.5% 且距红线有 2.97M。落地批以 `selfhost_heap.py` + `heap_phase_probe.py` 实测入账（M3 侧写账本） |
| 3 合自举子集 | 未测 | 需求约束：纯 ISO C、无 VLA、无二元位运算、不引自举链接单元外符号、单函数 ≤500 行；`tricpp` 三列（宿主/tri-tcc/guest）与 `selfhost_l2_tcc.py` 须过。`HirNode` 布局 V1（10 字）由 `ir-heap-probe.md` 实测；不是本 RFC 的新增 |
| 4 有生产者也有消费者 | 方案绑定，未落地 | 生产者 M4：`cpp/c` 的 `.hir` 写出；消费者 M3：`trirv_cc --hir` 读入 + `gen_func_hir`；同批合并、提交带 `RFC-M4-02` |
| 5 不新增第二套语义 | 方案满足，未测 | 转换判据只用 `hir_conv_classify`（`cc/hir.c`，经构建链入 `tricpp`）；布局/帧/寄存器分配复用 `gen_func` 与 `type.c`；发射复用 `hr_emit_expr`；生产者不自带折叠/布局/转换 |
| 6 带回归护栏 | 设计已定，落在 `tests/cpp_ir_dual.py` | 模式 0/1 最终 `.trv` 逐字节相同；`CPPIR fns/nodes` 与 `HIRCONS fns/nodes` 计数断言、模式 0 无 `CPPIR`、模式 1 无 `.c`；负例与变异红（详见 `x1-t0-plan.md` §四）。测试文件归 M4 侧，落地批同提交 |

## 五、替代路径

- **留在 C 文本路径**：`TRV_CPP_IR=1` 不加实义逻辑或自动回退 C 文本 → X1 不存在，且是 G-NOT-VACUOUS
  明确禁止的假绿。代价：X1 合同无法满足。
- **进程内链接（方案 A）**：把 `cc/cc.c` 的发射器抽成库让 `tricpp` 直接调。代价：18k 行 unity +
  多处全局态解耦，三列自举与堆都重做，远超本阶段预算；不建议。
- **二进制 `.hir`（方案 C）**：同 B 的 M3 成本，但不可审阅/diff，无收益。
- **只用 `TRV_HIR_EXPR=1` 双轨替代直出**：那是 C AST→HIR 的自比，不是 `tricpp` 直出，不满足合同。
- **推迟 X1 到 M5**：蓝图原计划。代价：X1/X2/W4 全阻塞，且 M3 F3 已把前置做完，M4 只能在 `cpp/`
  加一个无法执行的开关——仍属空壳。

## 六、裁决记录

| 日期 | 裁决 | 理由 | 落地提交 |
|---|---|---|---|
| 2026-12-17 | 草案（提交待 M3 侧复核） | 无消费者边界，M4 无法非真空开工 | —— |
| 2026-12-17 | **受理（条件绑定实现批次）** | M3 侧复核六项通过（见 §七）；首批 = T0a 楔子 `test48_div_zero`，生产者与消费者同批 | —— |
| 2026-12-18 | **T0a/T0b-1/T0b-2 落地** | 生产者+消费者同批三笔（`4eb4f94` 楔子 / `6a7055e` 模块装载器+gen_func_hir+生产者 13 文件 / `643db93` 生产者 14 文件+准入门禁 `cpp_ir_gate.c`+装载器形态检查）；27 文件/124 函数/2195 节点两轨逐字节相同（`cpp_ir_dual` 541/0）；堆 23,059,926 = 45.90%（条件 2 逐批在闸） | `4eb4f94`、`6a7055e`、`643db93` |

## 七、复审记录（2026-12-17，M3 侧）

**裁决：受理（条件绑定实现批次）。** 依据：本 RFC 的 §三 消费者落点与 §四 判据表；
提交基线 `1b6821c`（ABI-1a，X1 491/513 = 95.7%，`hir_dual` 829/0，堆 21,518,982 = 42.81%）。

### 7.1 复核要点逐条

| # | 复核要点 | 结论 | 核对依据 |
|---|---|---|---|
| 1 | 范围合理性（只解决 T0 前置，不重写 HIR 架构） | **通过** | §二 罗列的是消费者边界、序列化格式、构建列与契约字段缺口；§三 方案 = 规范文本 `HIR 1` + `trirv_cc --hir`，复用既有 `HirModule`/`hr_emit_expr`/`gen_func` 帧布局；不扩 `HirStmtOp`、不新增构造器函数符号（RFC-M4-01 §七-1 +840k 台阶） |
| 2 | `hir_verify` 真实现（接口、范围、T1–T5/T9/T10 验收标准清晰） | **通过** | §三 `cc/hir.c` 行已纳入最小集（T1–T5/T9/T10，完整 T6–T8/T11/T12 仍归 M3-10 F4），不再是 stub 返回 `-1`；接口沿用 `cc/hir.h:257` 的 `int hir_verify(const HirFunction *fn, HirDiag *dg)` 签名，违规返回条数；`HirFunction` 的 `ty/slots/body` 已在契约内 |
| 3 | `--hir` 消费端唯一入口（不新增环境变量别名） | **通过** | §三 `cc/cc.c main` 行明确：`--hir` 是 trirv_cc 消费端唯一入口；`TRV_CPP_IR=1` 仅作 tricpp 生产者侧开关，不新增环境变量别名 |
| 4 | `HirModule` 构造 API（生产者接口够用，不需 T1 才需要的节点） | **通过** | §三 `cc/hir.h` 行允许增补 `types`/`strings` 表字段或独立容器（形态由 M3 侧在实现批定形）；不引入 T1 才需要的 C++ 特定 IR 节点；槽序与 7 处私下节点编码在实现批写入 `cc/hir.h` 契约注释并同步 `typed-hir.md` |
| 5 | T0 最小可行范围（不把 T0–T2 全塞进来） | **通过** | 首批只做 T0a 楔子 `test48_div_zero`（1 文件 / 1 函数 / 1 局部；`H_CONST/H_LOCAL/H_BIN/H_S_STORE/H_S_RETURN`）；T0b/T0c 后续按实测边际推进，T1/T1p/T2 不进首批。ABI-1a 后 T0 覆盖 190/206 = 92.2%（16 回退），楔子仍 1/1 |
| 6 | 不碰的边界（不涉异常展开、不涉 C++ 特定 IR 节点、不涉 W4 删 `cpp/src`） | **通过** | §五 替代路径与 §三 范围均未包含异常展开（RFC-M4-01 另批）、C++ 特定节点、W4 目录退役；`tricpp` 默认输出 C 文本不变（X1 开关缺省 0） |

### 7.2 受理条件（实现批次必须同时满足）

1. **生产者 + 消费者同批、同一提交带 `RFC-M4-02`**：M4 侧 `cpp/c` 的 `.hir` 写出（`TRV_CPP_IR=1`）+
   M3 侧 `cc/hir.h`/`cc/hir.c`（`hir_verify` 最小真实现）、`cc/hir_io` 文本读取器、`cc/cc.c` 的 `--hir`
   入口与 `gen_func_hir`；落地的首批只做 **T0a 楔子 `test48_div_zero`**。
2. **`hir_verify` 最小真实现是首批交付的一部分**：T1–T5/T9/T10 落地；返回违规条数（0 = 良型，>0 =
   违规数），不得再返回 `-1`；接口签名保持 `cc/hir.h:257`；消费者 `--hir` 路径须对每个 `HirFunction`
   调 `hir_verify`、违规非零失败且不写 `.trv`（负例入 `tests/cpp_ir_dual.py`）；每条规则有负例与
   变异红自证。
3. **防真空（G-NOT-VACUOUS）**：`tests/cpp_ir_dual.py` 的启用断言（`CPPIR fns/nodes`、`HIRCONS
   fns/nodes`，mode 0 无 `CPPIR`，mode 1 不写 `.c`）与最终 `.trv` 逐字恒等同时为绿；禁止静默回退
   C 文本；负例（畸形/未知 op/类型违规 `.hir` 拒绝）与变异红。
4. **堆（2026-12-17 修订，A 选项）**：每片预算按 `净增源码行 × 1,940 tryte/行`（§五 估算上界系数）估算；
   实测不得超估算上界 × 1.2（超 = 有非线性的隐性成本，停下按 G-ALLOC-CLIFF 排查回报）；且**绝对峰值 ≤48.5%**
   （当前 21,518,982 = 42.81%；红线 50% 与 49% 暂停带不动）。按三类预算数字实测入账
   （`selfhost_heap.py` + `heap_phase_probe.py`）；不得扩 `HirStmtOp`、不得新增构造器函数符号。
   — — 原「首批增量 ≤200k tryte」作废：§五 估算 300–600 行 × 720–1,940 = +0.43M…+1.16M，不可能 ≤200k，
   属起草时 §五 与条件 4 的内部矛盾；首批 T0a 实测源码净增 649 行（654 增/5 删；消费侧 `cc.c`+`hir.c` 净增 528，增删合计 538）→ +643,365（991 tryte/行，落在估算区间内），
   按修订口径通过：649 × 1,940 = 1,259,060 上界 × 1.2 = 1,510,872 ≥ 643,365（取最窄消费侧净增 528 亦得 1,229,184 ≥ 643,365）；绝对峰值 44.09% ≤48.5%。
5. **构建列**：`cc/hir.c` + `wide.h` 链进 `tricpp` 的四个构建列（`tests/_build_cache.py` `SHARED_SRCS`、
   `tests/selfhost_build.py`、`tests/selfhost_l2_tcc.py`、`tools/gate_diff.sh`）同批更新；三列与
   `selfhost_l2_tcc.py` 须过。
6. **失败整批回滚**：任一门禁失败回滚整个批次，不得只留一侧或部分文件；不降级为「terminate 也算过」
   或「回退 C 文本也算过」。
