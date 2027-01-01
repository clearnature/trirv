# tests/targets —— 按 Profile 的独立软件矩阵

每个 `<id>/` 对应一个 Profile 的独立验证落点（ISA/VM/ABI/编译器/负例）。

当前阶段（P1-6 第一批）只建立目录与状态说明；通用目录/命名/绑定/兼容契约测试在
[`../vm_target_layout.py`](../vm_target_layout.py)。各 Profile 的矩阵在实现/参数化后逐个接入，
未实现的 Profile 不放伪 PASS 用例。
