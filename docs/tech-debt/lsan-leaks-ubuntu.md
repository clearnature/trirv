# Linux LSan 泄漏台账（Ubuntu + Clang 23 + glibc）

状态：**技术债登记（2026-12-26）**。口径：`tests/lsan_audit.py`，ASan+UBSan 编译器，
`ASAN_OPTIONS=detect_leaks=1`，清空 `LSAN_OPTIONS`；输入与 `tools/diffid.py` 同口径
（`self` + `tests/corpus/*.c` + `cpp/c/*.c`，跳过基线拒绝的 `declit_whitebox.c`），
另加最小 `probe_min` 复现 36B/2 alloc。

## 1. 背景与口径

- `gate_fast.sh` ③ 的 diffid 只测行为安全（UAF/越界/UB）；泄漏另立本台账，由
  `tests/lsan_audit.py` 审计，注册在 `ci_local.sh` 全量（309 套），不注册进 `gate_fast.sh`。
- Linux + Clang 23 + glibc 上 LSan 默认开，第一次照出编译器退出期整体未释放的既有泄漏；
  macOS Apple Clang 默认 LSan 不开，所以此前未见。**不是回归**。
- 直接以 ASan 编译器编译 `cc/cc.c`：base `d32af10` 与当前 `d2a6c2e` 同为
  **351,267 B / 16,265 allocation**。本审计工具用 `build_host_cc(SAN_FLAGS)` 的 ASan
  编译器（与 `gate_fast` 同口径）观测为 **355,109 B / 16,904 allocation**
  （2026-12-27 ASan 提速批重录；批前 354,581 / 16,819——unity 输入随 `trvo_export`
  抽函数变化，泄漏构成不变）。
- `probe_min` 的 **36 B / 2 allocation** 即 `cc/driver/cc_driver.c:335/336`（2026-12-27
  ASan 提速批前为 :215/216）的
  `sizes`/`bufs` 退出期泄漏，已在
  [base-a2-v2-exposure.md](base-a2-v2-exposure.md) §7 登记；本台账复现同一签名。
- **新泄漏（不在台账里）、签名变化、台账陈旧（已知泄漏消失）均翻红**。后续 P0 批次清
  `cc_driver.c` 的 `free()` 时同步更新本台账与 §7，并删除 `known_cc_driver_leak()`。
- 机器可读块由 `python3 tests/lsan_audit.py --record` 生成；不要手改数字。
  2026-12-27 ASan 提速批后整表重录（42s，优化前 606s）；46 条签名全部对齐。

## 2. 机器可读台账

```lsan-ledger
# input layer bytes allocs
cpp/c/cpp_ast.c object 39924 303
cpp/c/cpp_frontend_core.c object 62153 766
cpp/c/cpp_ir_emit.c object 73105 660
cpp/c/cpp_ir_expr.c object 68928 744
cpp/c/cpp_ir_gate.c object 69309 640
cpp/c/cpp_ir_stmt.c object 76251 1072
cpp/c/cpp_lexer.c object 25191 411
cpp/c/cpp_mangle.c object 35344 297
cpp/c/cpp_parser.c object 42831 387
cpp/c/cpp_parser_class.c object 39765 324
cpp/c/cpp_parser_expr.c object 41273 423
cpp/c/cpp_parser_method.c object 39792 326
cpp/c/cpp_parser_stmt.c object 40213 363
cpp/c/cpp_parser_stmt2.c object 39436 302
cpp/c/cpp_parser_tmpl.c object 39828 339
cpp/c/cpp_parser_type.c object 39798 325
cpp/c/cpp_selftest.c object 54630 409
cpp/c/cpp_sema_build.c object 46051 411
cpp/c/cpp_sema_call.c object 44904 367
cpp/c/cpp_sema_canon.c object 46862 334
cpp/c/cpp_sema_check.c object 43798 334
cpp/c/cpp_sema_clcheck.c object 43613 342
cpp/c/cpp_sema_clinst.c object 43957 390
cpp/c/cpp_sema_dump.c object 52710 396
cpp/c/cpp_sema_expr.c object 52202 398
cpp/c/cpp_sema_expr2.c object 43957 356
cpp/c/cpp_sema_find.c object 47344 521
cpp/c/cpp_sema_mat.c object 48398 409
cpp/c/cpp_sema_op.c object 45206 443
cpp/c/cpp_sema_rewrite.c object 46987 339
cpp/c/cpp_sema_special.c object 44637 411
cpp/c/cpp_sema_stmt.c object 47661 375
cpp/c/cpp_sema_tmpl2.c object 46392 358
cpp/c/cpp_sema_vec.c object 38931 290
cpp/c/cpp_types.c object 30777 232
cpp/c/tricpp.c object 74524 546
probe_min object 36 2
self link 755679 27703
self object 355109 16904
tests/corpus/arena_unit.c link 453518 12046
tests/corpus/arena_unit.c object 52948 1247
tests/corpus/guest_float_consts.c link 400803 10824
tests/corpus/guest_float_consts.c object 233 25
tests/corpus/libc_whitebox.c object 2666 382
tests/corpus/type_whitebox.c link 479257 12429
tests/corpus/type_whitebox.c object 78687 1630
```
