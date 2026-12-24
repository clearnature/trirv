# W5.2-3 / B3-1：cc 侧紧凑 SourceMap 旁路表（2026-12-24）

状态：**已落地（本地提交 `5d6152a`，未推送）**。设计：`docs/arch/w52-sourcemap-design.md`（已冻结）；上一检查点 `0caac96`（B2 后）；本片仅改 `cc/cc.c` + 新锁 `tests/w52_sourcemap.py` + `run_all_tests` 注册；`cpp/c` 与 144 例冻结快照不动。

## 一、实现

- 新增 `SrcMapEnt{key,file_id,parent,src_line,depth,flags}` 稀疏段表与 `SmFile{name}` 文件表；文件名经既有 `str_intern()` 驻留（不复制第二份），`file_id` 为下标；无任何新 `char[]`（`BASE-A2` fixed_char_buf 保持 **182**，总计 **350/353**）。
- `SM_ON = sm_wanted()`（`TRV_DIAG_COL=1` 或 `TRV_CTX=1`；guest `getenv` 恒 NULL → 默认关，零分配、零产物/默认诊断偏移）。表初容 64 段 / 8 文件，`malloc/realloc` 按 1.5× 增长；无 Arena 调用。
- `pp_file` 设 `SM_ON`、`SM_FRAME[0]=主文件`；`pp_process`：
  - 普通行：`src_start = PP.PP_LINE - phys - extra + 1`；`sm_mark(src_start,depth,extra>0)`；输出 `1+extra` 换行后 `SM_KEY += 1+extra`；`#define/#if` 等无输出行不推进 `SM_KEY`，下个输出行自动新段。
  - `#pragma` 输出行：`sm_mark` + `SM_KEY+=1`。
  - `#line N`：输出行标记后 `SM_KEY=N`（`PP_FILE/PP_LINE` 现有语义不变）；`#line`/`__FILE__`/`__LINE__` 宏值保持原行为。
  - `#include`：`pp_do_include` 进入子文件前记录 `SM_FRAME[depth]=父文件ID`，子 `pp_process(depth+1)` 段带 `parent/depth`；返回父文件后新段恢复。
  - 段合并：同 `(file,parent,depth,flags)` 且线性延续复用；查询从尾向前找最近 `key<=line` 段（兼容 `#line` 跳号）+ `src_line+(line-key)`。
- 可见性：`tok_context()`（`TRV_CTX=1`）对当前 token 打印 `src=<file>:<src_line> d=<depth> m=<flags> [parent=<file>]`；`float_guard`/`fparse_diag` 在 `TRV_DIAG_COL=1` 主文本后追加同一 `sm_show` 行；默认完全无 `src=` 输出。`main` 在 `parse_program()` 后 `sm_free()`。
- 未改 `Token` 45-tryte 布局、HIR/Arena/`cpp/c`、默认诊断文案与产物。

## 二、锁与回归

- 新锁 `tests/w52_sourcemap.py`（已注册 fast）：**7 PASS / 0 FAIL**；`--red` **10 PASS / 0 FAIL**（删 `SM_ON=sm_wanted()` / 删普通行 `sm_mark` / 删 `tok_context` `sm_show` 三变异均被 `source_problems` 报出）。
  - 行为：include 内错误 `src=inc.h:3 d=1 m=0 parent=main_inc.c`；include 返回父文件 `main_after.c:5 d=0 m=0`；`#line 400 "zz.c"` → `zz.c:403 d=0 m=0`；宏跨行 → `main_macro.c:4 d=0 m=1`；`TRV_DIAG_COL=1` hex 浮点 → `L50:29` + `src=zz.c:50`；默认 → `L50:` 且无 `src=`。
- 定向回归：`w52_srcloc` 8/0、`w52_cpp_loc` 7/0、`cc_pp` 89/0、`cc_multi_error` 38/0、`cc_complex_nested` 24/0、`cc_float_parse` 29/0、`cc_float_threeway` 17/0、`cc_fparse_edge` 69/0、`cc_float_guard` 59/59、`unsafe_block_lock` 31/0（350/353）。
- `hir_general_c` golden 重冻 **237/0**（116 条；仅 `S:cc/cc.c` 源 `b3ccfc65…`→`5a4e2376…` 变化，其余 115 条不变）。
- **`diffid`：成立** — 基线 `72c1bc1` 未前移；53 输入 / 接受 52 / 对象 52 同 0 异 / 链接 4/4 / ASan 0；自编译 1,276,033 B sha256 `b1b58e1987104e54…`。
- **`selfhost_heap`**：17/0，峰值 **14,106,636 / 50,266,112 = 28.064%**（解析=编译 30,883,852 − 16,777,216；较 B1 14,094,153 +12,483 / +0.025 点；超 28.00% 线 32,125 tryte；距 33% 硬停 4.9361 点；VM 插桩自编译 490s；`fixed_char_buf` 182 无新增）。
- **提交门禁**：`.githooks/pre-commit --fast` **通过** — 282 套 531.9s（PASS 282 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0），提交 `5d6152a`（非 `--no-verify`）；日志 `tmp/w52_probe/b3_commit2.log`。

## 三、边界

- 本片是 line-granularity 旁路表：覆盖 include 栈（file/parent/depth）、`#line`/逻辑行、include 行偏移、宏跨行调用起始行（`m=1`）；**不做** 宏实参 token 级展开栈（留后续词法/预处理片），C++ 无预处理边界保持（冻结快照 144 例不动）。
- 默认（无开关）源映射不分配、不输出；`TRV_DIAG_COL`/`TRV_CTX` 为 host 诊断开关（guest 无 env）。
- 不改 Token 45 tryte / `cc/hir.*` / 私有 HIR 编码；不宣称 W5.2 完成；本地提交不推送。
