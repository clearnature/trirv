# W5.2 执行计划与检查点收口（2026-12-24）

状态：**W5.2 首片已落地并推送（`701cb39` / 回填 `05c0d91`，heap 27.950%）；阶段 A 检查点收口完成（9 笔已推、全量 302/302、C2 已补）；B0 + B1/W5.2-2a + B2/W5.2-2b + B3-1 已落地（B3-1 `5d6152a`；B3 后评估 `w52-post-b3-eval.md`）；T1 cc_deep 拆分已落地（`917b51f`，fast 282/0 **466.1s**，slow `cc_deep_heavy` 2/0 197.0s）；T2 M4-1a host/guest 矩阵已落地（`c928d70`，15/0 2.63s；fast 283/0 **451.0s**）；**B4/W5.2-4 共享词法内核已落地（`59e912f`；fast 284/0 481.1s；heap 28.322%）**；**B5/W5.2-5 共享诊断内核 + getenv 上移 driver 已落地（`5f58f96`；新锁 `w52_diag_kernel` 3/0；diffid 成立；heap 14,277,951=28.405%；fast 285/0 463.2s；full **308** 套）**；**B6/W5.2-6 定向收口完成（L3 固定点 PASS / C2 两遍 60,242,296,038 / 60,661,127,924 步（<75e9）；hir_dual 765/0、cpp_ir_dual 2438/0、hir_general_c 237/0、diffid 成立、heap 28.405%、std_lock 219/0、unsafe 31/0 350/353、fast 285/0 463.2s）；S0 全量门禁 308/308 PASS（1562.5 s，日志 `tmp/push-full-20261225-053036.log`）、已推 `origin/cpp-frontend=c063bf0`（05c0d91..c063bf0）**；W5.3 S1 已执行并本地收口（S1.0–S1.6 `ee02d7b..d06d8f3` 七笔 + S1.7 docs 回填；fast 289/0；定向核验见 [`w53-closeout.md`](w53-closeout.md)；未推送）**。
依据：[架构蓝图 §5/§7](architecture-blueprint-2026-12-24.md)、[`w52-srcloc-slice1.md`](w52-srcloc-slice1.md)、[`docs/hard-gates.md`](../hard-gates.md) 与用户 2026-12-24 执行计划。

## 0. 蓝图与口径核对

- 蓝图 §5：W5.2 入口条件 = W4.1d 堆实测 **≤28.00%**；首片 ≤50 行 `cc/cc.c`，`SourceLoc` 行列表示；**每片 `diffid` 0 + 堆实测；撞 33% 硬停**。§7 硬红线同列 **堆 >33%**。
- 入口实测：`a5156f1` 堆 14,062,635 / 50,266,112 = **27.976%**；首片 `701cb39` 14,049,270 = **27.950%**（距 28.00% 余 25,241 tryte / 0.0502 点；距 33% 停线 5.0502 点）。余量很薄，但**不再为死守 28.00% 微调**；后续按实测 + 台阶（±33K 级）监控，撞 33% 才停。
- **口径订正（2026-12-24 用户裁决）**：旧审计页 W5.2/W5.3 行里的「堆 ≤48% / ≤48.5%」是 2026-12-22 历史口径，已被蓝图 §5/§7 的「每片实测 + 33% 硬停」取代；活跃计划不再以 48%/48.5% 作为验收线。历史归档页（`docs/PUSH-SEGMENT-*`、Wave 2/3 记录、`docs/hard-gates.md` G-HEAP-BUDGET 的 Wave 4 段）保留原历史数字，不篡改。
- 约束：不改 `cc/hir.h`、`cc/hir.c`、HIR 私有编码、`TypeKind` 33 值末尾追加约定、`cc/cc.c` 单步净增 >300 行红线、A-6 fallback 边界（15 形态 + VLA/VMT）；`BASE-A2` ≤353（当前 **350/353**，余 3 格）。

## 阶段 A：检查点收口（不改 C 源码）

