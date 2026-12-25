# `cpp_frontend_core.c` 入 `CORE_SOURCES` 评估（2026-12-25）

状态：**评估完成并落地最小范围扩展**：不改 `CORE_SOURCES` 的 cc/ 语义，新增
`tests/selfhost_std_lock.py::CPP_FRONTEND_STD_SOURCES` 把 `cpp/c/cpp_frontend_core.c` 纳入
标准锁的 A 独立编译与 B+C+E+F+H+I lint；`selfhost_std_lock` 由 222/0 → **224/0**。未改编译器源码。

## 1. 现状与机制

- `CORE_SOURCES`（`tests/selfhost_std_lock.py:153`）是 **cc/ 顶层基名集合**；
  `compiler_sources(cc_dir)`（`tests/selfhost_std_lock.py:169-184`）只遍历 `cc/` 顶层文件与
  `SUBSYSTEM_DIRS`（`ctx/lex/type/sema/hir/cg`）。`cc/cpp_frontend_core.c` 不存在，直接往
  `CORE_SOURCES` 加 `"cpp_frontend_core.c"` 或 `"cpp/c/cpp_frontend_core.c"` 都**不会**被扫到。
- 现有覆盖（评估前）：`unsafe_block_lock` 扫 `cpp/c/*.c`（含本文件）；`diffid` 输入含
  `cpp/c/*.c`；`hir_general_c` golden 有 `S:cpp/c/cpp_frontend_core.c`；`hir_variadic_def`
  覆盖 `lo_printf`；`selfhost_build`/guest `tricpp.trv` 以 `cpp/c/*.c` 全量 amalgam；
  `cpp_ir_dual`/`w53_hir_oracle`/`cpp_cport_*` 覆盖前端行为。
  缺的是标准锁的 A 独立编译与 B/C/E/F/H/I 词法/语法 lint。
- `cpp_frontend_core.c` 实测：**921 行**；无 `& | ^`/浮点/禁用语法命中；
  只读执行 `strict_compile("cpp/c/cpp_frontend_core.c", INCLUDE_DIRS)` 通过（0 诊断、0 白名单）；
  `lint_source` 0 findings；最长顶层函数 42 行（`l_dtor_list`）。

## 2. 落地方式与理由

- 采用显式路径清单，而不是扩 `CORE_SOURCES` 语义：
  `CPP_FRONTEND_STD_SOURCES = ("cpp/c/cpp_frontend_core.c",)` 并追加到 `LINT_SOURCES`；
  `compiler_sources()` 与其范围发现自证（`D` 组）保持只描述 cc/ 种子，不混入 C++ 前端。
- 效果：标准锁 A 循环独立编译该文件 1 项；
  B+C+E+F+H+I 循环逐文件 lint 该文件 1 项；总 **224 PASS / 0 FAIL**（原 222/0）。
- 不触及 `cc/cc.c`、`cc/hir.*`、HIR 私有编码、ABI、heap/C2；`LINT_SOURCES` 只增加检查，
  不改变运行时/产物。
- 边界：仅本 `.c` 单文件进入标准锁；其包含的 `cpp_lower.h`/`cpp_sema.h` 等前端头文件仍只在
  原有 `cpp/c` 覆盖面（`unsafe_block_lock`/`diffid`/golden/行为锁）内，**不宣称把整个 `cpp/c`
  前端纳入标准锁**；若要覆盖全 `cpp/c` 头文件与所有源，另立范围扩展并逐文件核基线。

## 3. 验收

- `python3 tests/selfhost_std_lock.py` → **224 PASS / 0 FAIL**；
  日志 `tmp/core_source_cpp_std_lock.log`。
- 改动仅在 `tests/selfhost_std_lock.py` 与本文档；工作树无编译器源码变化，无需新账本条目、
  heap/C2/L3/diffid 重跑（沿用 `bec9aff` 的验证面）。
