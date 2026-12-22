# 图 4：ABI 边界（独立页，W3.8 / G-M4-4）

状态：**完成（W3.8）**。本页是 [`m4-skeleton.md`](m4-skeleton.md) 图 4 的独立成页版本，逐条对齐
`STD-TRV-ABI-01`（[`ARCH-ROUTE-B-BLUEPRINT.md`](../ARCH-ROUTE-B-BLUEPRINT.md) §三）、机读表
[`abi/abi.json`](../../abi/abi.json) 与目标实测。口径：语料内已测；C++ 侧是**本仓 cfront 式
源级 ABI**，不是 Itanium C++ 二进制 ABI。

## 1. 五条边界与守着它们的校验

| 边界 | 约定（对齐 STD-TRV-ABI-01） | 代码位置 | 守着它的校验 / 套件 |
|---|---|---|---|
| **1 数据模型** | `char` 1 tryte（243 态，0..242）；`short/int/long/long long/指针` 9 tryte（45 trit，回绕 mod 3^45）；`float/double/long double` 为 TF45（9 tryte，1 符号+10 阶码+34 尾数）；`& \| ^ << >>` 三值本征；聚合体成员默认对齐 9；`_BitInt(1..64)` 单字、>64 拒绝 | `abi/abi.json`；`cc/type.c`；`cc/cc.c` 的类型/常量/发射路径；`float/float.h` | `tests/abi_lock.py` 40/0（T 文本 / R 实测 / J 自洽；含 11 条位运算黄金例）、`tests/cc_type_matrix.py` 57/0、`tests/cc_conv_matrix.py` 56/0、`tests/cc_float_type_sep.py` 16/0 |
| **2 调用约定** | 标量参数走寄存器窗口；超出窗口/变参按 9-tryte 字对齐进参数块；原型携带变参标志；聚合体返回走隐式首参 `sret`；按值聚合体实参传地址并由被调复制；VLA/VMT 形参序言初始化隐藏 stride/size 槽；浮点实参/返回是 TF45 raw 的 9-tryte 标量字；C++ 对象有 `this_`/虚表/虚根头约定（见 §2） | `cc/cc.c`：`eval_call`、`gen_func`、`sret_slot_walk`/`untyped_agg_walk`、`VMT`；`cc/hir.c` T7/T8；`abi/abi.json` `calls` | `tests/cc_hir_f4_lock.py` 25/0（T7 调用签名、T8 sret 槽类型）、`tests/cc_varargs.py`、`tests/cc_fnptr_agg_ret.py`、`tests/cpp_vcall_agg_ret.py` 7 例、`tests/cpp_byvalue_guard.py` 5 例、`tests/matrix/abi_callconv.c`（10 形状）、`tests/cpp_mode0_golden.py` 134 例 |
| **3 对象格式 / 链接** | TRVO 线格式：FUNC/GLOB/PARAM/STR/LINE 记录、类型串带长度前缀；导出→导入类型/尺寸/重定位一致；`.trv` 为 TRV1/TRV2 最终镜像（无调试段） | `cc/cc.c` 的 TRVO writer/reader/linker；`cc/libc.c`/`cc/musl.c`/`cpp/c/port/port_rt.c` 运行库单元；`tools/trv2_cmp.py` | `tests/cc_trvo_link.py` 57/0（含 H 类型字段/长记录/地址重定位）、`tests/cc_trvo_param.py` 26/0、`tests/trvo_e2e.py` 36/0（T9b double 形参）、`tests/trv2_equiv.py`、`tests/debug_info_boundary_lock.py` |
| **4 跨编译器 / 运行时互操作** | 同一 VM、同一运行库、同一 `.trvo`；tri-tcc 是指标第二列；C 文本路径与 IR 直出共用目标 ABI；不承诺与宿主 GCC/Clang/Itanium 二进制互操作；C++ 异常展开 ABI 按 RFC-M4-01 路径 B 暂缓到 M5 | `cpp/c` 源级 lowering（`_ti`/`_vt`/`__raii`/`__dc_N` 等符号约定）；`cc/cc.c` 目标发射；`cpp/c/port_tcc` 侧 shim | `tests/cpp_cross_backend.py` 77 例（trirv_cc 与 tri-tcc 运行期一致）、`tests/c99_corpus` 配套、`tests/cpp_mode0_golden.py`、`tests/t2b3_vroot.py` 45/0、`tests/cpp_ir_dual.py`（两轨逐字节 + 48 文件/267 函数/4674 节点）、`tests/x2_default_direct.py` 31/0；`docs/arch/abi-stability-status.md` |
| **5 调试 / 优化交互** | 产物 TRV1/TRV2 **没有调试信息段**；`debugger/dbg.py` 只读最终产物（断点/单步/反汇编/寄存器/内存）；`TRV_DUMP_ASM`/`TRV_DUMP_LOC`/`TRV_DUMP_CC`/`TRV_MAP` 是编译期 stderr 或独立 sidecar 转储，不进产物；默认优化 Pass 链为空，插入点前后独立 `hir_pass_gate` 校验；未来 Pass 必须保持最终产物可调试，不假定 debug 段存在；若加行号侧表，必须是可选 sidecar 且 Pass 不得失效 | `cc/cc.c` 的 `TRV_DUMP_*`/`TRV_MAP`、`rec_concat_blocks` 后 `hir_pass_gate`；`debugger/dbg.py`；`docs/arch/m4-debug-pass.md`、`docs/arch/m3-optimization-pass.md` | `tests/debug_info_boundary_lock.py`（无尾部调试段 / 转储不改字节 / debugger 直接执行真实产物 / `--red` 自证）、`tests/hir_pass_gate_lock.py` 7/0（`--red` 8/0）、`debugger/test_dbg.py` 18/0 |

