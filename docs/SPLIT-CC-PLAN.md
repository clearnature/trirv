# SPLIT-CC + RENAME：`cc.c` 拆分与去冗余前缀（Wave 6 独立批）

2026-12-14 用户裁决。**Wave 4 不拆**；本页只把时机、路径、代价与硬约束定下来，
等 M4 W1b 换底与 M3-07 语句 IR 稳定后再开工。

## 一、现状（实测）

| 文件 | 行数 | 职责 |
|---|---|---|
| `cc/cc.c` | 16,490（M3-05 后） | lexer + parser + sema + 类型检查 + eval + codegen + record + 汇编发射 + CLI/main |
| `cc/type.c` | 独立 | 共享 Type ADT |
| `cc/arena.c` | 独立 | Arena |
| `cc/declit.c` | 独立 | 浮点字面量内核（B4.5-0′，一份源码两处包含） |
| `cc/trirv_hir.c` | 新建（M3-06） | Lowered-IR |

不是完全的单文件，但 `cc.c` 吞掉了从词法到主函数的全链路。

## 二、为什么是单文件（三个必然因素）

1. **自举链约束**：单文件 → 单 target，stage2 不需要理解模块编译顺序；多文件自举要把
   构建逻辑搬进 guest，复杂度翻倍。
2. **unity include 的便利**：所有 `static` 跨阶段可见，无需头文件与前向声明；编译是一次
   GCC 调用。SQLite 也是 200K 行单文件（由多个源拼接）。
3. **M3 拆解的遗留**：M3-2 把 `eval_r` 从 865 行拆到 42 行是**函数内**拆解；文件级从未拆，
   而 HIR 校验、浮点内核、B4 系列修复都往同一文件里加。

结论：单文件是自举链 + unity 的**必然产物**，是已知技术债，不是设计缺陷。

## 三、真痛点与假痛点

真痛点：多 worktree 并行时同文件冲突概率高；IDE/文本导航一次跳几千行；模块边界只靠
锁（Style-as-Lock）约束、没有物理边界；reviewer 要理解 16K 行才能判断改动是否越界；
回滚粒度粗（改 lexer 被迫带上同文件的无关改动）。

假痛点：编译慢（2–3 秒）、内存大（46.7% 是 guest 堆，与源文件大小无关）、不能跳转
（LSP 可用，只是慢）、「单文件无法模块化」（命名规范 + 锁已在做）。

## 三½、重命名：目录即命名空间（2026-12-14 追加裁决）

`cc/` 目录已经表达项目命名空间，文件名再加 `trirv_` 是冗余；现存三种前缀风格
（`trirv_` / `triv_` / 无前缀 + `_tri`）本身是命名失控的证据。**重命名与拆分同步做**，
不单独做——自举脚本、标准锁行锚、账本行号引用、文档锚点、三列探针都硬编码了文件名，
单独改名的成本比拆分还高；拆一个文件顺手改一个名字是自然产物。

目标命名（与 [`CODING-STYLE.md`](CODING-STYLE.md)「文件命名规范」一致）：

```text
cc/
  cc.c      ← 原 cc.c（unity include 入口，< 100 行）
  cc.h      ← 主头文件
  lex.c     parse.c   sem.c    eval.c
  emit.c    rec.c     asm.c    main.c
  type.c    ← 原 type.c
  type.h
  arena.c   ← 原 arena.c
  hir.c     ← 原 trirv_hir.c（M3-06 落地后）
  declit.c  ← 原 triv_declit.c
libc-musl/musl_tri/
  strtod.c  ← 原 strtod_tri.c（目录已表达 musl_tri）
```

**改名已执行（2026-12-14，`494443b`）**：`cc/trirv_cc.c → cc/cc.c`、`trirv_type.[ch] → type.[ch]`、
`trirv_arena.[ch] → arena.[ch]`、`trirv_hir.h → hir.h`、`trirv_declit.c → declit.c`，全仓 169 个文件
的引用同步，门禁全绿（std_lock 210/0、diffid 48/48 + 4/4、Golden 130、tri-tcc 130、L3 固定点、
gate_fast 327s）。Wave 6 只剩**拆分**：把 `cc.c` 的内容按 lex/parse/sem/eval/emit/rec/asm/main
逐步移出；`libc-musl/musl_tri/` 的 `*_tri` 一族单独一批。

