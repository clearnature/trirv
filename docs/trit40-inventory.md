# trit-40 盘点——A 档（精确匹配）受影响文件清单（2026-12-29，自动生成）
# 生成口径：grep A 档锚（3^45/XLEN/MOD45/TF45/mul45|mul90/9-tryte/90-bit/WORD_TRYTES/POW3/45-trit）

## 锚: 3\^45
cc/bin.c
cc/cc.py
cc/cg/be_cg_eval.c
cc/cg/be_cg_record_emit.c
cc/cg/be_float.c
cc/fe_c/fe_c.c
cc/hir.c
cc/lex/lex_pp.c
cc/wide.h
isa/isa.py
isa/test_isa_completeness.py
tools/audit_const_context.py
tools/tritref.py
vm/div_verify.c
vm/c/vm.c
vm/vm.py

## 锚: XLEN
isa/isa.py
isa/test_isa_completeness.py
tools/tritref.py
vm/trit_bench.c
vm/c/vm.c
vm/vm.py

## 锚: MOD45\|MOD
cc/lex_kernel.h
tools/adiff.py
tools/tritref.py
tools/type_coverage.py
vm/c/vm.c
vm/vm.py

## 锚: TF45
cc/cg/be_asm.c
cc/cg/be_cg_eval.c
cc/cg/be_cg_hir.c
cc/cg/be_cg_record_emit.c
cc/cg/be_float.c
cc/cg/be_shared.h
cc/cg/trirv_isa.h
cc/declit.c
cc/driver/cc_driver.c
cc/fe_c/fe_c.c
cc/guest_math.c
cc/hir.c
cc/hir.h
cc/lex/lex_pp.c
float/float.h
float/float.py
isa/isa.py
vm/c/vm.c
vm/vm.py

## 锚: mul90\|mul45\|mulmod45
tools/tritref.py
vm/c/vm.c

## 锚: 9 tryte\|9-tryte
cc/arena.h
cc/cc_backend.py
cc/cc.py
cc/cg/be_asm.c
cc/cg/be_cg_eval.c
cc/cg/be_cg_hir.c
cc/cg/be_cg_record_emit.c
cc/cg/be_cg_types.h
cc/cg/be_obj_write.c
cc/cg/be_shared.h
cc/fe_c/fe_c.c
cc/lex/lex_pp.c
cc/libc.c
cc/musl.c
cc/stdio.c
isa/isa.py
isa/test_isa_completeness.py
tools/hir_fallback_survey.py
tools/ir_heap_probe.py
tools/three_way_c.py
tools/tritref.py
vm/ternary_pack_test.c
vm/c/vm.c
vm/vm.py

## 锚: 90-bit\|90b\|90h

## 锚: WORD_TRYTES
cc/cc_backend.py
cc/cc.py
cc/cg/be_shared.h
isa/test_isa_completeness.py
vm/vm.py

## 锚: POW3
float/float.h
tools/tritref.py
vm/div_verify.c
vm/trit_bench.c
vm/verify_trit.c
vm/c/vm.c

## 锚: 45-trit\|45 trit
cc/arena.c
cc/bin.c
cc/cc.py
cc/cg/be_cg_eval.c
cc/cg/be_cg_hir.c
cc/cg/be_cg_record_emit.c
cc/cg/be_cg_types.h
cc/cg/be_float.c
cc/cg/be_obj_write.c
cc/declit.c
cc/driver/be_runtime.c
cc/fe_c/fe_c.c
cc/hir.c
cc/hir.h
cc/lex/lex_pp.c
cc/libc.c
cc/wide.h
float/float.h
float/float.py
isa/isa.py
isa/test_isa_completeness.py
tools/audit_const_context.py
tools/tritref.py
vm/ternary_pack_test.c
vm/c/vm.c
vm/vm.py

## B 档（需上下文判断）
9B/12B/45/>>6：逐文件人工复核（多为行号/无关常量）——盘点命令见 ADR-01-v2 §3

## C 档（忽略）
行号、无关常量、注释里的历史叙述（docs/ 下 P5/设计史不计入改动面）

## 修复轮实测补记（2026-12-30 07:05，std-40 锁定/自举轮，worktree dsh-e3caf187-6479）

命令口径 + PASS/FAIL（本轮实跑，timeout 900/600/300 python3 tests/<套件>）：

| 套件 | 前 | 后 | 备注 |
|---|---|---|---|
| selfhost_std_lock.py | 262/4 | 262/4 | 剩 4 FAIL 全在 cc/ 源码（be_cg_eval.c CONV_C2R 未声明 + &&/|| 括号、cc/main.c include 链、宿主 -H stdckdint），归 ccgen-40 |
| cc_multi_error.py | 37/0 | 37/0 | 已绿，无需改 |
| trvo_e2e.py | 28/3 | 36/0 | T9b raw 常量重锚：3.5 的 TF45 raw 492400275253316431169 → TF40 raw 2026338581289368030（_tf40_dec.exact_round(7,2)） |
| cc_param_count.py | 23/0 | 23/0 | 已绿 |
| cc_honest_reject.py | 17/0 | 17/0 | 已绿，无 _Complex 边界钉残留 |
| tcc_hermetic.py | FAIL(--version rc=2) | PASS H1 | 根因：tinycc/tri-link.c _start 读零页 argv@9（45-trit 字=9 tryte 旧约定），VM 现写 argv@8（40-trit 字=8 tryte）；LW 偏移 9→8（SHA 592e82c6d7d63937） |
| selfhost_l2_tcc.py | 52 FAIL | 0 FAIL（113 活跃+17 归档） | ABI_WANT int/ptr=9→8 重锚（SHA 76d3a34d895c9a38） |

改动文件：tests/trvo_e2e.py（72711762edde38d6）、tests/selfhost_l2_tcc.py、tinycc/tri-link.c（超出 tests/ 范围的 1 处工具链残余，已单独向 lead 报备）；cc/declit.c 未动（他人落盘）。未 git commit。
