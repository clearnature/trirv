# TriRV20-MCU VM 目标（`tri_rv20_mcu`）

- **状态**：`planned`（规划/未实现）
- **WidthFamily / XLEN**：20 trit / 20 trit = 4 tryte/word
- **寄存器数**：未冻结（见 pending_fields）
- **特权模式**：M/U
- **扩展/模块**：TI、TM、TT、T-PACK、T-LIT、TC、M/U、PMP
- **VM 入口**：`from vm.targets.tri_rv20_mcu import VM`（或 `vm.create_vm("tri_rv20_mcu", ...)`）
- **目标事实单一真源**：`isa/targets/tri_rv20_mcu/__init__.py`
- **共享执行入口**：`vm/core/`

## 说明

- 本目录以 TriRV40 的既有 `vm/py/vm.py`（兼容 `vm/vm.py`）/ `vm/c/vm.c` 为蓝本建立统一入口；**不复制**执行引擎。
- 当前只有 `tri_rv40g` 绑定现有 TriRV40 子集（`implementation_status=partial`）；其余 6 个 Profile 仅为目录/目标描述骨架，调用 `VM(...)` 会明确抛出 `ProfileNotImplementedError`。
- 未冻结字段：nreg（规范未显式给出，待 P0 冻结）、20-trit 数据通路、PMP 实现
- 规范表要求 TI + TM + TT + T-PACK + T-LIT + TC + M/U + PMP；当前无实现；寄存器数未在规范中显式冻结。
- 规范依据：`docs/ADR-61-multitarget-family-architecture.md` D-61-F、`docs/isa/trirv-isa-spec-v1.0.md` §12。
