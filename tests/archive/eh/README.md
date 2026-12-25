# Archived EH corpus (TriRV C++ v1: single-track HIR, `-fno-exceptions`)

Decision: `docs/arch/adr-no-exceptions-single-hir.md`.

The 17 `.cpp` files in this directory were moved out of the active `cpp/tests` corpus when the
legacy C-text lowering (`cpp_lower_*.c`, including EH expansion) was retired.  The active C++
frontend (`cpp_ir_emit.c`) deliberately rejects any translation unit carrying `try/catch/throw`
with `带异常处理的 TU`; this is a deterministic rejection assertion in active gates, not a silent
skip.  `mode0_golden_eh.json` keeps the six inline synthetic EH cases (with their old hand-computed
exits) and the two EH catch-table limit cases previously asserted by `cpp_mode0_golden.py`;
their sources are preserved verbatim.

If an `EH-in-HIR` RFC is later approved, use this directory as the semantic regression pack:
restore the 17 sources into the active corpus and revive the expected exits from the frozen table
(`tests/golden/routeb-449962d.json`) plus `mode0_golden_eh.json`.

Expected active-gate behavior today: `tricpp` exits nonzero, writes no artifact, stderr contains
`带异常处理的 TU`.
