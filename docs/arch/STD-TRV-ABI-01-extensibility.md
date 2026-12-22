# STD-TRV-ABI-01 扩展条款（RF-1 预留 3，只文档化）

状态：**RF-1 文档（2026-12-22；只文档化扩展程序，不改 ABI 表/规范/测试）** ｜ 来源：ADR-59 预留 3、[`workstreams.md`](workstreams.md) RF 线 ｜ 相关：`abi/abi.json`、`tests/abi_lock.py`、`docs/ARCH-ROUTE-B-BLUEPRINT.md` §`STD-TRV-ABI-01`

## 一、结论（不做 / 要做）

- **不做（现在）**：不改 `abi/abi.json` 任何字段/数值，不改蓝图 `STD-TRV-ABI-01`，不改 `tests/abi_lock.py` 期望，
  不加入胖指针、Rust enum 布局、`dyn Trait`、drop 标志、panic 出口、生命周期边界等 Rust 条款；**ABI 语义不变**。
- **要做（本页）**：把未来新增/修订 ABI 条款的唯一程序与三面同步清单写清；RF-2（M6）只冻结契约，不实现。

## 二、现状（`abi/abi.json`，2026-12-22 核对）

- 规范名 `STD-TRV-ABI-01`，`version: 1`，`date: 2026-12-14`，`status: extracted; every number is probe-checked by tests/abi_lock.py`。
- 顶层：`machine`（`trits_per_tryte` / `trytes_per_word` / `trits_per_word` / `tryte_states` / `word_wrap`）、
  `types`（`char`/`_Bool`/`short`/`int`/`long`/`long long`/`float`/`double`/`long double`/`pointer`）、
  `aggregate`（`member_align_default` 等）、`bitint`、`bitwise_golden`（11 条目标模型黄金例）、
  `calls`（`scalar_args`/`stack_arg_align_trytes`/`variadic`/`aggregate_return`/`vla_and_vmt_stride`）、
  `diagnostics`（`codes: E0/N8/K1/K2/K3/R1`、`array_dim_max: 4782969`）。
- 三面锁：`tests/abi_lock.py`（2026-12-22 实测 **40/0**，带 `--red` 三面各一变异）核对
  ① 文本面 = 蓝图 `### STD-TRV-ABI-01` 一节的度量与黄金表；② 实测面 = 被测编译器编探针、VM 退出码；
  ③ 自洽面 = 数值关系（如 `char.max = 3^5 - 1`）。表是本规范机读形态，不是第二份规范。
- 相关目标事实：45-trit 字、9 tryte/字、3^5 = 243 tryte 状态；TF45 raw 浮点模型；本征 `& | ^ << >>` 三值语义
  （如 `1<<1=3`）；不得拿宿主二进制 C 结果反推 ABI 语义。

## 三、扩展/修订程序（必须走）

1. **先 RFC**：ABI 增删改（含对齐、调用约定、类型度量、诊断码、位运算黄金例）先立 `docs/rfc/` 条目并获 M3 侧受理；
   普通代码改动不得绕过（`docs/rfc/README.md`「ABI 变更类」）。
2. **同批三面 + 锁**：更新 `abi/abi.json`、`docs/ARCH-ROUTE-B-BLUEPRINT.md` 的 `STD-TRV-ABI-01` 文本、
   `tests/abi_lock.py` 期望/变异；三面任何一面不同即必须红。若只改 JSON 不改文本/实测 = 假绿。
3. **影响面核对**：C/C++ 前端/HIR 类型与布局（`cc/type.c` / `cc/hir.c`）、HIR 文本 `HIR 1`（`RFC-M4-02`）、
   TRVO/TRV2 编码与链接器、`cc/libc.c` 运行库、TF45/浮点搬运与 `abi_lock` 探针；记录在 RFC 判据 1/2/5/6 下。
4. **验证**：`tests/abi_lock.py`（含 `--red`）、HIR 双轨 `hir_dual` / `cpp_ir_dual`、`diffid` 52/52+4/4+ASan 0、
   `selfhost_heap` 实测、L3 固定点与全量门禁；不得只靠宿主 clang 对拍。
5. **RF-2 冻结 ≠ 实现**：以下候选契约只在 RF-2（M6）文档表里冻结，**不能**因此写入 `abi/abi.json` 或加代码：
   胖指针布局、Rust enum 布局、`dyn Trait` 表示、drop 标志、panic/unwind 出口、生命周期边界、无 GC 下的边界。
   要进入 ABI 表必须另立 RFC 并按 §三 验收。

## 四、已知边界（不冒充扩展条款）

- 当前 ABI 表覆盖 C/C++ 目标模型已锁部分；Rust 布局与运行期机制无字段、无探针、无验证。
- `TY_ERROR` / `TY_OPAQUE` / `TypeClass` 是编译器宿主内部结构，不是 ABI 表条款；不得用它们冒充已承诺的布局。
- 平台/运行时边界：guest 无 `fork/exec/pipe/getdents` 等；OS 服务不在本 ABI 扩展范围内。
