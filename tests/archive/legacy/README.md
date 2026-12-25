# Archived legacy C-text / dual-track tools and tests (T1.4, 2026-12-25)

Decision: `docs/arch/adr-no-exceptions-single-hir.md` — TriRV C++ v1 is single-track Typed-HIR
(`-fno-exceptions`).  The 12 `cpp_lower_*.c` files, `--text` and `TRV_CPP_IR=0` were retired.
Anything whose only job was consuming the C-text lowering, mode0/mode1 dual-track byte identity,
or the historical frozen C-text oracle is moved here and removed from the active gate registry
(`tests/run_all_tests.py`).  Nothing here is imported or run by active gates.

| Archived item | Former role | Replacement / note |
|---|---|---|
| `cpp_byte_identity_wl.py`, `byte-identity-whitelist.yaml` | X1 dual-track byte-identity whitelist consumer (`--red`) | w53_hir_oracle 348 frozen HIR outputs + cpp_corpus_hir_sha.json |
| `cpp_cross_backend.py` | L7 runtime dual C backend (trirv_cc + tri-tcc) on C-text | HIR-only pipeline exercised by cpp_cport_e2e / selfhost_l2* |
| `cpp_cport_lower.py`, `lower_diff.sh`, `lower_freeze.py` | C-text lowered_sha256 golden checks | retired C text; HIR goldens in tests/golden/cpp_*_hir_sha.json |
| `audit_cport_fuzz.py` | mutation fuzz over C-text lowering | retired; HIR mutation red locks in cpp_ir_dual / cpp_ir_gate_negative |
| `audit_cpp_subset.py`, `coverage_cport.py`, `ir_coverage.py`, `oracle_coverage.py` | historical coverage/oracle reports over C-text | historical only |
| `cpp_oracle_diff.py`, `cpp_oracle_strict.py`, `oracle_strict.py` | L1-L5 clang++ differential over C-text lowering | host clang++ oracle retained per-case in cpp_mode0_golden; w53_hir_oracle pins HIR bytes |
| `routeb_golden.py`, `tools/routeb_golden.py` | replay/freeze of 130 C-text lowered hashes | frozen JSON retained as historical expectations; active HIR goldens replace the C hash |
| `x1_preflight.py`, `x1_fallback_classify.py` | X1 fallback preflight/classification on C-text | historical only |

Kept active: `w53_hir_oracle.py` (348 HIR-only golden), `tests/golden/*_hir_sha.json`, per-case host
clang++ checks in `cpp_mode0_golden.py`/`t2b3_vroot.py`, and `cpp_semantics_fuzz.py` (migrated to HIR).