## 四、拆分路径：unity include 分区（不做真正多文件编译）

```text
cc/
  cc.c      ← 只做 #include，< 100 行
  trirv_lex.c     ← 词法
  trirv_parse.c   ← 语法
  trirv_sem.c     ← 语义 / 类型检查
  trirv_eval.c    ← AST → IR 降级
  trirv_emit.c    ← IR → RecBlock 发射
  trirv_rec.c     ← 记录编解码
  trirv_asm.c     ← 汇编发射 / TRVO 导出
  trirv_main.c    ← 主函数 / CLI
```

`cc.c` 变成 `#include "trirv_lex.c"` … 的聚合入口。编译命令、自举链、stage1/stage2
流程**一律不变**。

收益：diff 冲突大降、导航按文件、模块边界物理化、回滚粒度细化、reviewer 只看一个文件。
代价：拆分本身是大重构（逐文件拆、逐文件验证）；`static` 跨文件不可见 → 建最小共享头
（`trirv_lex.h` 等），只暴露跨模块必需接口；前向声明增多；unity 聚合入口必须保持。

## 五、时机

```text
Wave 4：M4-04（W1b 换底）+ M3-06（F2-a 表达式 IR）
Wave 5：M4-05（W2 类型映射）+ M3-07（F2-b 语句 IR）
Wave 6（独立批）：SPLIT（改名已完成，剩拆分；每步独立提交，红即回滚该步）
  Step 2  lex 部分 → lex.c        Step 3  parse → parse.c
  Step 4  sem → sem.c            Step 5  eval → eval.c
  Step 6  emit → emit.c          Step 7  rec → rec.c
  Step 8  asm → asm.c            Step 9  main → main.c
  Step 15 cc.c 只剩 #include，< 100 行
  Step 16 全量门禁 + 账本 + 推送
  已完成（2026-12-14，`494443b`）：Step 1（入口改名 cc.c）与 Step 10–13
  （type / arena / hir / declit 改名），全仓引用同步、门禁全绿。
  另批：libc-musl/musl_tri 的 *_tri → 功能名（与 strtod_tri → strtod 同批）。
  每步验收：diffid 逐字节恒等 + L3 + 标准锁（行锚同步改）
```

不在 Wave 4 拆的理由：Wave 4 已在改架构（换底 + 新 IR 模块），纯重构混进去回滚成本翻倍；
且必须先让 `trirv_hir.c` 稳定，否则会拆两遍。

## 六、硬约束

| 约束 | 内容 |
|---|---|
| diffid 逐字节恒等 | 每拆一个文件，产物与拆前逐字节相同（48/48 + 4/4） |
| L3 固定点 | 每拆一个文件跑一次 |
| 标准锁不放松 | 现行 210/0 是基线（含函数行数棘轮与逐行锚点） |
| C 风格不放松 | 新 `.c` 必须过 `tools/c_style_format.py --check` 与 clang-format 格式门 |
| 不引入新架构 | 纯重组：不改逻辑、不加功能、不改记录/汇编格式 |
| 头文件最小化 | 只暴露跨模块必需接口，其余保持 `static` |

## 七、备选（风险太大时）

1. **只拆最痛的三个**：`trirv_lex.c`、`trirv_parse.c`、`trirv_emit.c`，解决约 80% 痛点。
2. **逻辑分区注释**：在单文件里加 `/* ===== LEXER ===== */` 分节，用格式门检查分节存在；
   零风险过渡方案。

## 八、一句话

16,490 行是真实维护压力但属已知技术债；路径是 unity include 分区 + 去 `trirv_` 冗余前缀，
编译与自举链不变；时机是 Wave 6 独立批（M4-05 / M3-07 之后），改名与拆分同步、每步独立提交；
每步 diffid 逐字节恒等 + L3 + 标准锁 + 风格门；风险太大就只拆 lex/parse/emit 或先加逻辑分节注释。