| ID | 任务 | 状态/证据 |
|---|---|---|
| A1 | 补跑 Phase Arena C2（`TRV_PA_SELF_COMPILE=1 python3 tests/w41d_phase_arena.py`），毒化开/关两遍全量自编译 `cc/cc.c` | **已完成（26/0 PASS）**：毒化关 57,781,015,856 步（75e9 的 **77.04%**，余 **17.22e9**）/ 毒化开 58,194,356,291 步（**77.59%**，余 **16.81e9**）；delta +413,340,435（+0.715%，比 **1.00715×** ≤1.25）；较 `6c4054a` 关 −5.77e9（−9.07%）/ 开 −5.77e9（−9.02%）；两遍产物逐字节相同；日志 `tmp/w52_probe/phase_arena_c2.log` |
| A2 | 核对工作树/未跟踪项 | 实际 **clean**；`tools/deepseek_v4_tokenizer/` 已按 2026-12-23 用户指示删除（G2 不再待确认）；无未跟踪项 |
| A3 | 推送 9 笔（`2518538..05c0d91`）到 `origin/cpp-frontend`，以 `TRV_GATE_FULL=1 git push` 触发 pre-push 全量覆盖 `a5156f1 + 701cb39` | **已完成**：9 笔 `2518538..05c0d91` 推送 `origin/cpp-frontend`（remote = `05c0d91`）；`TRV_GATE_FULL=1` pre-push 全量 **302/302 PASS，1524.2s**（PASS 302 / FAIL 0 / XFAIL 0 / XPASS 0 / TIMEOUT 0 / MISS 0；日志 `tmp/push-full-20261224-193653.log`） |
| A4a | 文档纠偏：活跃计划/审计状态统一 33% 硬停；记录 W5.2 首片、C2、推送全量结果 | 本页 + 蓝图/审计/M5-pending/workstreams 同步（docs-only 提交） |
| A4b | `cc_ftruth.py --red` S1 盲区处置：标为结构变异锁（legacy `gen_brfalse` 默认 IR 路径不执行，结构判据保留）；Token 死槽审计；`BASE-A2` 复核 | **已处理**：`cc_ftruth.py --red` **6/6 PASS**（S1 标为 legacy 路径结构变异锁；正常 34/0）；Token 死槽审计通过；`unsafe_block_lock` 31/0（`BASE-A2` 350/353）；Token 死槽审计：`Token.slen` 仅 `TK_STR`/`tok_srcloc`/`TokSnap` 读，`Token.numw` 仅 `TK_NUM`/`tok_srcloc`/`TokSnap` 读（无冲突）；`unsafe_block_lock` 31/0（350/353） |

## 阶段 B：W5.2 逐片（小步，每片必测）

总目标：`cpp/c`（47 文件 / 14,689 行）与 `cc/cc.c` 共享前端基础设施合流；`TypeKind` 33 值末尾追加；单套词法/诊断过双语全量回归；`diffid` 0 + 堆实测；撞 33% 停。蓝图只定首片，B0–B6 为执行切法，逐片按实测预算调整。

