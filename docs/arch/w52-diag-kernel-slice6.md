# W5.2-5 / B5：共享诊断内核 + C++ 列开关上移 driver（2026-12-25）

状态：**已实现（本地待回填/未推送）**。依据 [`w52-unified-lex-recon.md`](w52-unified-lex-recon.md) §3 的 B5 与 B3 后备忘（`cpp_lexer.c` getenv 上移）；前序 B4（`59e912f`）。

## 一、实现

- 新增 `cc/diag_kernel.h`（68 行；共享头，纳入 `selfhost_std_lock.CORE_SOURCES` 自动 lint）：
  - 级别枚举 `DIAG_SEVERITY_ERROR/WARNING`；类别码 `DIAG_CODE_GENERIC/PP/LEX/PARSE/SEMA/LIMIT/INTERNAL`；默认上限 `DIAG_CAP_DEFAULT = 20`；
  - `DiagState { count, limit, bad }`；`diag_init(d, limit)`；`diag_emitv(d, severity, code, fmt, ap)` 在 `d == NULL` 时只输出不计数（C++ 首错硬退），`d != NULL` 时输出、计数并置 `bad=1`，已 `bad` 时不输出不计数（级联抑制）；`diag_emit(...)` 变参包装；`diag_limit_hit(d)` 判 `count >= limit`；
  - 默认文本由调用方格式串传入，不改变任何既有诊断文本。
- `cc/cc.c`（22,548 行，sha16 `c29e8b4885ca6d25`）：`#include "diag_kernel.h"`；`CompileCtx` 的 `err_cnt/err_cap/err_bad` 三字段合并为 `DiagState diag`；`cx_errorf` 走 `diag_emitv(&CX.diag, DIAG_SEVERITY_ERROR, DIAG_CODE_GENERIC, fmt, ap)` + `diag_limit_hit(&CX.diag)`，达到上限用 `diag_emit(NULL, ..., DIAG_CODE_LIMIT, "trirv_cc: too many errors, stopping\n")` 后 `exit(1)`；`cx_init` 调 `diag_init(&CX.diag, DIAG_CAP_DEFAULT)`；约 20 处字段引用迁到 `CX.diag.*`。默认文案、`err_cap=20`、`bad` 每行/声明首错抑制、级联丢弃行为不变（`cc_multi_error` 38/0）。
- `cpp/c/cpp_lexer.h/.c`（179 行，sha16 `bf9246cc9762c54a`）：删 `diag_col_on`/`getenv("TRV_DIAG_COL")`；增 `static int lex_diag_col;` 与 `void cpp_lex_set_col(int on)`；`lex_error` 走 `diag_emit(NULL, DIAG_SEVERITY_ERROR, DIAG_CODE_LEX, ...)` 并保留默认 `[LexError] L%d: %s` 与列模式 `[LexError] L%d:%d: %s` 文案；词法层不再直接依赖 env/libc getenv。
- `cpp/c/cpp_parser.c`（249 行）：`parse_err` 与 `P_expect` 的 `fprintf+exit(2)` 换 `diag_emit(NULL, ..., DIAG_CODE_PARSE, ...)+exit(2)`，格式逐字不变。
- `cpp/c/cpp_sema_build.c`（234 行）：`sema_error` 换 `diag_emit(NULL, ..., DIAG_CODE_SEMA, "[SemaError] %s: %s\n", code, msg)+exit(2)`。
- `cpp/c/tricpp.c`（168 行）：`main` 开头读 `getenv("TRV_DIAG_COL")` 并 `cpp_lex_set_col(...)`（guest getenv NULL→0）；driver 拥有环境开关。
- 测试夹具：`tests/w52_cpp_loc.py` 驱动调用 `cpp_lex_set_col` 并更新结构锚/红变异（`cpp_lex_set_col` 消失必红）；`tests/selfhost_std_lock.py` `CORE_SOURCES` 纳管 `diag_kernel.h`；`tests/run_all_tests.py` 注册 `w52_diag_kernel.py`。
- 边界：可选源码片段（诊断附带源码行）本片未做，留后续；C++ 仍首错 `exit(2)`（不做多错恢复）；C 侧 `cx_errorf` 统一 `DIAG_CODE_GENERIC`（类别码先统一提供，不改变现有文本）。

## 二、锁与回归

- 新锁 `tests/w52_diag_kernel.py`（fast）：S 结构锚（共享头/`CX.diag`/旧 `CX.err_*` 撤除/`cpp_lexer` 无 getenv/parser/sema/driver 接入）+ B 内核状态驱动（计数、级联抑制、上限判定、NULL 状态、默认输出）+ B `tricpp selftest-lex` 默认 `[LexError] L3:` 与 `TRV_DIAG_COL=1` `[LexError] L3:15:`；**3/0**；`--red` **7/0**（删 cx_errorf 共享输出 / 改坏 setter / 删 driver setter 调用 / 改坏级联判断）。
- 定向：`w52_cpp_loc` 7/0（`--red` 10/0）；`w52_sourcemap` 7/0；`w52_srcloc` 8/0；`cc_multi_error` 38/0；`cc_host_matrix` 15/0；`lex_escape` 336/0；`cpp_cport_lexer` 144/0；`cpp_cport_reject` 130/0；`cpp_cport_cli` 12/0；`cpp_cport_diagcodes` 6/0；`cpp_cport_parse` 130/0；`cpp_cport_sema` 77/0；`cpp_cport_lower` 77/0；`cpp_cport_capacity` 12/0；`cpp_cport_units` 15/0；`w52_lex_kernel` 2/0；`w51_token_stream` 8/0；`selfhost_build` PASS；`unsafe_block_lock` 31/0（**350/353**）；`test_script_paths` 18/0。
- `cpp/c/SELFHOST-GAP-MATRIX.md` 重生成：`cpp_parser.c` / `cpp_sema_build.c` 首个未解析符号变为 `vfprintf (in diag_emitv)`；`cpp_lexer.c` 仍 `strcmp`。
- golden：`hir_general_c` 重冻 **237/0**（116 条；仅 5 源条目 `S:cc/cc.c`、`S:cpp/c/cpp_lexer.c`、`S:cpp/c/cpp_parser.c`、`S:cpp/c/cpp_sema_build.c`、`S:cpp/c/tricpp.c` 的源/产物变，其余 111 条不变）。
- `selfhost_heap`：**17/0**，峰值 **14,277,951 / 50,266,112 = 28.405%**（parsed 14,229,747；较 B4 +41,625 / +0.083 点；距 33% 硬停 4.595 点；VM 插桩自编译 484s）。
- `selfhost_std_lock`：**219/0 PASS**（`diag_kernel.h` 纳入 `CORE_SOURCES` 自动 lint；账本 B5 条目校验通过）。
- fast 提交钩子：**通过 — 285 套 463.2s**（PASS 285 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0；代码提交 `5f58f96`；日志 `tmp/w52_probe/b5_commit.log`）；full 308 套留里程碑/pre-push。

## 三、边界

- 不改 Token 45-tryte/4096 段锁、C++ raw-lex/144 冻结 TSV、HIR/Arena、默认诊断文案；新增头无位运算/移位/浮点/固定 char 缓冲。
- 不宣称 W5.2 完成；不推送。
