# Linux LSan 泄漏台账（Ubuntu + Clang 23 + glibc）

状态：**技术债登记（2026-12-26；2026-12-27 P0 清债后 45 条，A 类已清）**。口径：`tests/lsan_audit.py`，ASan+UBSan 编译器，
`ASAN_OPTIONS=detect_leaks=1`，清空 `LSAN_OPTIONS`；输入与 `tools/diffid.py` 同口径
（`self` + `tests/corpus/*.c` + `cpp/c/*.c`，跳过基线拒绝的 `declit_whitebox.c`）。

## 1. 背景与口径

- `gate_fast.sh` ③ 的 diffid 只测行为安全（UAF/越界/UB）；泄漏另立本台账，由
  `tests/lsan_audit.py` 审计，注册在 `ci_local.sh` 全量（309 套），不注册进 `gate_fast.sh`。
- Linux + Clang 23 + glibc 上 LSan 默认开，第一次照出编译器退出期整体未释放的既有泄漏；
  macOS Apple Clang 默认 LSan 不开，所以此前未见。**不是回归**。
- 直接以 ASan 编译器编译 `cc/cc.c`：base `d32af10` 与当前 `d2a6c2e` 同为
  **351,267 B / 16,265 allocation**。本审计工具用 `build_host_cc(SAN_FLAGS)` 的 ASan
  编译器（与 `gate_fast` 同口径）观测为 **355,037 B / 16,906 allocation**
  （2026-12-27 P0 清债批重录；历史读数 354,581/16,819 → 355,109/16,904 → 现值——
  unity 输入随各批 cc/ 变化，B 类泄漏构成不变）。
- **A 类已清（2026-12-27 P0 清债批）**：`probe_min` 的 36B/2（`cc_driver.c` 的
  `sizes`/`bufs` 退出期泄漏，[base-a2-v2-exposure.md](base-a2-v2-exposure.md) §7）
  已补 `free()`（正常路径 + `-l needs file` 提前返回），台账 `probe_min` 条目移除；
  同批清了 `TRVO_PATHS` strdup（每次链接编译 N+1 个，台账口径并入 link 签名变化）。
  `known_cc_driver_leak()` 白名单同步拆除，`cc_param_count` ASan sweep 恢复最严口径
  （rc=0 且零 sanitizer 输出，实测 23/0）。
- **新泄漏（不在台账里）、签名变化、台账陈旧（已知泄漏消失）均翻红**。B 类 45 条
  （编译器退出期常驻结构）不逐个强拆，规模化解归 G4/arena 治线（deferred）。
- 机器可读块由 `python3 tests/lsan_audit.py --record` 生成；不要手改数字。
  2026-12-27 P0 清债批整表重录（45 条；`probe_min` 移除、其余签名随 allocator
  状态微移，均为 A 类清债的诚实基线）。

## 2. 机器可读台账

```lsan-ledger
# input layer bytes allocs
cpp/c/cpp_ast.c object 39816 301
cpp/c/cpp_frontend_core.c object 62045 764
cpp/c/cpp_ir_emit.c object 72997 658
cpp/c/cpp_ir_expr.c object 68820 742
cpp/c/cpp_ir_gate.c object 69201 638
cpp/c/cpp_ir_stmt.c object 76143 1070
cpp/c/cpp_lexer.c object 25083 409
cpp/c/cpp_mangle.c object 35236 295
cpp/c/cpp_parser.c object 42723 385
cpp/c/cpp_parser_class.c object 39657 322
cpp/c/cpp_parser_expr.c object 41165 421
cpp/c/cpp_parser_method.c object 39684 324
cpp/c/cpp_parser_stmt.c object 40105 361
cpp/c/cpp_parser_stmt2.c object 39328 300
cpp/c/cpp_parser_tmpl.c object 39720 337
cpp/c/cpp_parser_type.c object 39690 323
cpp/c/cpp_selftest.c object 54522 407
cpp/c/cpp_sema_build.c object 45943 409
cpp/c/cpp_sema_call.c object 44796 365
cpp/c/cpp_sema_canon.c object 46754 332
cpp/c/cpp_sema_check.c object 43690 332
cpp/c/cpp_sema_clcheck.c object 43505 340
cpp/c/cpp_sema_clinst.c object 43849 388
cpp/c/cpp_sema_dump.c object 52602 394
cpp/c/cpp_sema_expr.c object 52094 396
cpp/c/cpp_sema_expr2.c object 43849 354
cpp/c/cpp_sema_find.c object 47236 519
cpp/c/cpp_sema_mat.c object 48290 407
cpp/c/cpp_sema_op.c object 45098 441
cpp/c/cpp_sema_rewrite.c object 46879 337
cpp/c/cpp_sema_special.c object 44529 409
cpp/c/cpp_sema_stmt.c object 47553 373
cpp/c/cpp_sema_tmpl2.c object 46284 356
cpp/c/cpp_sema_vec.c object 38823 288
cpp/c/cpp_types.c object 30669 230
cpp/c/tricpp.c object 74416 544
self link 755535 27705
self object 355037 16906
tests/corpus/arena_unit.c link 453338 12044
tests/corpus/arena_unit.c object 52840 1245
tests/corpus/guest_float_consts.c link 400623 10822
tests/corpus/guest_float_consts.c object 125 23
tests/corpus/libc_whitebox.c object 2558 380
tests/corpus/type_whitebox.c link 479077 12427
tests/corpus/type_whitebox.c object 78579 1628
```