| 片 | 内容 | 验收/预算 |
|---|---|---|
| B0 | 只读盘点 `docs/arch/w52-unified-lex-recon.md`（≤150 行）：列出 `cpp/c` 与 `cc/cc.c` Token/关键字/转义/诊断/`#line` 差异与 W5.2-1 列号缺口 | 报告落盘；不改代码 |
| B1 / W5.2-2a | `cc/cc.c` 诊断点 `cur()->line` 等迁到 `tok_srcloc()` 行列；`cx_errorf`/`float_guard`/`fparse_diag` 统一 `SourceLoc` 入口；默认诊断格式用开关隔离 | **已落地**（[`w52-diag-loc-slice2.md`](w52-diag-loc-slice2.md)）：净 +19 行（≤50）；`w52_srcloc` 8/0（--red 11/0）；`diffid` 成立；heap **14,094,153 = 28.039%**（+0.089 点，<33）；BASE-A2 350/353；fast 280/0 519.6s（提交 5a0d928）。`lex_error` 归 B2（C++ `Tok` 补列后） |
| B2 / W5.2-2b | `cpp/c` 的 `Tok{kind,val,line}` 补列（或旁路位置表）与 `lex_error` 行列接口 | **已落地**（[`w52-cpp-loc-slice3.md`](w52-cpp-loc-slice3.md)）：`Tok`/`PTok` 补 col、`line_start`/tcol、`lex_error` (line,col) 与 TRV_DIAG_COL；冻结 snapshot 144/0 不变；新锁 `w52_cpp_loc` 7/0（--red 10/0）；`diffid` 成立；heap 28.039% 同 B1（cc.c 未变）；`hir_general_c` 重冻 237/0（1 源 + 10 头布局产物变）；fast 281/0 509.8s（提交 13d2b7f） |
| B3 / W5.2-3 | 预处理源位置：宏展开前后映射、include 栈、`#line`/`__LINE__`/`__FILE__`、pp 错误位置；cc pp 与 `cpp/c` 输入路径共用表示 | 设计冻结：[`w52-sourcemap-design.md`](w52-sourcemap-design.md)；**B3-1 已落地**（[`w52-sourcemap-slice4.md`](w52-sourcemap-slice4.md)）：cc 侧紧凑 SourceMap（include/parent/depth、#line、宏跨行起始行、TRV_DIAG_COL/TRV_CTX 可见、默认零分配）；`w52_sourcemap` 7/0（--red 10/0）；diffid 成立；heap 14,106,636=28.064%；golden 仅 cc.c 重冻；fast 282/0 531.9s（提交 5d6152a）；Token/cpp 未动 |
| T1（门禁提速，非 B 片） | `cc_deep` 重子例拆分：`chain-1500` fast 只 host 编译；guest stage1 字节恒等移 slow/full `cc_deep_heavy.py`（不删除） | **已落地**（提交 `917b51f`；[`w52-post-b3-eval.md`](w52-post-b3-eval.md) §1）：`cc_deep` 12/0 **4.31s**（原 192.26s）；`cc_deep_heavy` 2/0 **197.03s**（`--red` 3/0）；fast 282/0 **466.1s**（较 531.9s **−65.8s / −12.4%**）；full 305 套；未改 cc.c/heap/diffid/BASE-A2 |
| T2（M4-1a，门禁前置） | `tests/cc_host_matrix.py`：host `trirv_cc` 与 VM guest `stage1` 固定矩阵字节恒等（sizeof/45-trit 边界/char/移位/常量折叠/TF45/布局/重定位/控制流/负例诊断） | **已落地**（提交 `c928d70`；[`m4-1a-matrix.md`](m4-1a-matrix.md)）：15/0 **2.63s**（11 正例字节恒等 + 3 负例 rc/诊断一致）；`--red` 8/0；fast 283/0 **451.0s**；full 306 套；未改 cc.c/heap/diffid/BASE-A2 |
| B4 / W5.2-4 | 共享词法内核：关键字/运算符表、数字后缀、字符/字符串转义（`lex_escape` 口径）、EOF/非法字符/宽字符拒绝；`cc` 45-tryte Token 段与 `cpp/c/cpp_lexer` 经适配层共享内核 | **已落地**（[`w52-lex-kernel-slice5.md`](w52-lex-kernel-slice5.md)，提交 `59e912f`）：新增 `cc/lex_kernel.h`（82 词表/双方言运算符表/转义解析/字符类）；`cc.c`、`cpp_lexer.c` 删重复表并走共享内核；C 无界运算符匹配修正逐 token `strlen` 二次方（type.c guest 步数 1.52e9→0.501e9，B3 0.491e9）；新锁 `w52_lex_kernel` 2/0（--red 7/0）；`lex_escape` 336/0（--red 11/0）；`cpp_cport_lexer` 144/0 冻结不变；golden 重冻 237/0（仅 2 源条目）；diffid 成立；heap **14,236,326=28.322%**；BASE-A2 350/353；fast 284/0 **481.1s**；Token 45-tryte/4096 段未破 |
| B5 / W5.2-5 | 统一诊断层：级别/诊断码/类别、错误上限与级联抑制、可选源码片段；C 与 C++ 共用输出核心；宿主/VM 一致 | **已落地（B5-1；[`w52-diag-kernel-slice6.md`](w52-diag-kernel-slice6.md)，提交 `5f58f96`）**：新增 `cc/diag_kernel.h`（68 行：严重级/类别码/DiagState/diag_init/diag_emitv/diag_emit/diag_limit_hit）；`cx_errorf` 迁 DiagState（首错/级联/上限20 不变）；C++ `lex_error`/`parse_err`/`P_expect`/`sema_error` 走 `diag_emit`；`cpp_lexer.c` 删 `getenv` 改 `cpp_lex_set_col`，`tricpp.c` driver 传入；新锁 `w52_diag_kernel` 3/0（--red 7/0）；`w52_cpp_loc` 7/0（--red 10/0）；golden 5 源条目 237/0；diffid 成立；heap **14,277,951=28.405%**；fast 285/0 463.2s；可选源码片段未做（边界） |
| B6 / W5.2-6 | 收口去重：双语 parity 成立后退役重复旧词法/诊断路径；全量双语回归 + `hir_dual`/`cpp_ir_dual` + `diffid` + L3 + `std_lock` + 全量门禁 | **定向收口完成（[`w52-b6-closeout.md`](w52-b6-closeout.md)，2026-12-25）**：B6.1 审计无安全可删旧残余（B4/B5 已删重复词法表/内联转义链/词法 getenv，无源码改动）；B6.2 `<<` 先于 `<<=` quirk 已入 W5.3 待迁移项；B6.3 堆 +129,690/+41,625 为源体量/AST 正常增量（无新 malloc 调用点）；B6.4 std_lock 217→218→219 为两新头各 +1 文件 lint，matrix getenv 行已清；B6.5 L3 固定点 PASS、C2 两遍 60,242,296,038/60,661,127,924 步、`hir_dual` 765/0、`cpp_ir_dual` 2438/0、`hir_general_c` 237/0、`diffid` 成立、heap 28.405%、std_lock 219/0、fast 285/0 463.2s；**S0 全量门禁 308/308 PASS（1562.5 s；`tmp/push-full-20261225-053036.log`）、已推 `origin/cpp-frontend=c063bf0`** |

