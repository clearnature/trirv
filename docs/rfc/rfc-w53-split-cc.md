# W5.3 RFC：SPLIT-CC 六模块拆分首片（草案，docs-only）

状态：**已批准（2026-12-25 用户「批准继续」）；SPLIT-1a 依赖盘点、ctx 前置片（`bec9aff`）、
SPLIT-1b lex/pp 迁移（`cc/lex/lex_pp.c`，`868a26f`；扫描器 v2/BASE-A2 重锚见 Commit 1 `4b13371`，
加固 `88e586f`）、SPLIT-2a `be_trirv` 只读盘点（`docs/arch/split-cc-be-trirv-boundary.md`）与
SPLIT-2b 方案 A 迁移（`cc/cg/trirv_isa.h` + `be_asm.c` + `be_obj.c` + `be_obj_write.c`，
见 `docs/arch/split-cc-be-trirv-result.md`，已推送 `fc98343`）、SPLIT-2c 只读设计
（`docs/arch/split-cc-be-codegen-design.md`）已完成；SPLIT-2c 2c-0 共享声明头、2c-1 `be_cg_state`、2c-2 `be_cg_record_emit`、2c-3 `be_cg_eval`、2c-4 `be_cg_hir` 已全部落地并最终收口（C2 26/0、hermetic PASS、全量 308/0 537.6s），已推送 `origin/cpp-frontend`；SPLIT-3 `hir` 装载器与 `opt` 空 pass/peephole 边界已实现并收口（全量 308/0 531.3s、C2 26/0、diffid rc0、L3 固定点 PASS）；SPLIT-4 `fe_c` 段迁至 `cc/fe_c/fe_c.c` 与 `fe_cpp` 历史注释边界整理已实现并收口（全量 308/0 530.0s、diffid rc0、L3 固定点 PASS）、SPLIT-5 `hir_gen`/`tvo_defer`/`float`/`driver` 四子片全部实现并收口（`cc/cc.c` 235 行、全量 308/0、C2 26/0、diffid rc0、L3 固定点 PASS；SPLIT-CC 关闭）** ｜ 提交：2026-12-26 ｜
来源线：M5 / W5.3（`cc` 自举编译器） ｜
相关：[架构蓝图 §2/§5](../arch/architecture-blueprint-2026-12-24.md)、
[`w53-t14-trirv-cxx-splitcc.md`](../arch/w53-t14-trirv-cxx-splitcc.md) §二、
[`w53-t5-cold-cache-result.md`](../arch/w53-t5-cold-cache-result.md)、
[`M3-M4-PARALLEL.md`](../M3-M4-PARALLEL.md)

## 一、依据与现状（2026-12-25 实测）

架构蓝图 §2/§5 要求 `lex/pp → fe_c/fe_cpp → hir → opt → be_trirv → driver` 六模块，
`cc/main.c <100 行`；每模块 `diffid` 0 + L3 固定点 + dual 锁 + `std_lock` + `BASE-A2` + 堆不升 + 里程碑全量。
T1.4 后 C++ 前端已是单轨 HIR；T5 冷缓存并发全量在 `81d7c11` 实测 **308/0，1017.2s**。
现状是**规划与盘点**，尚未改任何源码：

| 对象 | 实测（当前树） | 备注 |
|---|---:|---|
| `cc/cc.c` | **22,550 行** | 仍是单 TU 主体；`cc/cc.c:27-29` unity include `arena.c/type.c/hir.c`，`:529` `wide.h`，`:20786` `declit.c`，`:22050` `main()` |
| `cc/` 已拆出文件 | `arena.c` 326、`type.c` 1,416、`hir.c` 651、`declit.c` 689、`lex_kernel.h` 358、`diag_kernel.h` 68 行等 | `cc/arena.c`、`type.c`、`hir.c`、`declit.c` 物理独立但仍被 `cc/cc.c` include |
| `cpp/c/` | **45 个文件 / 12,787 行** | `cpp_ir_emit.c` 560、`cpp_ir_stmt.c` 1,926、`cpp_ir_expr.c` 1,287、`cpp_ir_gate.c` 1,018、`cpp_frontend_core.c` 921 行 |
| `tools/trirv_driver.c` | **186 行** | 宿主统一驱动：语言分派/后缀/`--lang`/`--hir`/argv[0] 兼容名（`tricpp*` + `trirv-cxx*`）；不改前端语义 |
| 宿主 unified | `_build_cache.build_unified_driver()` | `cc/cc.c` 以 `-Dmain=trirv_cc_main` 编译，`cpp/c/*.c` 全量分别编译（`tricpp.c` 例外 `-Dmain=trirv_cpp_main`），`tools/trirv_driver.c` `-DTRV_UNIFIED_INPROCESS` 链接 |
| guest 自举 | `cc/cc.c` / `cpp/c/*.c` 各自镜像 | guest `trirv_cc` 与 `tricpp.trv` 仍双镜像；`cc/cc.c` 是自举单 TU 入口 |
| 标准锁发现 | `tests/selfhost_std_lock.py:140-188` | 已预留 `cc/{ctx,lex,type,sema,hir,cg}/` 子目录自动发现；新模块放这些目录**免改** `CORE_SOURCES`，但须各自可独立编译通过 A/B/C lint；顶层新文件须入 `CORE_SOURCES` |

