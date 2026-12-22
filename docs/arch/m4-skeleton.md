# M4 图索引（骨架 → W3.8 正式页）

状态：**W3.8（2026-12-23）完成 M4 清单 14/14 销项**。2026-12-10 的骨架四图已按建筑原则逐块补齐为正式页；
本文件保留为索引入口（不再维护「待建」占位）。口径：语料内已测；详细证据与不变量见各正式页与
[`M4-pending.md`](../M4-pending.md) §W3.8 销项证据。

| 图 | 正式页 | 回答什么 | 不变量/门禁 | 代表检测 |
|---|---|---|---|---|
| 图 1 C23 特性处理阶段分布 + 关键字/属性语义 | [`m4-c23.md`](m4-c23.md) | 每个 C23 特性在 PP/Lex/Parse/类型/布局/Lower/Emit 哪一段处理；关键字/属性逐条陈述/证据/检测 | N-M4-6 | `tests/c11_c23_cc.py` 40/0、`tests/c23_features_diff.py` 63 例、`tests/matrix/c23.c` 12 形状、`tests/corpus/c11_c23/` |
| 图 2 TF45 浮点数据流（Lower 段补全） | [`m4-float-dataflow.md`](m4-float-dataflow.md) | 字面量→类型→F 指令选择/舍入/比较/真值/转换/调用约定→VM/runtime；静态初值与常量折叠边界 | N-M4-1（转 M3） | `tests/matrix/float.c` 10 形状、`cc_float_*`、`float_grid.py`、`cc_fstatic_init.py`、`float_libc_e2e.py` |
| 图 3 musl 兼容层边界（接口盘点 + 不污染核心） | [`m4-musl-boundary.md`](m4-musl-boundary.md) | 核心 9 文件 vs 兼容层；六个接口点 `MUSL-IF-1..6`；单向共享 `cc/declit.c` | N-M4-5 | `tests/musl_boundary_lock.py` 8/0（`--red` 5/0）、`tests/musl_*_e2e.py`、`tests/cc_trvo_link.py` |
| 图 4 ABI 边界（独立页）+ 调试/优化交互 | [`abi-boundary.md`](abi-boundary.md)、[`m4-debug-pass.md`](m4-debug-pass.md) | 五条 ABI 边界（数据模型/调用约定/对象格式/互操作/调试）与 `STD-TRV-ABI-01` 逐条对应；C++ 当前子集（cfront 式）；产物无调试段、调试器读最终产物、Pass 约定 | G-M4-4（C++ 当前子集）、N-M4-2/3/4（转 M3）、N-M4-7 | `tests/abi_lock.py` 40/0、`tests/cc_hir_f4_lock.py` 25/0、`tests/matrix/abi_callconv.c` 10 形状、`tests/t2b3_vroot.py` 45/0、`tests/debug_info_boundary_lock.py` 6/0（`--red` 4/0）、`tests/hir_pass_gate_lock.py` 7/0 |

## 边界说明

- **C++ 侧 ABI 口径**：本仓对象布局/虚表/this/符号是 cfront 式源级约定（虚根前缀头 `__vtbl`@0、
  `__owner`@9、第一位 0 基 `__base`@18），**不是** Itanium C++ 二进制 ABI；当前子集无 EH 展开 ABI。
- **EH**：17 份带异常的 C++ 正例 TU 按 2026-12-22 裁决路径 B（RFC-M4-01 受理状态保留、M5 实现）
  在 [`M4-pending.md`](../M4-pending.md) §待做（M5）逐份登记，不算 M4 销项；X2 默认拒绝、`--text`/`=0` C 文本逃生舱。
- **转 M3 项**：N-M4-1…4、G-M4-1…3 与 G-M4-4 C 侧于 2026-12-14 收回 M3 F1/F4/F5（M4 14 项之外；
  见 [`M3-M4-PARALLEL.md`](../M3-M4-PARALLEL.md)）。
