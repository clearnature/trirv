# TriRV40G（`tri_rv40g`）测试矩阵目录

本目录预留给该 Profile 的独立软件矩阵（ISA/VM/ABI/编译器/负例）。

- 当前 Profile 状态：`partial`（部分可用（TriRV40 已实现子集））
- 通用目录/目标绑定测试：`tests/vm_target_layout.py`
- 共享测试入口与 runner 注册：待逐个 Profile 实现后接入；当前不放置伪 PASS 用例。
