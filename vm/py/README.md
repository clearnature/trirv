# `vm/py` —— PyVM（Python 参考实现）

本目录是 TriRV 的 **Python 参考引擎**，对应独立验证中的“可读、可审计、可快速差分”一侧；
高性能侧在 `vm/c/`（CVM）。

- 引擎：`vm.py`（当前 TriRV40 参考实现：TRV1 槽制/TRV2 流制、CSR/异常、浮点、AMP）。
- 入口：`vm.targets.tri_rv40g.VM(...)` / `vm.create_vm("tri_rv40g", ...)`；兼容 `vm.vm.py`。
- 目标绑定：`isa/targets/<id>` 是唯一目标事实；`vm/py` 不得另写 profile 常量。
- 当前边界：仅 TriRV40 子集可运行，其余 6 个 Profile 为 `planned`；数据常量（`XLEN/MOD/HALF/NREG/WORD_TRYTES`）已从 `isa/targets` 的 `tri_rv40g` 派生（40-等价），但指令编码/特权/扩展仍需完整多 Profile 参数化（P1-6b/P1-3）。
- 性能口径：PyVM 仅用于参考/差分/小步数验证；不以 PyVM 的宿主速度冒充 CVM 或硬件性能。

## 与 CVM 的关系

- `vm/py/vm.py` 与 `vm/c/vm.c` 是两套独立语言实现，语义由 `isa/targets` + 规范/golden 差分约束；
- 后续增补 Rust/其他语言时放到 `vm/<lang>/`，共享 `isa/targets` 与对拍矩阵；
- `vm/core` 只做语言中立目标运行时/入口，不承载具体语言的执行引擎。
