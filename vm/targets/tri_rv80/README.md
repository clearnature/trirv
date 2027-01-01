# TriRV80 VM 目标（`tri_rv80`）

- **状态**：`planned`（规划/未实现）
- **WidthFamily / XLEN**：80 trit / 80 trit = 16 tryte/word
- **寄存器数**：32
- **特权模式**：M/U/S/H/VS/VU
- **扩展/模块**：TriRV40A 超集、80-trit satp/PTE 同构扩宽、原生全 64 位覆盖、TF80、TB
- **VM 入口**：`from vm.targets.tri_rv80 import VM`（或 `vm.create_vm("tri_rv80", ...)`）
- **目标事实单一真源**：`isa/targets/tri_rv80/__init__.py`
- **共享执行入口**：`vm/core/`

## 说明

- 本目录以 TriRV40 的既有 `vm/core/vm.py`（兼容 `vm/vm.py`）/ `vm/vm.c` 为蓝本建立统一入口；**不复制**执行引擎。
- 当前只有 `tri_rv40g` 绑定现有 TriRV40 子集（`implementation_status=partial`）；其余 6 个 Profile 仅为目录/目标描述骨架，调用 `VM(...)` 会明确抛出 `ProfileNotImplementedError`。
- 未冻结字段：80-trit 数据通路/算术、80-trit satp/PTE、TF80、TB
- 规范表为 TriRV40A 超集 + 原生全 64 位覆盖 + TF80；当前无 80-trit 数据通路；nreg=32 继承自 40A 规划，待 P0 确认。
- 规范依据：`docs/ADR-61-multitarget-family-architecture.md` D-61-F、`docs/isa/trirv-isa-spec-v1.0.md` §12。
