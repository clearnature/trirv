# W5.2 统一词法 / 预处理 / 诊断层只读盘点（B0，2026-12-24）

状态：**只读盘点，未改代码**；为 W5.2-2a/2b 与 W5.2-3/4/5 切片提供差异表。
基线：`cc/cc.c` 22,481 行（`aef28b0db1a007ce`）；`cpp/c` **47 个 .c + 9 个头 = 56 文件 / 15,077 行**（其中 .c 14,328 行；与旧审计口径 47 文件 / 14,689 行的差异来自统计是否含头与后续改动，以本表当日 `wc -l` 为准）。

## 1. 两套前端现状

| 维度 | C 前端 `cc/cc.c` | C++ 前端 `cpp/c` |
|---|---|---|
| 词法位置 | 内嵌 `lex()`/`lex_more()`（按需流式，`LEX.P`） | 独立 `cpp_lexer.c` → `Tok` 数组 |
| Token 形态 | `Token{TokKind kind; tri_wide numw; char *s; int slen; int line;}`，guest **45 tryte / 5 槽**；列号紧凑复用（`TK_STR.numw` / 其余 `slen`），`tok_srcloc()` 读取 | `Tok{const char *kind; char *val; int line;}`（parser 再 typedef 为 `PTok`）；值 owned；kind 为字符串 `"ID"/"NUM"/"STR"/"PUNCT"/"KW"/"CHAR"/"EOF"` |
| 源位置 | `line`（`#line` 逻辑行）+ 预览列；`TRV_CTX=1` 的 `tok_context` 输出 `L%d:%d`；无每 token 文件/偏移/宏展开栈 | 仅 `line`（输入文件物理行）；无列/偏移/文件；`cpp_ast` 节点只存 `line`；`ClassInfo.def_line` 只存行 |
| 预处理器 | 内嵌完整 PP（宏对象/函数/变参/`#`/`##`、`#include`、`#if/#ifdef`、`#line`、`#pragma weak`、`__LINE__`/`__FILE__`；`PP_FILE/PP_LINE/PP_DIR`；输出 `# N` 行标记） | **无预处理器**：`cpp_lex` 无 `#` 分支（`#` 非法字符）；`tricpp` 直接读源→`cpp_lex`；无 include/macro/`#line`（源须是预展开/无指令的 C++ 子集） |
| 关键字 | 59 个（C11/C23 + GNU 拼写，含 `_Complex` 拒绝关键字、`_BitInt`、`typeof`、`va_list` 等） | 44 个（C++ 子集：class/template/namespace/operator/new/delete/…） |
| 运算符 | 多字符表 23 项 + 单字符回退，含 `...`/`->`/`<<=` 等；无 `::` | PUNCTS 23 项（含 `::`、`->`、复合赋值/移位）；单字符回退含 `~` 等 |
| 数/字符/字符串 | 完整整数（0x/0b/八进制、C23 `'` 分隔、U/L 后缀、45-trit 溢出检查）、浮点字面量（十进制→TF45 raw、hex float 守卫拒绝）、字符/字符串解码（`lex_escape`）、宽前缀拒绝、UCN 拒绝 | `NUM` 贪婪吞 `is_id_cont || '.'`（`0x1F`/`1.5` 都成一个 NUM，浮点在 parser 拒绝）；字符字面量算值并检查 0..242；字符串保留引号原文；`bytes>=0x80` 作标识符字符 |
| 转义 | `lex_escape`：`a b f n r t v ? "`、`\x` 全部十六进制位、八进制 ≤3 位、未知转义取自身；字符串/字符共用 | 字符字面量：同集合 + 八进制/`\x`，未知转义/多字符/超 242 报错；字符串仅跳过反斜杠下一字符，保留原文（后续降级由 C 侧解码——双路径需保持 golden） |
| 诊断入口 | `cx_errorf`（`CX.err_cap=20` 计数上限 + `err_bad` 每行首错抑制/错误恢复）；`float_guard` / `fparse_diag` / `expect` / `parse_primary` 各自打印；preprocessor `PP_FILE:PP_LINE` | `lex_error(line,msg)` → `[LexError] L%d: %s` 后 `exit(2)`；`parse_err(line,msg)`/`P_expect` → `[ParseError] L%d: %s` 后 `exit(2)`；`sema_error(code,msg)` → `[SemaError] %s: %s` 后 `exit(2)`（**无行号**） |
| 错误恢复 | 多错误恢复（`cc_multi_error` 38 项）；`TRV_CTX` 仅错误上下文调试 | 遇首个 lex/parse/sema 错即硬退出；无错误计数/级联/恢复 |
| 位置传递 | Token 行列供 parser 诊断/节点；`Node.numw`/`slen` 借存行号多处；`#line` 改 `LEXLINE`；行列基于预处理后文本 | AST/Sema 节点 `line` 从 `Tok.line` 复制；诊断只回显行（sema 连行也不回显） |
| 既有锁 | `w52_srcloc`（6/0，`--red` 9/0）；`cc_multi_error` 38/0；`cc_pp` 89/0；`lex_escape` 336/0；`w51_token_stream` 8/0（Token 45 tryte / 4096 段） | `cpp_cport_lexer`（144 例冻结 TSV SHA：`KIND\x1fVAL\x1fLINE`）；`cpp_cport_reject`（首行前缀/异常类/`SemaError` 码）；`cpp_cport_cli`（`[LexError]`/`[ParseError`）；`cpp_cport_diagcodes`（E0/N8/K1/K2/K3/R1） |