每片最小门禁：`diffid` 0 + `selfhost_heap` 实测 + `BASE-A2` ≤353 + 相关锁；每 2–3 片或里程碑跑隔离全量一次。堆管控：正常片记录实测，出现异常台阶立即停查；绝对峰值 33% 硬停。

## 阶段 C：提速评估（B2 后）

- 评估提前做 **M4-1 最小 `cc_host`**：宿主原生交叉编译器 + 字节恒等矩阵（64 位宿主 `sizeof(long)` / 字节序 / 有符号移位与 45-trit VM 算术对齐）。
- 目标：把日常 `fast` 501s 压到 Tier 0 ≤30s；可机检、内容寻址缓存。若可行，与 W5.2-3/4 并行推进；不可行则记录阻塞项继续现有门禁。
- **评估结论（2026-12-24，[`m4-1-cc-host-eval.md`](m4-1-cc-host-eval.md)）**：宿主交叉编译 `build_host_cc` 已是现状（ADR-58）；fast 509.8s 主要耗在 VM 解释/stage1 自举/重复宿主对照（`cc_deep` 242.75s 等），cc_host 本身不是 501→30s 的解药。建议先做 M4-1a host/guest 字节恒等矩阵（约 0.5–1.5 天，不改 `cc/cc.c` 语义），Tier 0 用独立小成员表 + 内容缓存实测；**不暂停 W5.2 B3–B6**。

## 阶段 D：W5.2 收口后主线

