# TriRV VM 多 Profile 目录（P1-6 第一批）

状态：**目录/目标描述/入口骨架已建立；仅 TriRV40G 可绑定现有 TriRV40 子集**，其余 6 个 Profile 明确为规划/未实现（调用 `VM(...)` 抛 `ProfileNotImplementedError`，不静默降级）。

规范依据：[ADR-61](../docs/ADR-61-multitarget-family-architecture.md) D-61-F、[ISA 规范 v1.0 §12](../docs/isa/trirv-isa-spec-v1.0.md)、[排期 P1-6](../docs/isa/trirv-multitarget-schedule.md)。

## 目录

```text
isa/targets/<id>/__init__.py     # ProfileSpec 单一真源（宽度/寄存器/扩展/状态）
isa/targets/__init__.py          # 7 Profile 注册表（get_profile/list_profiles）
vm/core/vm.py                    # 共享执行引擎（当前 TriRV40 参考实现；Python 任意精度）
vm/core/runtime.py               # 目标选择/可用性检查/create_vm 工厂
vm/targets/<id>/vm.py            # Profile 入口（仅绑定，不复制引擎）
vm/vm.py                         # 兼容入口（re-export vm/core/vm.py）
vm/vm.c                          # 现有 C 引擎（TriRV40 蓝本；目标化迁移待后续 P1 批次）
tests/targets/<id>/README.md     # 该 Profile 的独立矩阵预留目录
tests/vm_target_layout.py        # 本批目录/命名/绑定/兼容契约测试
```

## 用法

```python
import vm

# 兼容旧入口：默认仍是 TriRV40（不改变既有测试行为）
cpu = vm.VM(program)

# 新入口：显式 Profile
from vm.targets.tri_rv40g import VM as VM40G
cpu = VM40G(program)

# 或者统一工厂（未实现 Profile 会抛 ProfileNotImplementedError）
cpu = vm.create_vm("tri_rv40g", program)
```

## 7 个 Profile（详见 `isa/targets/<id>/` 与 `vm/targets/<id>/README.md`）

| Profile | 稳定 ID | XLEN | word trytes | VM 入口状态 |
|---|---|---|---|---|
| TriRV20E | `tri_rv20e` | 20 | 4 | 规划/未实现 |
| TriRV20-MCU | `tri_rv20_mcu` | 20 | 4 | 规划/未实现 |
| TriRV40G | `tri_rv40g` | 40 | 8 | **部分可用**（TriRV40 子集） |
| TriRV40A | `tri_rv40a` | 40 | 8 | 规划/未实现 |
| TriRV80 | `tri_rv80` | 80 | 16 | 规划/未实现 |
| TriRV320V | `tri_rv320v` | 320 | 64 | 规划/未实现 |
| TriRV640V | `tri_rv640v` | 640 | 128 | 规划/未实现 |

## 边界与下一步

- 共享引擎只有一份；Profile 差异通过 `isa/targets/<id>` + `vm/targets/<id>` 注入，不在 `vm/core` 写 profile 分支/硬编码。
- `vm/vm.c` 当前仍是 TriRV40 蓝本；CVM 的 target 抽象与目录化绑定是后续 P1 任务，不在本批伪称完成。
- 未实现的 Profile 目录只挂配置/入口/README/测试占位；不得伪报软件矩阵通过。
- 目标字段中规范未冻结的值显式写 `None`/`pending_fields`（如 TriRV20-MCU 的寄存器数）。