**STD-TRV-ABI-01 逐条对照**：`abi/abi.json` 是唯一机读表（`spec: STD-TRV-ABI-01`, version 1）；
`tests/abi_lock.py` 的 T 面从蓝图 `### STD-TRV-ABI-01` 段逐条抽取类型度量、黄金位运算表、聚合体
探针与调用条款，与 JSON 和编译器实测三方核对；本页不新增/修改 ABI 字段（扩展走 RFC 流程，
见 `docs/rfc/README.md` 与 `docs/arch/STD-TRV-ABI-01-extensibility.md`）。

## 2. C++ 侧 ABI（当前子集，cfront 式源级）

- **对象布局 / 虚根**：虚根类前缀头 `__vtbl`@0、`__owner`@9，第一位 0 基 `__base` 从偏移 18
  开始（9-tryte 字对齐）；派生类不重复头；多基 `__base` 嵌套与附加虚表 `X_vt<seq>` 沿用既有
  布局。权威页 `docs/arch/t2b3-vroot-layout.md`；红锁 `tests/t2b3_vroot.py` 45/0（宿主 clang++ /
  降级 C / X1 两轨 / VM 同值；偏移 18 断言；test28/31 既有布局逐字节兼容）。
- **符号约定**：类方法/类型信息/虚表/RAII 存储名是 cfront 式降级名（`_ti`、`X_vt`、`__raii_<seq>_<name>`、
  `__dc_N`、`__tri_new`/`__tri_delete` 等）；不是 Itanium 名字修饰，`tests/cpp_mode0_golden.py` 与
  `tests/cpp_ir_dual.py` 以宿主 C++/VM/两轨逐字节锁住当前子集。
- **聚合体 ABI（C++ 侧）**：按值类类型形参/返回、聚合体整块拷贝 `H_S_COPY`、sret 缓冲与
  C++ 虚调用返回聚合体已落地；`tests/cpp_vcall_agg_ret.py`、`tests/cpp_byvalue_guard.py`、
  `tests/cpp_ir_dual.py`、`tests/x1_aggabi` 相关批（见 `docs/arch/x1-aggabi-recon.md` §五）。
- **异常展开 ABI**：**未实现，按 2026-12-22 用户裁决路径 B 豁免至 M5**（RFC-M4-01 仍受理；
  17 份带 `try/catch/throw` 的 C++ TU 在 `docs/M4-pending.md` §待做（M5）逐份登记，不在本页
  当前子集边界内；X2 默认对 EH TU 明确拒绝、`--text` 可走 C 文本逃生舱，见
  `tests/x2_default_direct.py`）。不宣称异常 ABI 已定义。

## 3. 对应与销项

- **图**：本页（图 4 独立页）。
- **不变量/闸门**：`docs/INVARIANTS.md` N-M4-1..4（2026-12-14 转 M3）、N-M4-5/6/7（W3.8）；
  `docs/hard-gates.md` **G-M4-4**（W3.8 已落地，C++ 当前子集口径；EH ABI 见上）。
- **形态矩阵**：`tests/matrix/abi_callconv.c`（10 形状）+ `tests/cc_matrix.py`。
- **销项锚点**：`docs/M4-pending.md` 图 4「ABI 边界：独立成页」= 本页 + 上表各套件；
  `tests/cpp_cross_backend.py` / `tests/matrix/abi_callconv.c` 等。