1. **W5.3 / M5**：单入口 C/C++ 模式分派、合并 sema/parser、退役独立 `tricpp` 双份壳、删除 `cfront` C 文本生成管线；RFC-M4-01 17 份 EH TU（路径 B）；自举 + M5 终验（全量 0 FAIL + L3 固定点 + 堆实测，33% 停）。
2. **SPLIT-CC 6 模块**：`lex/pp` → `be_trirv` → `hir` → `fe_c/fe_cpp` → `opt` → `driver`；`cc/main.c` <100 行；每模块 `diffid` 0 + L3 + dual 锁 + `std_lock` + `BASE-A2` + 堆不升 + 里程碑全量。
3. **逐函数真流式 + IR 句柄化**：W4.1d 已落 `P_WRITE_TEMP`/`P_LABEL` + 毒化默认开；B-6 `P_PARSE_TEMP` 未启动（实测收益低，按纪律未切）；后续按生命周期表扩展 `P_HIR`/`P_LONG`、裸指针→整数句柄、`-emit-hir` 无损往返；验收 50 万行合成 TU 峰值 ≤35%、`--arena-poison` 0 崩溃、`diffid` 0。
4. **三态工具链 + 三层门禁**：`cc_host`、Tier 0/1/2、内容寻址 `.o` 缓存/PCH；Tier 0 ≤30s、Tier 1 2–5min、Tier 2 独占串行。
5. **M6/M7 与远期**：C23/C++23 完备化、`_Complex` 真语义、模板/异常/GNU 扩展/调试信息；M6 语言接入契约层/SDK/方言标记（入口 = W5.3 完成并获放行）；M7 BASIC 参考前端；C 接力与自举阶梯（GCC 4.7.4 → 过渡 8/10/11 → GCC 16 / LLVM 23，sysroot/链接契约，LLVM Support/ADT 与 `llc` TriRV Target；`shl x,1` 是 ×2 不可映射 trit 移位）。

### W5.3 待迁移项（B6.2 登记，2026-12-25）

- **C++ 运算符最长前缀 quirk（`<<`/`>>` 先于 `<<=`/`>>=`）**：共享表 `cc/lex_kernel.h` 的 `LEX_PUNCT_CPP[]` 为保 144 例冻结快照，逐项保留原 `cpp_lexer.c` `PUNCTS[]` 顺序（`<<`、`>>` 在 `<<=`、`>>=` 之前）。因此 `<<=` / `>>=` 当前会被词法层切成 `<<` + `=` / `>>` + `=`；`cpp/c/cpp_lexer.c` 顶部注释写的「PUNCTS 最长前缀（&& 先于 &，<<= 先于 <<）」与实现及冻结快照**不一致**（原始存量注释，B4 未改快照/未改注释）。W5.3 统一前端若改为真正最长前缀，必须单独裁决、调整 `LEX_PUNCT_CPP[]` 顺序并修正该注释，同时同步迁移 144 例冻结快照/`_frozen_frontend`；不得静默重冻。B4 维持快照不变是正确的过渡选择。**S1.2 已按拍板修正**：`LEX_PUNCT_CPP[]` 改为最长前缀（`<<=`/`>>=` 先于 `<<`/`>>`）、注释同步、仅迁移 `shift-assign` 1 条冻结快照（其余 143 条不变），`cpp_ir_expr.c` 补 `<<`/`>>` 支持、值位置复合移位诚实拒收；见 [`w53-closeout.md`](w53-closeout.md)。
- **其他待迁移项**：B3-1 line 粒度 SourceMap（宏实参 token 级展开栈未映射）；B5 可选源码片段未做、C++ 仍首错 `exit(2)`、`cpp/c` 无预处理（独立前置 pp 管线归 W5.3）；`cc/cc.c` 仍为 C 前端 unity 主体，SPLIT-CC 6 模块未拆。

## 挂账与停点

