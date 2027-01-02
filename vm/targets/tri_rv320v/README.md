# TriRV320V VM 目标（`tri_rv320v`）

- **状态**：`planned`（规划/未实现）
- **WidthFamily / XLEN**：320 trit / 320 trit = 64 tryte/word
- **寄存器数**：32
- **特权模式**：M/U/S/H/VS/VU
- **扩展/模块**：TriRV40A、TriRV80、TV（64 B base-243）、512-bit SIMD
- **VM 入口**：`from vm.targets.tri_rv320v import VM`（或 `vm.create_vm("tri_rv320v", ...)`）
- **目标事实单一真源**：`isa/targets/tri_rv320v/__init__.py`
- **共享执行入口**：`vm/core/`

## 说明

- 本目录以 TriRV40 的既有 `vm/py/vm.py`（兼容 `vm/vm.py`）/ `vm/c/vm.c` 为蓝本建立统一入口；**不复制**执行引擎。
- 当前只有 `tri_rv40g` 绑定现有 TriRV40 子集（`implementation_status=partial`）；其余 6 个 Profile 仅为目录/目标描述骨架，调用 `VM(...)` 会明确抛出 `ProfileNotImplementedError`。
- 未冻结字段：TV 向量寄存器/指令格式、320-trit 数据通路、向量 ABI
- P0-1 D4（2027-01-02 用户批复）：仅冻结名称/字段/规划，后置独立项目；TV 向量寄存器/指令格式待独立 ADR；规范表为 TriRV40A/80 + TV（64 B base-243）512-bit SIMD 对标；当前无 TV/向量实现。
- 规范依据：`docs/ADR-61-multitarget-family-architecture.md` D-61-F、`docs/isa/trirv-isa-spec-v1.0.md` §12。