当前约束（本 RFC 不改变）：`cc/hir.h`、`cc/hir.c`、HIR 私有编码与节点集不动（需要动时另立 RFC）；
`BASE-A2 ≤353`、`fixed_char_buf ≤182`、`unsafe_block_lock` 不新增；堆 33% 硬停；
自举固定点/L3 必须保持；每片独立提交；任何改 `cc/cc.c` 的切片必须先过本 RFC 的审批门槛。

## 二、为什么不能直接切

1. **单 TU 自举是硬约束**：`_bc.CCSRC` 与 guest 自举都以 `cc/cc.c` 为入口，`arena.c/type.c/hir.c/declit.c` 靠
   `#include` 进入同一 TU；改造若直接拆成多个独立对象，会先破坏 `selfhost_build` / `selfhost_l3` 的单源路径。
2. **共享静态状态**：`cc/cc.c` 内 `LEX/PP/SYM/CG/ASM/LINK` 等状态与跨段辅助函数仍是文件级可见；把某段搬出前必须
   给出「状态头 + 单一访问接口」，否则 `selfhost_std_lock` 的逐文件独立编译会先红。
3. **黄金输出面大**：改 `cc/cc.c` 会改变 `hir_general_c_sha.json` 中 `S:cc/cc.c` 等条目与 `selfhost_master` 缓存键；
   每片需按规则重冻并列明改动条目，不能静默重冻。

## 三、建议切片（待批）

按蓝图顺序；每片**只搬代码，不改语义、不改 HIR 节点/私有编码**。首片必须先做 1 个只读边界盘点，避免在 22.5K 行里盲切：