- 全量已补：2026-12-24 19:36–20:02 `TRV_GATE_FULL=1` 全量 **302/302 PASS 1524.2s**（覆盖 `a5156f1` + `701cb39`）；随后已推送 `2518538..05c0d91` 到 `origin/cpp-frontend`（remote `05c0d91`）。fast 当前 280/0 501.1s。
- A3 已推送 9 笔（`2518538..05c0d91`）；之后 A4/B0/B1 为本地文档/测试/代码提交，默认不推送（除非里程碑/用户指示）。B1 堆 **28.039%**（略过 28.00% 入口线，按用户决策不微调；距 33% 硬停线 4.96 点）。
- A-6 fallback 边界（15 个 `want_ir=False` 形态 + VLA/VMT + `gen_stmt` 族）保留；不得删或改硬拒；后续清零须独立 RFC 验收表。
- 慢验证：L3 固定点已在当前树通过（stage1/stage2 电池 29/0×2、stage2≡stage1 逐字节；hermetic 默认关未跑）；Phase Arena C2 毒化关/开 60,242,296,038 / 60,661,127,924 步（两遍产物逐字节相同）；B-6 未启动。
- `cc_ftruth.py --red` S1（legacy `gen_brfalse`）在默认 IR 路径不触发 e2e 红，已按结构变异锁登记；`BASE-A2` 350/353 余 3 格，新代码禁增原始指针强转。
- 不推送点：S0 已授权并完成 `05c0d91..c063bf0`（24 笔）推送与本回填 docs 提交 plain push；此后任何新提交要推送须再获用户指示。
- **B3 后两项评估已交 + T1/T2/B4/B5 已落地**（[`w52-post-b3-eval.md`](w52-post-b3-eval.md)、[`m4-1a-matrix.md`](m4-1a-matrix.md)、[`w52-lex-kernel-slice5.md`](w52-lex-kernel-slice5.md)）：① T1 `cc_deep` 拆移 slow/full（`917b51f`；`cc_deep` 4.31s、slow 2/0 197.0s；fast 282/0 466.1s，较 531.9s −65.8s）；② T2 M4-1a host/guest 字节矩阵（`c928d70`；15/0 2.63s，--red 8/0；fast 283/0 451.0s；未改 cc.c）；③ B4 共享词法内核（`59e912f`；w52_lex_kernel 2/0，lex_escape 336/0，diffid 成立，heap 28.322%，fast 284/0 481.1s）；④ B5 统一诊断内核（`5f58f96`；w52_diag_kernel 3/0，cpp_lexer getenv 上移 driver，diffid 成立，heap 28.405%，fast 285/0 463.2s）；⑤ B6 定向收口（[`w52-b6-closeout.md`](w52-b6-closeout.md)；L3/C2/dual/golden/diffid/heap/std_lock/unsafe/fast 读数见页；**S0 全量 308/308 PASS（1562.5 s；含 cc_deep_heavy 254.29 s；selfhost_heap 538.39 s；selfhost_l3 560.51 s；w41_streaming_memory 476.65 s；w41d_phase_arena 79.24 s；cpp_strict_oracle 116.71 s；hir_general_c 109.36 s），已推 origin/cpp-frontend（c063bf0）**）。
- **S0 已完成（2026-12-25）**：按 `docs/hard-gates.md` 与 `.githooks/pre-push` 执行唯一一次 `TRV_GATE_FULL=1 git push origin cpp-frontend` → 全量 **308/308 PASS**（1562.5 s，日志 `tmp/push-full-20261225-053036.log`；cc_deep_heavy 254.29 s；selfhost_heap 538.39 s；selfhost_l3 560.51 s；w41_streaming_memory 476.65 s；w41d_phase_arena 79.24 s；cpp_strict_oracle 116.71 s；hir_general_c 109.36 s），推送 24 笔至 `origin/cpp-frontend=c063bf0`；docs 回填 plain push 对齐。下一步待用户批准 S1（W5.3 主体）；组 A/B 只读/前置设计报告单独交付，不动 `cc/cc.c`。
