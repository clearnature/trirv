# TriRV40A VM 目标（`tri_rv40a`）

- **状态**：`planned`（规划/未实现）
- **WidthFamily / XLEN**：40 trit / 40 trit = 8 tryte/word
- **寄存器数**：32
- **特权模式**：M/U/S/H/VS/VU
- **扩展/模块**：TI、TM、TA、TF、TT、T-PACK、T-LIT、TC、Zicsr、Zifencei、M/U、PMP、HS/VS/VU/H、SvT26、SvT32、SvT38、64 PMP、Smepmp、ACLINT、Sstc、AIA、Smstateen、Zicntr、Zihpm、Sscofpmf、Sdext、Sdtrig、SBI、TB、TF-full
- **VM 入口**：`from vm.targets.tri_rv40a import VM`（或 `vm.create_vm("tri_rv40a", ...)`）
- **目标事实单一真源**：`isa/targets/tri_rv40a/__init__.py`
- **共享执行入口**：`vm/core/`

## 说明

- 本目录以 TriRV40 的既有 `vm/py/vm.py`（兼容 `vm/vm.py`）/ `vm/c/vm.c` 为蓝本建立统一入口；**不复制**执行引擎。
- 当前只有 `tri_rv40g` 绑定现有 TriRV40 子集（`implementation_status=partial`）；其余 6 个 Profile 仅为目录/目标描述骨架，调用 `VM(...)` 会明确抛出 `ProfileNotImplementedError`。
- 未实现字段：PMP/Smepmp 数量与权限、TF-full 缺项、S/H/Sv* 实现、TB 定义
- P0-1（2027-01-02 用户批复）：承接 40G 的 PMP/Smepmp 与 TF-full（FSGNJ*/FMIN/FMAX/FCLASS/FMV*/无符号 FCVT/fcsr/fflags/frm），归 v2.0；规范表为 TriRV40G + 完整特权 + Sv* + PMP/Smepmp + AIA/Sstc + TB；当前 M/U-only，不实现。
- 规范依据：`docs/ADR-61-multitarget-family-architecture.md` D-61-F、`docs/isa/trirv-isa-spec-v1.0.md` §12。
