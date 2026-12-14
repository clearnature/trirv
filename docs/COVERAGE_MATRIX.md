# 指令覆盖矩阵（批次 1.11 快照，2026-11-23）
状态：快照（批次 1.11 补缺前；重跑 tools/cov_matrix.py 取最新）。

> 静态扫描：助记符出现在 tests/*.py、libc-musl/musl/*.c、crt/firmware 源中即记命中。

> **口径**：静态零覆盖 ≠ 执行零覆盖——编译器发射型指令（ADD/LW/SW…）由 C 端到端
(crt_e2e 29 项)、musl(48 项)、wasm(112 例)、fuzz(3300 随机指令) 大面积覆盖；
> 手算黄金零覆盖由 tests/golden_e2e.py 补齐（1.12）。重跑：`python3 tools/cov_matrix.py`

## 静态零覆盖 18 条 → 1.12 手算补缺（golden_e2e 26 项）



## 全矩阵

| 指令 | 命中源数 | 主要命中 |
|---|---|---|
| ADD | 12 | strtod.c,csr_diff.py,csr_e2e.py,e2e.py |
| ADDI | 21 | bitview_e2e.py,compact_e2e.py,crt.c,csr_diff.py |
| AMOADD | 1 | fuzz_mem.py |
| AMOAND | 1 | fuzz_mem.py |
| AMOMAX | 1 | fuzz_mem.py |
| AMOMIN | 1 | fuzz_mem.py |
| AMOOR | 1 | fuzz_mem.py |
| AMOSWAP | 1 | fuzz_mem.py |
| AMOXOR | 1 | fuzz_mem.py |
| AND | 6 | run_all_tests.py,cc_py_bitop_e2e.py,e2e.py,fuzz.py |
| ANDI | 1 | fuzz.py |
| AUIPC | 1 | golden_e2e.py |
| BEQ | 4 | compact_e2e.py,switch_e2e.py,tcjump_e2e.py,trv2_e2e.py |
| BGE | 1 | golden_e2e.py |
| BGEU | 1 | golden_e2e.py |
| BLT | 2 | golden_e2e.py,tri_tcc_e2e.py |
| BLTU | 1 | golden_e2e.py |
| BNE | 4 | compact_e2e.py,e2e.py,tdd_contract.py,tritref_test.py |
| CSRRC | 3 | csr_diff.py,csr_e2e.py,fuzz_csr.py |
| CSRRC.H | 1 | golden_e2e.py |
| CSRRCI | 1 | fuzz_csr.py |
| CSRRCI.H | 1 | golden_e2e.py |
| CSRRS | 3 | csr_diff.py,csr_e2e.py,fuzz_csr.py |
| CSRRS.H | 1 | golden_e2e.py |
| CSRRSI | 1 | fuzz_csr.py |
| CSRRSI.H | 1 | golden_e2e.py |
| CSRRW | 4 | csr_diff.py,csr_e2e.py,fuzz_csr.py,tdd_contract.py |
| CSRRW.H | 1 | golden_e2e.py |
| CSRRWI | 1 | fuzz_csr.py |
| CSRRWI.H | 1 | golden_e2e.py |
| DIV | 3 | div.c,fuzz.py,tritref_test.py |
| DIVU | 6 | bitview_e2e.py,fmt_e2e.py,fuzz.py,mdiff.py |
| EBREAK | 1 | golden_e2e.py |
| ECALL | 18 | crt.c,csr_diff.py,csr_e2e.py,e2e.py |
| FADD | 1 | float_isa_e2e.py |
| FADD.S | 1 | float_isa_e2e.py |
| FCVT.F | 1 | golden_e2e.py |
| FCVT.W | 2 | golden_e2e.py,tri_tcc_e2e.py |
| FCVT.W.T | 1 | tri_tcc_e2e.py |
| FDIV | 1 | float_isa_e2e.py |
| FDIV.S | 1 | float_isa_e2e.py |
| FENCE | 1 | golden_e2e.py |
| FENCE.I | 1 | golden_e2e.py |
| FEQ | 2 | float_isa_e2e.py,golden_e2e.py |
| FEQ.S | 1 | golden_e2e.py |
| FLE | 2 | float_isa_e2e.py,golden_e2e.py |
| FLE.S | 1 | golden_e2e.py |
| FLT | 2 | float_isa_e2e.py,golden_e2e.py |
| FLT.S | 1 | golden_e2e.py |
| FLW | 2 | float_isa_e2e.py,golden_e2e.py |
| FLW.S | 2 | float_isa_e2e.py,golden_e2e.py |
| FMUL | 1 | float_isa_e2e.py |
| FMUL.S | 1 | float_isa_e2e.py |
| FSQRT | 1 | float_isa_e2e.py |
| FSQRT.S | 1 | float_isa_e2e.py |
| FSUB | 1 | float_isa_e2e.py |
| FSUB.S | 1 | float_isa_e2e.py |
| FSW | 1 | float_isa_e2e.py |
| FSW.S | 1 | float_isa_e2e.py |
| JAL | 5 | compact_e2e.py,crt.c,tcjump_e2e.py,tdd_contract.py |
| JALR | 4 | cc_py_fnptr_e2e.py,tcc_syscall_e2e.py,tri_tcc_e2e.py,trv2_e2e.py |
| LB | 5 | charsign_e2e.py,fuzz_mem.py,mem4_e2e.py,tri_tcc_e2e.py |
| LBU | 4 | charsign_e2e.py,fuzz_mem.py,tri_tcc_e2e.py,tritref_test.py |
| LH | 5 | charsign_e2e.py,fuzz_mem.py,mem4_e2e.py,tri_tcc_e2e.py |
| LHU | 3 | charsign_e2e.py,fuzz_mem.py,tri_tcc_e2e.py |
| LIT0 | 2 | tlit_e2e.py,tri_tcc_e2e.py |
| LIT1 | 2 | tlit_e2e.py,tri_tcc_e2e.py |
| LIT2 | 2 | tlit_e2e.py,tri_tcc_e2e.py |
| LRW | 1 | fuzz_mem.py |
| LUI | 7 | fuzz.py,fuzz_csr.py,fuzz_mem.py,golden_e2e.py |
| LW | 8 | charsign_e2e.py,compact_e2e.py,fuzz_mem.py,malloc_e2e.py |
| LW4 | 4 | run_all_tests.py,cc_e2e.py,mem4_e2e.py,tri_tcc_e2e.py |
| MRET | 3 | csr_diff.py,csr_e2e.py,fuzz_csr.py |
| MUL | 4 | strtod.c,fuzz.py,tritref_test.py,wasm_e2e.py |
| MULH | 3 | fuzz.py,mdiff.py,tritref_test.py |
| MULHSU | 3 | fuzz.py,mdiff.py,tritref_test.py |
| MULHU | 3 | fuzz.py,mdiff.py,tritref_test.py |
| OR | 6 | run_all_tests.py,cc_py_bitop_e2e.py,e2e.py,fuzz.py |
| ORI | 1 | fuzz.py |
| REM | 3 | div.c,fuzz.py,tritref_test.py |
| REMU | 5 | fmt_e2e.py,fuzz.py,mdiff.py,tritref_test.py |
| SB | 5 | charsign_e2e.py,fuzz_mem.py,mem4_e2e.py,tri_tcc_e2e.py |
| SCW | 1 | fuzz_mem.py |
| SH | 2 | fuzz_mem.py,mem4_e2e.py |
| SLL | 8 | bitview_e2e.py,cc_e2e.py,cc_py_bitop_e2e.py,fuzz.py |
| SLLI | 8 | bitview_e2e.py,fuzz.py,fuzz_csr.py,fuzz_mem.py |
| SLT | 3 | charsign_e2e.py,fuzz.py,tritref_test.py |
| SLTI | 2 | fuzz.py,tcjump_e2e.py |
| SLTIU | 1 | fuzz.py |
| SLTU | 4 | charsign_e2e.py,fmt_e2e.py,fuzz.py,tritref_test.py |
| SRA | 7 | bitview_e2e.py,cc_e2e.py,cc_py_bitop_e2e.py,fuzz.py |
| SRAI | 3 | bitview_e2e.py,fuzz.py,tri_tcc_e2e.py |
| SRL | 8 | bitview_e2e.py,cc_e2e.py,cc_py_bitop_e2e.py,fuzz.py |
| SRLI | 4 | bitview_e2e.py,fuzz.py,tdd_contract.py,tri_tcc_e2e.py |
| SUB | 5 | fuzz.py,golden_e2e.py,tlit_e2e.py,tritref_test.py |
| SW | 10 | compact_e2e.py,fuzz.py,fuzz_csr.py,fuzz_mem.py |
| SW4 | 4 | run_all_tests.py,cc_e2e.py,mem4_e2e.py,tri_tcc_e2e.py |
| TAND | 7 | bitview_e2e.py,cc_e2e.py,difftest_tcc.py,e2e.py |
| TMAX | 4 | bitview_e2e.py,e2e.py,fuzz.py,tritlogic_e2e.py |
| TMIN | 3 | bitview_e2e.py,fuzz.py,tritlogic_e2e.py |
| TNEG | 2 | e2e.py,fuzz.py |
| TNOT | 7 | bitview_e2e.py,cc_e2e.py,cc_py_bitop_e2e.py,fuzz.py |
| TOR | 6 | bitview_e2e.py,cc_e2e.py,cc_py_bitop_e2e.py,fuzz.py |
| TPACK | 2 | e2e.py,fuzz.py |
| TSEXT | 1 | fuzz.py |
| TUNPACK | 2 | e2e.py,fuzz.py |
| WFI | 1 | golden_e2e.py |
| XOR | 11 | run_all_tests.py,bitview_e2e.py,cc_e2e.py,cc_py_bitop_e2e.py |
| XORI | 1 | fuzz.py |
