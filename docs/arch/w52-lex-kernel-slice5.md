# W5.2-4 / B4：C / C++ 共享词法内核（2026-12-24）

状态：**已实现（本地提交待回填/未推送）**。依据 [`w52-unified-lex-recon.md`](w52-unified-lex-recon.md) §3 的 B4；前序 B3-1（`5d6152a`）、T1（`917b51f`）、T2（`c928d70`）。

## 一、实现

- 新增 `cc/lex_kernel.h`（333 行；单一共享头，无 `.c`/无新增构建单元）：
  - 方言枚举、字符类 `lex_is_digit` / `lex_digit_val` / `lex_id_start` / `lex_id_cont`（C 仅 ASCII；C++ 保留 `bytes>=0x80` 作标识符字符）；
  - 关键字：合并 `LEX_KEYWORDS[]`（82 词，附 `in_c`/`in_cpp` 列）与 `lex_keyword_hit`/`lex_is_keyword(s, dialect)`；替代 `cc.c` 58 词表与 `cpp_lexer.c` 44 词表；
  - 运算符：`LEX_PUNCT_C[]`（22 项，C 顺序）与 `LEX_PUNCT_CPP[]`（23 项，逐项保留原 `PUNCTS` 顺序——`<<` 先于 `<<=` 的冻结快照口径不变，`::` 仅 C++）；`lex_match_punct(p, avail, dialect)`；`avail < 0`（`LEX_PUNCT_UNBOUNDED`）走 NUL 终止串的 `strncmp`，避免逐 token `strlen(p)`；
  - 转义：`LexEscape lex_parse_escape(const char *p)` 统一简单转义、八进制 ≤3 位、`\x` 全部十六进制位；返回 `val_mod`（C 口径 mod 256）、`val_raw`（C++ 口径，>256 饱和到 256）、`consumed`、`kind`（OK/UNKNOWN/NO_HEX）、`escaped`；未知转义/无十六进制位的策略由适配层决定。
- `cc/cc.c`（22,543 行，sha16 `c14d483086ab8f4f`）：`#include "lex_kernel.h"`；`isid0/isidc` 走 `lex_id_start/cont(...,LEX_DIALECT_C)`；`is_kw` 走 `lex_is_keyword(...,LEX_DIALECT_C)`；`lex_escape` 变薄适配（保留原指针约定与 `\x` 无位取 `'x'`、未知取字符本身语义）；数字起始/位值走共享字符类；`ops[]` 表删除改 `lex_match_punct(p,LEX_PUNCT_UNBOUNDED,LEX_DIALECT_C)`。净少约 55 行。
- `cpp/c/cpp_lexer.c`（173 行，sha16 `e80203d17808d91e`）：`#include "lex_kernel.h"`；删除 `KEYWORDS[]`/`PUNCTS[]`/`lex_isxdigit` 与字符字面量内联转义链；`is_id_start/cont`、`is_kw`、字符转义走共享内核；字符值十进制格式化复用既有 `msg[96]`（删除被旧词法注释遮蔽的 `vb[16]`，`fixed_char_buf` 保持 **182**）。净少约 45 行。
- 不变项：两前端 Token/Tok 载体（C 45-tryte Token 段/4096 段锁、C++ raw-lex 与 144 例冻结 TSV）、列/行/诊断文案、数字/注释/字符串策略、C++ `NUM` 贪婪形态、C 宽前缀拒绝保持原样；无 HIR/Arena/Token 布局改动。

## 二、步数回归定位与修正（自举门禁）

- 初版共享内核在 C `lex_more` 中调用 `lex_match_punct(p,(int)strlen(p),LEX_DIALECT_C)`：每个运算符 token 对整个剩余源串做一次 `strlen`，O(n²)；自举堆探针在 75e9 步帽耗尽（295s/303s，`halted=0`），`selfhost_heap` FAIL。
- 二分关键字表（82 项、含 `/2` 的二分）未解决该问题（仍 >75e9）；改用中等语料 `cc/type.c` 对比 B3/B4 guest stage1 步数：B3 **490,853,757** 步 / B4 **1,524,560,291** 步（3.1×）。
- 逐项隔离：旧关键字线性表仍 1.53e9（排除关键字）；恢复运算符无界路径（`avail < 0` 直接 `strncmp`，C 传 `LEX_PUNCT_UNBOUNDED`）后 `type.c` **501,467,976** 步（B3 的 +2.1%）；回归根因是逐 token `strlen(p)`，不是关键字查找。最终保留紧凑线性共享关键字表（333 行头），不保留展开树/二分版本。
- 最终 host 编译 `cc.guest`（type.c）步数 ~0.50e9（B3 0.49e9）；自举堆复测结果见 §三。

