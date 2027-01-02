# TriRV40G VM 目标（`tri_rv40g`）

- **状态**：`partial`（部分可用（TriRV40 已实现子集））
- **WidthFamily / XLEN**：40 trit / 40 trit = 8 tryte/word
- **寄存器数**：32
- **特权模式**：M/U
- **扩展/模块**：TI、TM、TA、TF、TT、T-PACK、T-LIT、TC、Zicsr、Zifencei、M/U（P0-1：不含 PMP）
- **VM 入口**：`from vm.targets.tri_rv40g import VM`（或 `vm.create_vm("tri_rv40g", ...)`）
- **目标事实单一真源**：`isa/targets/tri_rv40g/__init__.py`
- **共享执行入口**：`vm/core/`

## 说明

- 本目录以 TriRV40 的既有 `vm/py/vm.py`（兼容 `vm/vm.py`）/ `vm/c/vm.c` 为蓝本建立统一入口；**不复制**执行引擎。
- 当前只有 `tri_rv40g` 绑定现有 TriRV40 子集（`implementation_status=partial`）；其余 6 个 Profile 仅为目录/目标描述骨架，调用 `VM(...)` 会明确抛出 `ProfileNotImplementedError`。
- P0-1（2027-01-02 用户批复）：40G v1.0 不含 PMP（PMP/Smepmp 归 40A/v2.0）；TF = 当前已实现 TF 核心 + FMA 8 条，TF-full 缺项归 40A/v2.0；U-mode 是逻辑 U 态（CSR 权限 + trap 目标），不提供物理内存隔离保证。A 已补齐 11 条；状态保持 partial 直到 P1-0 软件基线收口；不能声称完整 40G。
- 规范依据：`docs/ADR-61-multitarget-family-architecture.md` D-61-F、`docs/isa/trirv-isa-spec-v1.0.md` §12。
