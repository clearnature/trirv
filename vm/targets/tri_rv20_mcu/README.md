# TriRV20-MCU VM 目标（`tri_rv20_mcu`）

- **状态**：`planned`（规划/未实现）
- **WidthFamily / XLEN**：20 trit / 20 trit = 4 tryte/word
- **寄存器数**：16（P0-1 冻结）
- **特权模式**：M/U
- **扩展/模块**：与 20E 相同的 ISA 集合（TI-E、TM、TT、T-PACK、T-LIT、TC、M/U；不新增指令）；平台约定（中断/外设/ACLINT/Timer）在 notes，不占 extension_modules；PMP 后置 v2.0
- **VM 入口**：`from vm.targets.tri_rv20_mcu import VM`（或 `vm.create_vm("tri_rv20_mcu", ...)`）
- **目标事实单一真源**：`isa/targets/tri_rv20_mcu/__init__.py`
- **共享执行入口**：`vm/core/`

## 说明

- 本目录以 TriRV40 的既有 `vm/py/vm.py`（兼容 `vm/vm.py`）/ `vm/c/vm.c` 为蓝本建立统一入口；**不复制**执行引擎。
- 当前只有 `tri_rv40g` 绑定现有 TriRV40 子集（`implementation_status=partial`）；其余 6 个 Profile 仅为目录/目标描述骨架，调用 `VM(...)` 会明确抛出 `ProfileNotImplementedError`。
- 未实现字段：TI-E 16 GPR 编码、中断/外设/ACLINT/Timer 平台约定、20-trit 数据通路
- P0-1 D3/D-1（2027-01-02 用户决策）：TriRV20-MCU = 基于 20E 的平台 Profile；ISA 与 20E 相同（nreg=16、TI-E + TM + TT + T-PACK + T-LIT + TC + M/U），不新增指令；附加中断/外设/ACLINT/Timer 平台约定（平台约定不是新 ISA）；PMP 同 D1 后置 v2.0；无 PMP 下 U-mode 为逻辑 U 态（CSR 权限 + trap 目标），不提供物理内存隔离保证；当前无实现。
- 规范依据：`docs/ADR-61-multitarget-family-architecture.md` D-61-F、`docs/isa/trirv-isa-spec-v1.0.md` §12。