## 三、锁与回归

- 新锁 `tests/w52_lex_kernel.py`（fast）：S 结构锚（共享头/双侧适配/旧表撤除/关键字表 82 项已排序/线性共享表/无界运算符路径）+ B 内核驱动（17 项断言：关键字方言、高位标识符、C `<<=` 最长前缀、C++ `<<` 冻结顺序、`::` 方言、转义 7 类）；**2/0**；`--red` **7/0**（删 cc.c 关键字调用 / 删 cpp_lexer.c 转义调用 / 缺共享运算符表 / 八进制基 8→10 行为红 / 改坏关键字查表条件）。
- `tests/lex_escape.py`：四列锁 **336/0**（字符串 240/0 + 自举 96/0）；`--red` **11/0**（变异锚迁到共享头；`_hir_probe.red_with_mutations` 支持可选 `target` 文件；自举列变异锚同步）。
- 定向：`w52_cpp_loc` 7/0；`cpp_cport_lexer` 144/0（冻结快照不变）；`w52_sourcemap` 7/0；`w52_srcloc` 8/0；`cc_host_matrix` 15/0；`cc_pp` 89/0；`cc_multi_error` 38/0；`cc_complex_nested` 24/0；`hir_char_cast` 106/0；`hir_ptrarith` 273/0；`w51_token_stream` 8/0；`cc_bin_binding` 16/0；`selfhost_build` PASS；`unsafe_block_lock` 31/0（**350/353**：unbounded 30 / fixed 182 / raw_cast 138）。
- `hir_general_c` golden：116 条仅 `S:cc/cc.c` 与 `S:cpp/c/cpp_lexer.c` 源/产物哈希变；记录模式 237/0、正常校验 237/0。
- `diffid`：**成立** — 基线 `72c1bc1` 未前移；53 输入 / 接受 52 / 对象 52 同 0 异 / 链接 4/4 / ASan 0；自编译 1,282,639 B sha256 `4a029a8ce3207bd0…`。
- `selfhost_heap`：**17/0**，峰值 **14,236,326 / 50,266,112 = 28.322%**（parsed=14,218,812；较 B3-1 +129,690 / +0.258 点；距 33% 硬停 4.678 点；VM 插桩自编译 532s；`fixed_char_buf` 无新增）。
- `selfhost_std_lock`：**218/0 PASS**（新头纳入 `CORE_SOURCES` 自动 lint；账本 B4 条目校验通过）。
- `cpp/c/SELFHOST-GAP-MATRIX.md` 随门禁 `selfhost_compile.py` 重生成：`cpp_lexer.c`/`cc.c` 首个未解析符号分别由 `getenv`/`malloc` 变为 `strcmp`（in `lex_is_keyword`）。
- fast 提交钩子：**通过 — 284 套 481.1s**（PASS 284 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0；代码提交 `59e912f`，非 `--no-verify`；日志 `tmp/w52_probe/b4_commit.log`）；full 307 套留里程碑/pre-push。

## 四、边界

- 共享的是规则表与无状态解码器；不改变 C++ raw-lex 契约，不把预处理塞进 C++；数字后缀/浮点扫描/诊断/列号仍由两侧适配层承担。
- 无新 `char[]` 固定缓冲；新头经 `selfhost_std_lock` 词法/语法/位运算/断言锁检查（无移位/位运算/浮点）。
- 不宣称 W5.2 完成；B5 统一诊断已落地（见 `w52-diag-kernel-slice6.md`）；不推送。
- **W5.3 迁移项**：`LEX_PUNCT_CPP[]` 保原表顺序 `<<`/`>>` 先于 `<<=`/`>>=`（`<<=` → `<<`+`=`、`>>=` → `>>`+`=`；`cpp_lexer.c` 顶部旧注释与实现不一致）；已登记执行计划「W5.3 待迁移项」，修正最长前缀须单独裁决并迁移 144 例冻结快照，禁止静默重冻。
