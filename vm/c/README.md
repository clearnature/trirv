# `vm/c` —— CVM（C 高性能 VM）独立目录

状态：**TriRV40 蓝本实现已独立到本目录；7 Profile 参数化/目标绑定待后续 P1-6b/P1-3**。

## 目录内容

| 文件 | 说明 |
|---|---|
| `vm.c` | CVM 主实现：取指/译码/执行、TRV1 槽制/TRV2 流制、CSR/异常、浮点、AMP；TriRV40 蓝本 |
| `div_verify.c` | 除法/模语义验证辅助 |
| `trit_bench.c` | 三值运算/位宽基准辅助 |
| `verify_trit.c` | 三值表示验证辅助 |
| `ternary_pack_test.c` / `ternary_hole_test.c` | base-243 打包/空洞字节验证辅助 |

构建产物仍落在 `vm/bin/trirv_vm`（保持既有测试/工具/CI 路径兼容）；C 源码只在本目录维护。

## 构建（仓库根目录）

```bash
gcc -O2 -I . -o vm/bin/trirv_vm vm/c/vm.c -lm
# 或完整优化重建（含 fast/ASan 等）：
make vm-debug
```

`vm.c` 的浮点头相对包含已改为 `../../float/float.h`（相对 `vm/c/`）。

目标表由 `isa/gen_cvm_targets.py` 从 `isa/targets` 生成 `vm/c/cvm_targets.h`：

```bash
python3 isa/gen_cvm_targets.py --check
vm/bin/trirv_vm --target tri_rv40g <prog.trv>
```

`--target` 支持稳定 ID 或规范名（如 `tri_rv40g`/`TriRV40G`，默认 `tri_rv40g`）。当前只有 TriRV40G 通过 `XLEN=40/word=8 tryte/NREG=32` 检查；其余 6 个目标会明确打印“尚未实现”并 `exit 2`，未知目标 `exit 1`，不会静默按 TriRV40 运行。

CVM 编译期默认常量（`CVM_DEFAULT_XLEN/WORD_TRYTES/NREG`）与 16 个 CSR 地址（`CVM_CSR_*`）也由该生成头提供，`vm/c/vm.c` 的 `XLEN/NREG/WORD_TRYTES`、`POW3` 容量和 CSR 地址不再另写；`store_word_nl`/`tritwise`/`mul80`/`mul80_lo`/寄存器保存恢复/SYS_CLOCK/argv 布局/mmap 对齐/watch/snoop 等字长偏移已改用 `WORD_TRYTES/NREG`。当前用 `_Static_assert` 锁住“仅 40-trit/32 寄存器数据通路”；非 40 数据通路的真实执行仍需后续实现。

## 高性能定位（宿主模式）

CVM 是宿主侧高性能模拟器，不是 guest 自举代码，继续使用宿主二进制整数/编译器优化：

- 预译码：加载时把 3^k 加权指令词解码成结构化 Op；
- `__int128` 承载 40-trit 寄存器字（3^40 无损装入 uint64 的 ADR-01 v2 红利）；
- 查表 trit 展开 + AVX2 逐 trit min/max；
- computed-goto dispatch、`TRIRV_LOADFAST/ARITHFAST/NOPRUN` 快路径、OpenMP 批量；
- 生产回归仍以 `vm/bin/trirv_vm` 为准；不能拿 Python VM 的宿主速度冒充 CVM 性能。

## 与多语言实现的关系

参考 `/home/yanli/work/math`（sov-math）的组织方式：**每种语言独立目录 + 同一份契约/一致性对拍 + 高性能语言作为宿主实现**。本项目采用同一原则：

- 目标事实单一真源在 `isa/targets/<id>/`；
- Python 参考实现在 `vm/py/vm.py`；C 高性能实现在 `vm/c/vm.c`；
- `vm/targets/<id>/` 是 Profile 对外入口（当前绑定 Python；C 目标入口后续接入）；
- 后续如果增加 Rust/其他语言实现，按 `vm/<lang>/` 隔离，不把实现混进 `vm/py` 或 `vm/c`；`vm/core` 只保留语言中立目标运行时/入口；
- `sov-math` 是 GF(3) 数学库，不是 TriRV ISA/VM，因此不直接将其 ABI 当 TriRV VM 执行契约；借鉴的是目录隔离、C ABI/宿主接口和 golden 对拍方法。

## 当前边界（诚实声明）

- `vm/c/vm.c` 仍是 **TriRV40 蓝本**：`XLEN/NREG` 已从生成头读取，但 `_Static_assert` 仍固定 40-trit/32 寄存器，`MOD_X=3^40` 等语义仍为 40 数据通路；
- 已完成 7 Profile 的 C 目标表生成 + `--target` 契约门禁；**尚未**按 `isa/targets/<id>` 参数化执行常量，也没有 C 的 7 Profile 可执行入口；
- 其余 6 个 Profile 的 CVM 实现/验证矩阵未完成；不得用 CVM 跑 TriRV40 的结果冒充 20/80/320V/640V 已验证或 40A 完整特权已验证；
- 下一步：CVM 目标参数化（`XLEN/word_trytes/NREG/MOD` 从 ProfileSpec 驱动）、C 目标绑定、与 PyVM 的双 VM 差分矩阵。