| 片 | 内容 | 交付/验收 |
|---|---|---|
| **SPLIT-0（本 RFC）** | 冻结模块目标、约束、验收门；不改代码 | **已批准**（2026-12-25）；本页 |
| **SPLIT-1a（只读）** | 盘点 `cc/cc.c` 的 lex/pp 段依赖闭包：状态变量、跨段函数、黄金/测试锚点；产出边界表（≤150 行） | **已完成**：[`split-cc-lex-pp-boundary.md`](../arch/split-cc-lex-pp-boundary.md)（1,559 行/78 函数头；跨段 4 符号组） |
| **SPLIT-1b（lex/pp）** | 按盘点表把 lexer/pp 段迁入 `cc/lex/`（unity include 保持 guest 单 TU；状态经最小头暴露、每文件可独立 lint） | **已实现并定向验收**（[`split-cc-lex-pp-result.md`](../arch/split-cc-lex-pp-result.md)：cc.c 20,955 行 / lex_pp.c 1,589 行；diffid rc0、L3 PASS、std_lock 226/0、unsafe 408、heap 28.4097%、golden 仅 cc.c src 变；C2/全量留里程碑） |
| **SPLIT-1-pre（ctx）** | 抽 `CompileCtx`/`CX`/`cx_errorf`/`err_gate` 到 `cc/ctx.{c,h}`（lex/pp 独立 lint 的前置） | **已实现并定向验收**：[`split-cc-ctx-slice.md`](../arch/split-cc-ctx-slice.md)（diffid 0、L3 PASS、std_lock 222/0、unsafe 31/0、heap 14,258,079=28.3652%、golden 106 条；C2 未跑） |
| **SPLIT-2a（只读）** | 盘点 `be_trirv` 边界：行号/函数职责、跨段符号、锚点门禁、源码形状悬崖与推荐切法 | **已完成**：[`split-cc-be-trirv-boundary.md`](../arch/split-cc-be-trirv-boundary.md)（候选带 `6418–20274` 13,857 行/484 函数 + ISA 前缀 448 行/28 函数；建议拆 2 子片；无代码改动） |
| **SPLIT-2b（be_triv）** | 按物理连续区间原位迁 ISA/编码前缀、标签/asm_line、prog/sym/编码/弛豫、assemble_all/write_trv2 到 `cc/cg/`（TVO 不迁，未迁段留 cc/cc.c；unity 单 TU/static 不变） | **已实现并定向验收**（[`split-cc-be-trirv-result.md`](../arch/split-cc-be-trirv-result.md)：4 文件 1,653 源行/57 函数；cc.c 19,313 行；golden out a77de… 不变；diffid 0；L3 PASS；heap 28.3794%；unsafe 408/408；std_lock 234/0；C2/全量留里程碑） |
| **SPLIT-2c（只读设计完成，代码待批）** | 2c 迁 `be_codegen`：当前树重核对 `5972–15620`（9,649 行/324 函数，旧号 `6418–16068` 已随 2b 偏移 −446），拆 2c-1 state / 2c-2 record_emit / 2c-3 eval / 2c-4 HIR；前置共享头 `be_shared.h` 替代并删除视图头 | **2c-0..2c-4 已全部落地**：[`split-cc-be-codegen-design.md`](../arch/split-cc-be-codegen-design.md)（be_shared/be_cg_types/be_link_types/be_standalone，view 已删；2c-1 `be_cg_state.c` 6 函数、2c-2 `be_cg_record_emit.c` 148 函数、2c-3 `be_cg_eval.c` 83 函数、2c-4 `be_cg_hir.c` 87 函数迁出，out 保持 a77de…）；SPLIT-2c 已最终收口并推送（C2 26/0、hermetic PASS、full 308/0 537.6s）；不改 HIR 节点/私有编码/ABI |
| **SPLIT-3** | `hir` / `opt` 接口边界（`--hir` 装载与空 pass 链；不改 HIR 格式/校验语义） | **已实现并收口**：[`split-cc-hir-opt-design.md`](../arch/split-cc-hir-opt-design.md)（`hir_loader.c` 34 函数/899 行、`hir_loader.h` 记录类型、`opt_pass.c` 2 函数、`peephole.c` 2 函数；unity token diff=0；golden out a77de… 不变；diffid rc0；L3 固定点 PASS；heap 28.5253%；std_lock 252/0；全量 308/0 531.3s；C2 26/0；`hir_dual 765/0`、`cpp_ir_dual 1061/0`） |
| **SPLIT-4** | `fe_c` 段；`fe_cpp` 已在 `cpp/c`（本片只做 `cpp_ir_*` 与 `cpp_lower.h` 历史命名/残余注释的边界整理，不引入 C 文本路径） | **已实现并收口**：[`split-cc-fe-c-design.md`](../arch/split-cc-fe-c-design.md)（`cc/fe_c/fe_c.c` 5,560 行/5,529 源行；`cc/cc.c` 2,791 行 `115fb89b85edfb06`；unity token diff=0；`cpp_lower.h`/`cpp_ir_*` 仅历史注释整理；golden out a77de… 不变；diffid rc0；L3 固定点 PASS；heap 28.5260%；std_lock 254/0；unsafe 408/408；全量 308/0 530.0s；C2 26/0（比 1.006990744）） |
| **SPLIT-5** | `driver` / `cc/main.c <100 行`；宿主/guest 路由薄化，不改入口契约/退出码 | **已实现并收口（2026-12-26）**：[`split-cc-driver-design.md`](../arch/split-cc-driver-design.md)（`cc/hir/hir_gen.c` 419 行/12 函数、`cc/cg/be_tvo.c` 645 行/21 函数、`cc/cg/be_float.c` 763 行/45 函数、`cc/driver/be_runtime.c` 241 行/10 函数、`cc/driver/cc_driver.c` 499 行/1 函数、`cc/main.c` 5 行；`cc/cc.c` 2,791→235 行 `e8379b12cd3f0030`；golden 219/0、out a77de… 不变、新增 S:cc/main.c；diffid rc0、L3 固定点 PASS、heap 14,338,953=28.5261%、std_lock 266/0、unsafe 408/408、全量 308/0（992.1s）、C2 26/0（比 1.006989230）） |

每片实现前另附「改动文件 + 预计净行 + 红锁；实现后逐项读数」；不满足即停，不把多片混在一笔。

## 四、验收门（每片固定）

