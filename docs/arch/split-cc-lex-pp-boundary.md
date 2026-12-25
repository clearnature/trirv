# SPLIT-CC SPLIT-1a：lex/pp 段只读依赖盘点（2026-12-25）

状态：**只读盘点完成；SPLIT-1b 已按本表完成（见[`split-cc-lex-pp-result.md`](split-cc-lex-pp-result.md)）；§六保留最初阻塞记录**。对象：`cc/cc.c` 中 `lex/pp` 段
（当前 `cc/cc.c` **22,507 行**，ctx 前置片抽出后行号）；前置：SPLIT-CC RFC 草案
[`rfc-w53-split-cc.md`](../rfc/rfc-w53-split-cc.md)。本文只报边界/依赖/风险，不含实现。

## 一、段边界（现行 `cc/cc.c` 行号）

| 子段 | 行号 | 行数 | 内容 |
|---|---:|---:|---|
| 词法类型/状态 | 483–609 | 127 | `wide.h` include；`TokKind`/`Token`/`SourceLoc`/`TokSeg`/`LexState`/`LEX`；`TOK_SEG_*`、`TOK_SAVE*`、`tok_at/tok_release/tok_push`；`alias_add/weakg_add/alias_follow` 前置声明 |
| 预处理器 | 610–1648 | 1,039 | `PMacro`/`PpState`/`PP`、`pp_*`（宏表/展开/求值/#include/`pp_process`/`pp_file`/`pp_reset`/`pp_free_state`）；`SrcMap` 的 `PpState` 侧 helper（`pp_process` 内调用） |
| 字符串驻留 + SourceMap | 1649–1768 | 120 | `str_hash/stab_grow/str_intern/str_pool_find`；`SMAP/SMF/SM_*`、`sm_wanted/sm_file_id/sm_mark/sm_lookup/sm_file_name/sm_show/sm_free` |
| 浮点守卫/位置诊断辅助 | 1769–1817 | 49 | `diag_col_on/loc_has_col/lex_loc/float_guard`；`trv_dec_to_tf45`/`trv_fparse_err`/`fparse_diag` 前置声明与标记 |
| 词法扫描 | 1818–2041 | 224 | `lex_escape`（`lex_kernel.h` 适配）、`lex`、`lex_more`（按需流式） |

合计 **1,559 行 / 约 78 个函数定义头（14 个前置声明）**；行数与原 RFC 的 526–2084 口径一致
（ctx 前置片 `-43` 行后整体前移）。`cc/cc.c` 的 AST 段从 2042 行开始。

## 二、跨段依赖实测

### 2.1 区域外使用的状态/入口（`lex/pp` 被外部读取）

- `LEX`：区外出现 **137 次**；实际字段：`IPOS`、`NTOK`、`NSEG`、`SEG`、`LEXLINE`、`LEX_DONE`、
  `SEG_LIVE`、`SEG_LIVE_PEAK`、`FLOAT_SEEN`、`ANON_SEQ`（另 `P` 在 main 末尾清理时读写）。
- `PP`：区外出现 **11 次**；实际字段：`PP_INC`、`NPPINC`；入口：`pp_file`、`pp_reset`、
  `pp_free_state`（另有 `SM_KEY` 被 `cx_init` 置 1、`sm_show` 被 `tok_context` 调用、`sm_free` 被 main 调用）。
- 宏/函数：`tok_at`（区外 82 次）、`TOK_SAVE` 7、`TOK_SAVE_AT` 5、`TOK_RESTORE` 12、`TOK_DROP` 3、
  `tok_release` 2、`lex_more` 2、`str_intern` 2、`str_pool_find` 1、`sm_show` 1、`sm_free` 1。
- 类型：`Token`/`TokKind`/`SourceLoc`/`TokSeg`/`LexState` 由 parser/诊断（`tok_srcloc`、`TokSnap`）使用；
  `PMacro`/`SrcMapEnt`/`SmFile` 仅段内使用。`tok_srcloc` 定义在 parser 段（现 2510 行），不在本段实现内。

### 2.2 段内调用的区外符号

| 符号 | 定义位置 | 调用点（段内） | 处理建议 |
|---|---|---|---|
| `CX` / `cx_errorf` | 原 `cc/cc.c` 顶部；**已抽入 `cc/ctx.c`（本次前置片）** | `lex_more` 的 `CX.diag.bad`、`cx_errorf` 多处（当前 11 处） | 已解：`ctx.h` 提供 `CompileCtx`/`CX`/`cx_errorf` |
| `alias_add` / `weakg_add` | `cc/cc.c` 后段（Link/弱别名区，约 19250 行） | `lex_more` 的 `#pragma weak` 解析（2 处） | 提到 extern（去 static）或在 lex/pp 内前置 extern；定义留原位 |
| `trv_dec_to_tf45` / `fparse_diag` | `cc/cc.c` 后段（`declit.c` include 后，约 20744 行） | `lex_more` 浮点字面量路径（各 2 处） | 定义去 static（或前置 extern 声明）；`trv_fparse_err` 保持段内 static，同一 TU 可见 |
| `str_*`/`sm_*` | 本段内 | 段内 | 随段移动；`str_pool_find` 区外唯一调用点在 `cc/cc.c:5766`，需保留可见性 |

> 上文行号为本盘点时工作树（ctx 前置片抽出后的 `cc/cc.c`）；代码移动前按最新行号复核。

### 2.3 内部子段耦合

