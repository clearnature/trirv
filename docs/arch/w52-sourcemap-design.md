# W5.2-3 / B3 源映射设计（只读契约，2026-12-24）

状态：**设计冻结；B3-1 只落 cc 侧最小旁路 SourceMap，不动 `cpp/c/cpp_lexer` 与 144 例冻结快照**。
关联：`docs/arch/w52-execution-plan.md`、`docs/arch/w52-unified-lex-recon.md`、`docs/arch/w52-srcloc-slice1.md`。

## 1. 边界裁决（用户拍板）

- **C++ 预处理边界**：`cpp/c/cpp_lexer` 保持纯 raw-token 词法器；`#` 仍按非法字符拒绝，`cpp_cport_lexer` 144 例冻结 TSV 不改。C++ 预处理将来作为**独立前置 pp 管线**（W5.3 driver 或显式模式开关复用 C 的 pp），不在 B3 把 pp 塞进 `cpp_lexer`。
- **B3-1 范围**：只改 `cc/cc.c`，建立 C 侧最小 SourceMap 旁路表；默认路径零行为偏移；映射仅经 `TRV_DIAG_COL=1` / `TRV_CTX=1` 暴露。C++ 侧位置只在 W5.2-2b 已有的 Tok col 与本丝无关。
- 非目标：per-token 宏实参展开栈、`#line` 后反向逻辑行完整重排、C++ 预处理、新 Token/HIR 字段、新诊断默认文案。

## 2. 数据结构与不变量

- **Token 45 tryte 锁不动**：不加 `file`/`out_line` 字段；`SourceLoc` 仍 `{line,col}`；映射只在旁路表，不进 token 段。
- **旁路表条目（稀疏段，非逐行）**，6 个 9-tryte int：
```
typedef struct { int key; int file_id; int parent; int src_line; int depth; int flags; } SrcMapEnt;
```
  - `key` = 该段起始的**逻辑行**（与 `Token.line`/`LEXLINE` 同值；`#line` 重置后仍对齐）。
  - `file_id` = 文件名驻留索引；`parent` = include 父文件索引（顶层 −1）；`depth` = include 深度。
  - `src_line` = 段起点对应的源行；段内按 `src_line + (line - key)` 线性映射。
  - `flags` bit0 = 宏跨行（`extra>0`，标在展开起始行）。
  - 文件名用**既有 `str_intern()`** 驻留（不复制第二份、无 `char[]`）；`file_id` 是 `SM_FILES[]` 指针表下标；`parent/depth` 由 `SM_FRAME[65]` 记录栈推导（include 进入/返回更新，`#line` 更新 depth0 当前文件）。
- **零新增固定 char 缓冲**：实现只用 int/指针数组与 `fprintf` 直接输出；`fixed_char_buf` 保持 **182/182**，`BASE-A2` 保持 350/353 或更低；不得出现 `char nb[48]` 类本地/静态数组。

## 3. 构建与映射语义

- `SM_ON = getenv("TRV_DIAG_COL")=="1" || getenv("TRV_CTX")=="1"`（host 可开关；guest `getenv` 恒 NULL → 默认关、零分配）。默认编译不建表、不分配、不改产物/诊断。
- `pp_process` 在三条输出路径维护 `SM_KEY`（镜像 lexer 的 `LEXLINE`）与逻辑行：
  1. 普通逻辑行：起始源行 `src_start = PP.PP_LINE - phys - extra + 1`；`sm_mark(SM_KEY, src_start, depth, extra>0)`；输出 `1+extra` 个换行后 `SM_KEY += 1+extra`。`#define`/`#if` 等无输出行不推进 `SM_KEY`，下一行新段自动记录偏移。
  2. `#pragma`：无 token 行，记录后 `SM_KEY += 1`。
  3. `#line N ["file"]`：输出 `# N` 行标记后 `SM_KEY = N`；下一普通行按 `PP.PP_LINE=N`、新 `PP_FILE` 记录；`#line`/`__FILE__`/`__LINE__` 现有展开语义不变。
  4. `#include`：`pp_process` 递归传 `depth+1`；子文件段记录 `file_id`、`parent=SM_FRAME[depth-1]`、`depth`；返回父文件后下一行新段记录恢复 `parent/depth`。无额外输出标记，默认行号行为不变。
- 段合并：若与上一条段同 `file/parent/depth/flags` 且线性延续，复用段不新增条目。追加按时间序；查询从尾向前找最近 `key<=line` 的段（兼容 `#line` 跳号/回退的 epoch 语义），返回 `(file, src_line+(line-key), depth, flags, parent)`。

## 4. 生命周期、增长与毒化边界

- 表在 `pp_file` 处理期间按需 `malloc/realloc`；初容 64 段、文件表 8 项；均按 **1.5×** 增长（`need>=cap` 时扩到 `cap*3/2`，至少 `need+1`），无固定上限假设、无定长截断。
- `SM_ON=false` 时不分配任何堆块；`SM_ON=true` 时表为宿主诊断/测试用旁路对象，`P_PARSE`/Arena 不接管，不触碰 `FBLOCKS`/`LEXP`/realloc 增长对象；实现无 arena 调用（默认开毒化不刷这些块；毒化只作用 Arena 分配路径）。
- 释放：`main` 在 `parse_program()` 后、`free(src)` 同段调用 `sm_free()`（释放段表与文件指针表；驻留名随 `LEX.STAB` 生命周期退出进程）。解析期诊断可用映射，parse 后无读者。
- 不改变 `selfhost_heap` 默认口径（guest `getenv` 恒 NULL，表不分配）；若宿主开关测试分配，需独立于 selfhost 测点。

## 5. 可见性与验收锁

- 默认：`TRV_DIAG_COL` / `TRV_CTX` 均未设 → 零 map 输出、零产物/诊断字节偏移（`diffid` 0、`hir_general_c` golden 仅 cc.c 重冻、w52 系列维持）。
- `TRV_CTX=1`：`tok_context()` 在既有 token 行后输出 `src=<file>:<src_line> d=<depth> m=<0|1> [parent=<file>]`；当前 token 与错误点均可见映射。
- `TRV_DIAG_COL=1`：`float_guard` / `fparse_diag` 诊断输出后追加同一 `sm_show` 行；默认 `L%d`/`L%d:%d` 主文本不变。
- 新锁 `tests/w52_sourcemap.py`（fast）：include 内/外位置与 depth/parent、`#line` 切换 file/logical line、宏跨行 `key=起始行` 与 `m=1`、默认无 `src=` 输出；结构锚 + `--red` 变异（删 `sm_mark` / 删 `SM_ON=sm_wanted()` / 删 `sm_show` 调用必红）；`BASE-A2` fixed_char_buf ≤182。
- B3-1 必跑：`diffid` 0 + `selfhost_heap` 实测 + `fast`（提交钩子）+ `BASE-A2`；`selfhost_l3` 在推送前与全量 303 套一起复跑（B3 不推送）。
