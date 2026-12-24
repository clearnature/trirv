# W5.2-2a：SourceLoc 诊断入口与列开关（B1，2026-12-24）

状态：**已落地（本地提交 `5a0d928`，未推送）**。上一检查点：`origin/cpp-frontend` = `05c0d91`；本片目标：`cc/cc.c` 诊断点迁 `tok_srcloc()` 行列、`float_guard`/`fparse_diag` 接 `SourceLoc`、默认文本保持、列输出开关隔离。总量：`cc/cc.c` 净 **+19 行**（+103/−84，≤50 净增；行数 22,481→22,500，sha16 `b3ccfc652c9408d6`）。

## 一、改动

- `cc/cc.c` 新增 `tok_line(Token*)` / `cur_line()`：以 `tok_srcloc()`（`SourceLoc{line,col}`）为唯一读取口；64 处 `cur()->line`、3 处 `tok_at(LEX.IPOS-1)->line`、2 处 `t->line` 全部迁走，不再直读 `Token.line`（`tok_srcloc`/`TokSnap` 自身除外）。
- `float_guard` / `fparse_diag` 参数由 `int line` 改为 `SourceLoc loc`；词法层用 `lex_loc()`（`LEX.LEXLINE`/`LEX.LEXCOL`）传 token 起始行列，语义层 `loc_line(line)` 保留原有行号，列=0。
- 默认输出不变：`TRV_DIAG_COL` 未设时仍输出 `L%d`；`TRV_DIAG_COL=1` 且 `col>0` 时输出 `L%d:%d`。不新增任何固定 `char[]` 缓冲（避免 `BASE-A2` fixed_char_buf 越线；`unsafe_block_lock` 31/0，350/353）。
- 未改 `Token` 45-tryte 布局、token 段、`SourceLoc` 结构；`lex_error`（`cpp/c`）仍归 W5.2-2b（需先给 `cpp/c` `Tok` 补列/位置表，B0 已列明）。
- 测试锚点同步：`tests/cc_complex_nested.py`、`cc_float_parse.py`、`cc_float_threeway.py`、`cc_float_guard.py`、`cc_fparse_edge.py`；`tests/w52_srcloc.py` 增 B1 结构与 `TRV_DIAG_COL` 行为锁（8/0，`--red` 11/0）。

## 二、定向回归

- `tests/w52_srcloc.py` **8 PASS / 0 FAIL**；`--red` **11 PASS / 0 FAIL**（默认 `L3: error...` 不变；`TRV_DIAG_COL=1` → `L3:16: error...`）。
- `cc_complex_nested` 24/0；`cc_float_parse` 29/0；`cc_float_threeway` 17/0；`cc_float_guard` **59/59**；`cc_fparse_edge` **69/0**；`cc_multi_error` **38/0**；`unsafe_block_lock` **31/0**（`BASE-A2` 350/353，fixed_char_buf 182）。
- `hir_general_c` golden 重冻 **237/0**（116 条；仅 `S:cc/cc.c` 源 `aef28b0d…`→`b3ccfc65…` / 产物 `f3daa3fc…`→`040a03d6…` 变化，其余 115 条逐字节不变）。
- **`diffid`：成立** — 基线 `72c1bc1` 未前移；53 输入 / 接受 52 / 对象 52 同 0 异 / 链接 4/4 / ASan 0；自编译 1,271,344 B sha256 `f1f1f7416f29d6f5…`。
- **`selfhost_heap`**：17/0，峰值 **14,094,153 / 50,266,112 = 28.039%**（解析 14,059,125 → 峰值 14,094,153；较首片 14,049,270 +44,883 / +0.089 点；超 28.00% 线 19,642 tryte；距 33% 停线 4.9609 点；VM 插桩自编译 481s）。按用户决策：**不为死守 28.00% 微调**，按实测记录继续，撞 33% 才停；堆对源码形状呈 ±33K 台阶响应。
- **提交门禁**：`.githooks/pre-commit --fast` **通过** — 280 套 519.6s（PASS 280 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0），提交 `5a0d928`（非 `--no-verify`）；日志 `tmp/w52_probe/b1_commit.log`。

## 三、边界

- `cx_errorf` 仍是共同 varargs 汇聚点；本片统一的是位置来源（`SourceLoc`/`tok_srcloc`）与位置型助手入口，并非把全部 `L%d` 格式串改成统一诊断码（留 W5.2-5）。
- `TRV_DIAG_COL` 走 `getenv`（host 可测；guest 无 env → 默认仍 `L%d`）；编译器命令行开关留待 W5.2-5 统一诊断层。
- 不改 HIR/Arena/Token 布局；不宣称 W5.2 完成；W5.2 每片硬停线仍为 33%。
