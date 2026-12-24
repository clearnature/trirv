# W5.2-2b：C++ 词法列与 lex_error 行列接口（B2，2026-12-24）

状态：**已落地（本地提交 `13d2b7f`，未推送）**。上一检查点：`5a0d928`（B1/W5.2-2a）；本片范围：`cpp/c` 的 `Tok`/`PTok` 补列、`cpp_lex` 维护行列、`lex_error` 接 `(line,col)`、默认输出不变与 `TRV_DIAG_COL` 开关、冻结 dump 口径不变。改动面：`cpp/c/cpp_lexer.h`、`cpp/c/cpp_parser.h`、`cpp/c/cpp_lexer.c` + 新锁 `tests/w52_cpp_loc.py`（注册 fast）。

## 一、改动

- `cpp_lexer.h`：`Tok` 增 `int col;`（1 起始字节列）；`cpp_parser.h`：`typedef Tok PTok;`（与 lexer 同布局，消除两份结构体漂移）。
- `cpp_lexer.c`：`line_start` 记录物理行首（主循环换行与块注释内换行复位）；每个 token 起点 `tcol = i - line_start + 1`，6 类 token 写 `toks[n].col=tcol`，EOF 写 `ecol`；`lex_error(int line, int col, const char *what)` 默认仍 `[LexError] L%d: %s`，`TRV_DIAG_COL=1` 时 `[LexError] L%d:%d: %s`（guest `getenv` 恒 NULL → 默认）。
- **冻结快照口径不变**：`tricpp selftest-lex` 仍只输出 `kind\x1fval\x1fline`，`cpp_cport_lexer` 144/144 冻结 SHA 全等（新增 col 不进 TSV dump）。
- 未改 C 侧 Token 45 tryte 布局、cc/cc.c（B1 sha `b3ccfc652c9408d6` 不变）、HIR/Arena、`cpp` parser/sema 现有诊断文本；`parse_err` 仍按行（col 仅存入 Tok 供后续诊断层消费，B5 再统一）。

## 二、锁与定向回归

- 新锁 `tests/w52_cpp_loc.py`（fast 套件）：**7 PASS / 0 FAIL**；`--red` **10 PASS / 0 FAIL**（删换行 `line_start` 复位 / 删 `tcol` 列计算 / 删 `diag_col_on` 三变异均被 source_problems 报出）。行为覆盖普通 token 行列（`int@1:1, main@1:5, (@1:9, void@1:10, )@1:14`）、跨行块注释后列（`char@2:7`）、字符串/字符字面量列（`"ab"@2:17, CHAR@3:10`）、>255 列长行（`int@1:301, ;@1:310`）、`lex_error` 默认 `[LexError] L3: 非法字符` 与 `TRV_DIAG_COL=1` 的 `L3:15`。
- 定向回归：`cpp_cport_lexer` **144/0**（快照不变）；`cpp_cport_reject` 130/0；`cpp_cport_cli` 12/0；`cpp_cport_diagcodes` 6/0；`hir_ptrarith` 273/0；`hir_char_cast` 106/0；`unsafe_block_lock` 31/0（`BASE-A2` 350/353，fixed_char_buf 182）。
- `hir_general_c` golden 重冻 **237/0**（116 条）：`S:cpp/c/cpp_lexer.c` 源/产物变；另 10 个 `S:cpp/c/*.c`（`cpp_ast.c`、`cpp_parser*.c` 8 文件、`tricpp.c`）产物变——因包含改布局的 `cpp_lexer.h`/`cpp_parser.h`（`Tok` 加 col、`PTok` 别名）；其余 105 条不变，非白名单静默变更。
- **`diffid`：成立** — 基线 72c1bc1 未前移；53 输入 / 接受 52 / 对象 52 同 0 异 / 链接 4/4 / ASan 0；自编译 1,271,344 B sha `f1f1f7416f29d6f5…`（与 B1 同，`cc/cc.c` 未变）。
- **`selfhost_heap`**：17/0，峰值 **14,094,153 / 50,266,112 = 28.039%**（与 B1 完全相同；`cc/cc.c` 未变，VM 插桩自编译 480s；距 33% 硬停 4.9609 点）。
- **提交门禁**：`.githooks/pre-commit --fast` **通过** — 281 套 509.8s（PASS 281 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0），提交 `13d2b7f`（非 `--no-verify`）；日志 `tmp/w52_probe/b2_commit.log`。全量门禁生成物 `cpp/c/SELFHOST-GAP-MATRIX.md` 同步：`cpp_lexer.c` 仍 LINK 缺口，首个未解析符号由旧 `fprintf` 变 `getenv`（`diag_col_on`），缺口分类未变。

## 三、边界

- `lex_error` 只统一 C++ 词法的位置输入与列开关；`parse_err`/`sema_error` 仍是旧行/码口径，统一留 W5.2-5。
- 列号基于输入 C++ 源文本（cpp 前端无预处理）；宏展开原位置仍需 W5.2-3/4 的预处理源映射。
- 不改 `cpp_ir_dual` 产物字节；完整回归由 fast 门禁 + 全量复验。