- `diffid`：目标文件与最终链接均 0 差异、ASan/UBSan 0（输入面按当前口径 42 份，含 `cpp/c` 与 `cc/cc.c`）。
- 自举：`selfhost_build` / L3 固定点；`selfhost_std_lock` 全绿；`unsafe_block_lock` 不超基线。
- 堆/性能：`selfhost_heap` <33%（写实测）；改 `cc/cc.c` 时 C2 ≤70e9 且开销比 ≤1.25×；`DIAG_ASM rounds` 不得无法解释增多。
- 契约：不改 `cc/hir.h`/`cc/hir.c`/HIR 私有编码（若要动，先另立 RFC）；保留 `-fno-exceptions` 单轨 HIR；
  `TRV_CPP_IR=0`/`--text` 继续明确拒绝；`trirv-cxx`/`tricpp` argv[0] 路由不变。
- 门禁口径按仓库 `docs/hard-gates.md`：中间片按定向/必要锁，里程碑全量由用户/推送门禁统一跑。

## 五、未决与不做

- **未决**：SPLIT-1a 只读盘点后再定哪些段可在不新增头文件依赖的前提下先搬；若单 TU include 与逐文件 lint
  冲突不可调和，先出补充设计，不硬改构建列。
- **不做**：本 RFC 不动 `cc/cc.c` / `cpp/c` / `tests/`；不重开 legacy C 文本路径；不新增 HIR 节点；
  不混入 `cpp_frontend_core.c` 入 `CORE_SOURCES` 的评估（该评估在 `fe_cpp` 模块边界定稿后单独做）；
  不做 M4-1b `cc_host` / Tier 0–2 / M6。

## 六、裁决记录

| 日期 | 裁决 | 理由 | 落地提交 |
|---|---|---|---|
| 2026-12-25 | 草案提交，待用户批准 | 需触碰 `cc/cc.c` 的 SPLIT-CC 实现前先冻结边界与验收门 | 本页（docs-only） |
| 2026-12-25 | 用户批准继续；SPLIT-1a 盘点与 ctx 前置片落地 | 盘点发现 lex/pp 依赖 `CX`/`cx_errorf`，先抽 ctx 作为独立 lint 地基 | `split-cc-lex-pp-boundary.md`、`split-cc-ctx-slice.md` |
| 2026-12-25 | SPLIT-2a 只读盘点完成；推荐 `be_trirv` 拆 2 子片（先 asm/obj 后 codegen），暂不动 `cc/cc.c` | 后端带 14.3k 行含 HIR/TF45/驱动混合块、52–89 跨段符号与状态耦合；单文件风险过高 | 本页、`split-cc-be-trirv-boundary.md`（docs-only） |
| 2026-12-26 | SPLIT-2c 最终收口并推送 | C2 26/0、hermetic PASS、full 308/0（537.6s）；补齐 SPLIT-1b/2c 暴露的构建/测试路径漂移（`beab850`、`d4b9b5b`） | `1fca332` 等 2c-0..2c-4 + `beab850` + `d4b9b5b` + 收口 docs |
| 2026-12-26 | SPLIT-3 `hir`/`opt` 边界实现并收口 | HIR 装载器与 opt 空链/peephole 原位迁出，token diff=0、golden out 不变；全量 308/0（531.3s）、C2 26/0、diffid rc0、L3 固定点 PASS、std_lock 252/0、unsafe 408/408 | 本笔（`split-cc-hir-opt-design.md` + `cc/hir/` + `cc/opt/`） |
| 2026-12-26 | SPLIT-5 `hir_gen`/`tvo_defer`/`float`/`driver` 四子片实现并收口，SPLIT-CC 六模块关闭 | `cc/cc.c` 2,791→235 行；四子片逐片 diffid rc0/L3/heap/std_lock/unsafe 408；全量 308/0、C2 26/0；`cc/main.c` 5 行薄壳；不改 HIR/ABI、不夹带 P0 | 本笔（`8450b66`/`6f69dad`/`ce2d83a`/`53957a0`/`7a316b3` + 收口 docs） |
| 2026-12-26 | SPLIT-4 `fe_c` 与 `fe_cpp` 注释边界实现并收口 | `fe_c` 段原位迁至 `cc/fe_c/fe_c.c`，token diff=0、golden out 不变；`cpp_lower.h`/`cpp_ir_*` 清理历史 legacy 注释；全量 308/0（530.0s）、diffid rc0、L3 固定点 PASS、std_lock 254/0、unsafe 408/408 | 本笔（`split-cc-fe-c-design.md` + `cc/fe_c/`） |
