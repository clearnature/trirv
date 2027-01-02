# TriRV20E VM 目标（`tri_rv20e`）

- **状态**：`planned`（规划/未实现）
- **WidthFamily / XLEN**：20 trit / 20 trit = 4 tryte/word
- **寄存器数**：16
- **特权模式**：M/U
- **扩展/模块**：TI-E、TM、TT、T-PACK、T-LIT、TC、M/U（P0-1 D-1 加回 T-PACK/T-LIT/TC；PMP 后置 v2.0）
- **VM 入口**：`from vm.targets.tri_rv20e import VM`（或 `vm.create_vm("tri_rv20e", ...)`）
- **目标事实单一真源**：`isa/targets/tri_rv20e/__init__.py`
- **共享执行入口**：`vm/core/`

## 说明

- 本目录以 TriRV40 的既有 `vm/py/vm.py`（兼容 `vm/vm.py`）/ `vm/c/vm.c` 为蓝本建立统一入口；**不复制**执行引擎。
- 当前只有 `tri_rv40g` 绑定现有 TriRV40 子集（`implementation_status=partial`）；其余 6 个 Profile 仅为目录/目标描述骨架，调用 `VM(...)` 会明确抛出 `ProfileNotImplementedError`。
- 未实现字段：TI-E 16 GPR 编码、20-trit TI-E/TM/TT/T-PACK/T-LIT/TC/M/U、20-trit 数据通路
- P0-1 D3/D-1（2027-01-02 用户决策）：TriRV20E = nreg=16 + TI-E + TM + TT + T-PACK + T-LIT + TC + M/U；T-PACK/T-LIT/TC 是 ISA 扩展、加回 20E；PMP 同 D1 后置 v2.0；无 PMP 下 U-mode 为逻辑 U 态（CSR 权限 + trap 目标），不提供物理内存隔离保证；当前代码硬编码 TriRV40/32 GPR，无实现。
- 规范依据：`docs/ADR-61-multitarget-family-architecture.md` D-61-F、`docs/isa/trirv-isa-spec-v1.0.md` §12。
