# TriRV 多硬件家族目标模型（P1-1）

状态：**P1-1 落地（2027-01-02）**；单一真源为 [`isa/targets/`](../../isa/targets/)。
依据：[ADR-61](../ADR-61-multitarget-family-architecture.md)、[P0 冻结文档](trirv-multitarget-p0-freeze.md) §2、[ISA 规范 §12](trirv-isa-spec-v1.0.md)。

## 1. 四层模型与单一真源

| 层 |  Python 类型/入口 | 字段 |
|---|---|---|
| ProfileSpec | `isa/targets/spec.py` + `isa/targets/tri_rv*/__init__.py` | `id/name/xlen_trit/word_trytes/nreg/extension_modules/privilege_modes/implementation_status/vm_available/pending_fields/notes` |
| WidthFamily | `WidthFamily` + `width_family_of(profile)` | `xlen_trit/word_trytes/nreg/nreg_field_trits/instr_width_trits/long_instr_width/imm7_trits/imm13_trits/freg_count/signed_encoding`；派生 `mod_x=3**xlen_trit`、`half_x=(mod_x-1)//2` |
| TargetABI | `TargetABI` + `target_abi_of(profile)` | `char_trytes/int_trytes/ptr_trytes/long_long_trytes/align_trytes/stack_growth/stack_align_trytes/vla_align_trytes/arg_regs/ret_regs/syscall_abi/binary_c_mode` |
| BackendTarget | `BackendTarget` + `backend_target_of(profile)` | `target_id/backend/default/vm_target/object_format/codegen` |

- **ProfileSpec 是唯一事实主表**；WidthFamily/TargetABI/BackendTarget 是由同一 Profile 派生/携带的类型化视图，不另写第二份 xlen/nreg/扩展常量。
- 当前 **仅 TriRV40G** 冻结了完整 WidthFamily/ABI/BackendTarget（依据当前实现与 ISA 规范 §10：`char=1`、`int/ptr/long long=8`、对齐 8、栈向高、VLA 8、a0–a7 参数、a0/a1 返回、`ecall` syscall、默认 `native` binary-C 模式；`stack_align_trytes=None` 表示当前不强制栈对齐）。
- **未获 D-1/D-2/D-4/子 ADR 冻结的字段保持 `None`/`pending`**：20E/20-MCU 的寄存器字段宽度/指令字宽/ABI/平台约定细节、80/320V/640V 的宽度/ABI/向量细节均在 `pending_fields`，本模块不推测填写；D-1 已冻结的 20E/20-MCU ISA 集合继续以 `extension_modules` 为唯一真源。

## 2. 校验器（非法组合拒绝）

`isa/targets/spec.py` 在构造时强制校验：

- `xlen_trit` 为 5 的正整数倍、`word_trytes*5 == xlen_trit`、`nreg` 严格为正；
- `WidthFamily`：`nreg_field_trits` 必须能装下 `nreg`（`3**f >= nreg`）；`long_instr_width >= instr_width_trits`；`imm7/imm13` 不超过 xlen；`signed_encoding` 固定 `trit3-complement`；
- `TargetABI`：各宽度/对齐为正、`stack_growth in {up,down}`、参数/返回寄存器非空且不重复、`binary_c_mode in {native,binary_c}`；`abi.ptr_trytes == word_trytes`；
- `BackendTarget`：`target_id` 必须等于 Profile id；只有非 `planned` 且 `vm_available` 的 Profile 可标 `default=True`；
- 可运行 Profile（`partial`/`implemented` 或 `vm_available=True`）必须给全 WidthFamily/ABI/BackendTarget 字段，否则拒绝；
- `validate_registry(profiles)` 校验 id/规范名唯一、恰好 1 个 default target，且 default target 非 planned、可运行。

当前校验：**P1-1 目标布局测试 132 PASS / 0 FAIL**（`tests/vm_target_layout.py`）；`tests/vm_misa.py` 21/0；`tests/vm_target_matrix.py` 13/0。

## 3. 生成器与生成物

`isa/gen_target_params.py` 从 `isa/targets` 确定性生成：

| 生成物 | 用途 |
|---|---|
| [`tests/targets/target_params.json`](../../tests/targets/target_params.json) | 7 Profile 的宽度/ABI/后端/扩展/待定字段测试参数表（schema `trirv-target-params-v1`） |
| [`vm/c/target_params.h`](../../vm/c/target_params.h) | C 侧 `TrvTargetParams` 表（未冻结字段用 `-1`/`NULL` 表示） |

- `python3 isa/gen_target_params.py` 重写；`--check` 漂移检查（当前 OK，7 Profile）。
- 既有 `isa/gen_cvm_targets.py` 继续从同一 `isa/targets` 生成 `vm/c/cvm_targets.h`；当前 `--check` OK。
- **边界**：P1-1 不改 ISA/VM 执行行为，40 golden 与双 VM 差分保持逐字节不变；真正的编译器/VM 参数化由 P1-2/P1-3 消费本模型。
- **全量回归（P1-1 + P1-5d/e/g 工作树）**：`timeout 1800 python3 tests/run_all_tests.py --tier 1` → **313 套 / 312 PASS / 0 FAIL / 1 XFAIL**（T6b；1307.9s）；`vm_target_layout` **132/0**、`vm_misa` **21/0**、`vm_target_matrix` **13/0**。
- **L3 未收敛**：100e9 步仍撞帽（见 [P1-0-baseline.md](P1-0-baseline.md) §9 / [l3-step-budget.md](../arch/l3-step-budget.md) §17）；P1-1 未把它当作已通过。