`pp_process`/`pp_file` 调用 `sm_wanted/sm_file_id/sm_mark/sm_lookup`；`lex_more` 调用
`str_intern` 与 `float_guard`/`lex_escape`；`sm_free` 被 main 调用、`sm_show` 被 `tok_context` 调用。
因此**lex 与 pp 不建议再拆成两个原子片**（会引入第二份状态头与跨片前置声明）；建议作为一个 `lex/pp`
模块整体迁出，再在其内部分文件（若需）。

## 三、自举/构建口径风险（必须先处理）

1. **复制源树的 include 路径**：`tests/_selfhost_master.py` 把 unity 依赖拷到
   `tmp/selfhost_master/<key>/src/`，其中 `stage_instr` 编译命令目前只有
   `-I cpp/c/port`（无 `-I <srcdir>`）。若新模块放进 `cc/lex/` 并在模块内 `#include "ctx/ctx.h"` 或
   `#include "arena.h"`，`stage_instr` 会找不到头；必须在 `_selfhost_master`（及同口径的复制源编译点）
   加 `-I rel(srcdir)`，或把模块放 `cc/` 顶层（与 ctx 前置片同法）。
2. **直接 `cc/cc.c` 编译点无 `-I cc`**：`tests/_build_cache.py::build_host_cc`、`tests/safety_rails.py::warning_count`、
   `tools/diffid.py` 的基线自建命令、`tools/gate_fast.sh` 的 gcc/clang 命令仅带
   `-I cpp/c/port_host`（`build_unified_driver`、std_lock 已有 `-I cc`）。若模块进子目录，需统一加
   `-I cc`（缓存键/构建命令同步），否则宿主构建先红。
3. **标准锁逐文件 lint**：`selfhost_std_lock` 的 `compiler_sources` 自动纳入 `cc/{ctx,lex,...}/` 的
   `.c/.h`；每个 `.c` 会单独编译（`-std=c23 -pedantic -Werror`）。模块内不能依赖 `static` 跨文件符号
   （`cx_errorf`/`CX` 已因此改为 extern；`alias_add` 等按 §2.2 处理）。
4. **golden/账本面**：`cc/cc.c` 改动会改 `hir_general_c_sha.json` 的 `S:cc/cc.c`；若新文件在
   `cc/*.c` 顶层或纳入扫描，新增 `S:cc/<file>.c` 条目；`selfhost_std_lock` 的 L 账本需记录新
   `cc/cc.c` sha16/ratchet/heap；`unsafe_block_lock` 的 `SCAN_CC` 应纳入新文件并保持计数不升。

## 四、建议的下一片（待批/待实施）

- **前置片已落（本次工作树）**：`cc/ctx.c/h` 抽出 `CompileCtx`/`CX`/`cx_errorf`/`err_gate`，
  ctx 由 `cc.c` unity include；`ctx.c` 独立 lint 通过；`CX`/`cx_errorf` 改 extern 是 lex/pp 前置条件。
- **SPLIT-1b（下一片，改 `cc/cc.c`）**：按本表整体迁 `lex/pp`（1,559 行）到独立模块；先改
  `_selfhost_master`/直接编译点的 `-I` 口径或采用顶层文件；同步 `alias_add`/`weakg_add`/
  `trv_dec_to_tf45`/`fparse_diag` 可见性；再跑定向门禁（`diffid`、`std_lock`、`unsafe_block_lock`、
  `hir_general_c` 重冻、`selfhost_heap`/L3、`w53_driver_*`/`w53_hir_oracle`）。未完成前不合并、不推送。

## 五、不做的

不在本片重命名 `cpp/c`、不改 `cpp_ir_*`、不改 HIR 节点/私有编码/ABI；不重开 legacy C 文本路径；
不将 `cpp_frontend_core.c` 纳入 `CORE_SOURCES`（另项评估）；不动 M4-1b `cc_host`/Tier 0–2。

## 六、SPLIT-1b 实施预检阻塞（2026-12-25；已由方案 A + SPLIT-1b 解决，保留记录）

- 按本表试迁 `cc/cc.c:483-2041` → `cc/lex/lex_pp.c`（unity include；补 `-I cc` 到直接编译点；跨段
  符号改 extern）：宿主构建、`diffid`、`w53_driver_*` 等可跑，自编译 stage1 sha 仍为 `064dc0ce…`。
- **阻塞 1（硬门禁 `unsafe_block_lock`）**：`tests/unsafe_block_lock.py::strip_source` 先删字符串再删
  字符字面量，遇到含引号的 char 字面量（`'\''`、`'"'` 等）会误开跨行字符串匹配并吞掉后续代码；原
  `cc/cc.c` 把 lex/pp 与后续段放在同一文件，误匹配恰好遮住大量模式。迁出后扫描计数由
  **30/164/136 = 330** 变为 **33/187/174 = 394**（未修扫描器口径）；用稳健去注释/去字符串口径实测
  为 **35/198/175 = 408**，超过 `BASE-A2` 硬上限 **353** 与 `TOTAL_BASELINE=353`。**不能靠抬基线或
  保留假遮蔽绕过**；需先裁决扫描器/基线口径（修扫描器并重定基线，或采用其他经批准口径）。
- **阻塞 2（源码锚点）**：`cc_fparse_edge`（67/2）、`cc_float_guard`（51/53 通过）等按源文本/行号
  锚定 lex 段的测试需随迁同步更新。
- 处置：试验改动全部回滚，工作树保持 `bec9aff`（ctx 切片已提交）；SPLIT-1b 暂停待裁决。
  `cc/lex/lex_pp.c` 未入库；`tools/clang_format_files.txt` / `SCAN_CC` / `CORE_SOURCES` 均未改。
