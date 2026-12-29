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
vm/vm.c
vm/vm.py

## 锚: XLEN
isa/isa.py
isa/test_isa_completeness.py
tools/tritref.py
vm/trit_bench.c
vm/vm.c
vm/vm.py

## 锚: MOD45\|MOD 
cc/lex_kernel.h
tools/adiff.py
tools/tritref.py
tools/type_coverage.py
vm/vm.c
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
vm/vm.c
vm/vm.py

## 锚: mul90\|mul45\|mulmod45
tools/tritref.py
vm/vm.c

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
vm/vm.c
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
vm/vm.c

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
vm/vm.c
vm/vm.py

## B 档（需上下文判断）
9B/12B/45/>>6：逐文件人工复核（多为行号/无关常量）——盘点命令见 ADR-01-v2 §3

## C 档（忽略）
行号、无关常量、注释里的历史叙述（docs/ 下 P5/设计史不计入改动面）