## 2. 对 W5.2 的硬约束与缺口

1. **Token 45 tryte / 4096 段锁不能破**（`w51_token_stream`）：不能给 `cc` 的 `Token` 直接加 `SourceLoc` 字段；列继续走紧凑槽或旁路表；`TokSnap` 快照语义需保持。
2. **C++ 冻结快照**：`cpp_cport_lexer` 对 144 例比对 `KIND\x1fVAL\x1fLINE` 的 SHA-256；直接改 `Tok` 结构或 dump 列会改变快照/需显式版本化迁移，不能静默重冻。
3. **默认诊断文本是事实契约**：C 的 `L%d:`/`file:line:`/error 文案与 C++ 的 `[LexError]/[ParseError]/[SemaError]` 被多套测试/脚本匹配；W5.2-2a 要把行列入口统一，默认输出是否追加列必须用开关隔离并逐套核对。
4. **位置缺口**：C 列 = 预处理后物理字节列（宏展开/include 后）；没有宏调用原位置或文件栈；C++ 无预处理、无列、无文件、sema 无行；`#line` 只改逻辑行号。W5.2-3 需要独立源映射/位置表示，且不能改 token 段内存布局。
5. **C++ 预处理空白**：C++ 前端目前根本不接预处理器；统一 `lex/pp` 不等于把 C pp 简单接上（宏/`#` 语料、冻结快照、错误文案都会变化），W5.2-3/4 前需明确 C++ 输入是否允许预处理指令并立红锁/迁移口径。
6. **诊断模型差异**：C 可恢复/有错误上限/多类别；C++ 硬退且无恢复、sema 无行号。W5.2-5 统一层须先定义「严重级/诊断码/位置/终止策略」，保持 C/C++ 现有 golden 与退出码。
7. **边界**：不改 `cc/hir.h`/`cc/hir.c`/HIR 私有编码/ABI；`TypeKind` 33 值末尾追加；不引入新 include/符号破坏自举 guest（`cpp/c` 经 guest 编译）；调用方新建临时文件留 `_bootstrap` scratch；不改 `.gitignore`、不 `git add -A`。

## 3. 建议片序与验收入口

- **W5.2-2a**：`cc/cc.c` 诊断点 `cur()->line` → `tok_srcloc()`，`cx_errorf`/`float_guard`/`fparse_diag` 统一 `SourceLoc` 参数；默认文本开关隔离；≤50 行；测 `w52_srcloc` / `cc_multi_error` / `cc_pp` / `diffid` / `selfhost_heap` / `BASE-A2`。
- **W5.2-2b**：`cpp/c` 的 `Tok`/`PTok` 补列或旁路位置表；`lex_error`/`parse_err` 行列接口；先立双语诊断锁与 `--red`；保留冻结快照或显式迁移。
- **W5.2-3**：预处理源位置（宏展开原位置/include 栈/`#line`/`__LINE__`/`__FILE__`）；先只读/映射探针，再小片改 `cc` pp；确认 C++ 输入边界。
- **W5.2-4**：共享词法内核（关键字/运算符/数字/转义/非法字符）；适配 `cpp_lexer` 而非重写其消费者；守 45-tryte Token 与 4096 段。
- **W5.2-5**：统一诊断层（级别/码/上限/级联/上下文），C/C++ 共用输出核心，默认输出对照。
- **W5.2-6**：parity 后去重、双语全量、dual 锁、`diffid`、L3、`std_lock`、全量门禁、收口。

每片必测：`diffid` 0 + `selfhost_heap` 实测 + `BASE-A2` ≤353；每 2–3 片隔离全量；堆撞 33% 停。
