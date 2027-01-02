# TriRV20-MCU（`tri_rv20_mcu`）测试矩阵目录

本目录预留给该 Profile 的独立软件矩阵（ISA/VM/ABI/编译器/负例）。

- 当前 Profile 状态：`planned`（规划/未实现）
- P0-1 D3/D-1：20-MCU 是基于 20E 的平台 Profile（nreg=16；ISA 与 20E 相同、含 T-PACK/T-LIT/TC，不新增指令；平台约定为中断/外设/ACLINT/Timer）；PMP 后置 v2.0。
- 通用目录/目标绑定测试：`tests/vm_target_layout.py`
- 共享测试入口与 runner 注册：待逐个 Profile 实现后接入；当前不放置伪 PASS 用例。
