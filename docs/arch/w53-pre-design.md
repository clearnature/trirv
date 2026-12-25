# S0 后组 A/B 只读分析与 W5.3 前置设计（2026-12-25）

状态：**组 A/B 只读分析与前置设计归档（2026-12-25）**；归档时未改 `cc/cc.c` 或任何仓库源码（S1.0 起按用户拍板执行）。S0 已完成：全量 308/308 PASS（1562.5s，日志 `tmp/push-full-20261225-053036.log`），`origin/cpp-frontend=e5723b4`。**S1 执行结果**：S1.0–S1.7 已提交并推送（`ee02d7b..5233721`，8 笔；全量 312/0、1576.1s），收口页见 [`w53-closeout.md`](w53-closeout.md)。探针日志与 scratch 产物在 `tmp/w52_probe/`。用户已拍板 4 项：A3 立即修（仅迁 1 条快照 + `cpp_ir_expr.c` ≤20 行能补则补否则诚实拒收）；B1 硬上限 182/353 不动、实际压到 ≤165、S1.7 再评估下调 BASELINE；B3 宿主先行（P0 门面→P1 in-process）、guest 维持双镜像流式后实测 ≤33% 再合；B2 先抽助手→双轨验证→改绑 oracle→删 cfront、打恢复 tag、保留薄 `tricpp` 别名。

## A1 postasm 碎片剖面（只读探针）

命令：
- `python3 tools/w51b_block_profile.py --tag a1`（日志 `tmp/w52_probe/a1_block.log`、`tmp/w51b_block_profile_a1/profile.log`）
- `python3 tools/heap_phase_probe.py --tag a1 --steps 75000000000 --big 65536`（日志 `tmp/w52_probe/a1_phase.log`、`tmp/heap_phase_a1/probe.log`）

| 项 | 原基线（`memory-table-registry.md` @`ddb1548`） | 当前树 B6（探针） | 变化 |
|---|---:|---:|---:|
| postasm brk（绝对） | 30,990,259 | 31,094,191 | +103,932（+0.731%） |
| 占用（brk−base 16,777,216） | 14,213,043 | 14,316,975 | +103,932 |
| `frag_gap`/`freesum`（空闲洞总字节） | 5,235,390（5.24M） | **5,284,602（5.28M）** | **+49,212（+0.940% / +0.098 点容量）** |
| live（占用−free；块走查） | 8,977,653（估算） | **9,032,382** | +54,729（+0.610%） |
| 最大连续洞（`maxhole`） | 125,001 | **121,536** | −3,465 |
| 洞数（空闲块数） | 旧探针未记录 | **4,489** | 新增读数 |
| frag 比例（free/占用） | 36.84% | **36.91%** | +0.07 点 |

块走查明细：`base=16,777,216 top=31,094,200 live_n=57,009 live_bytes=9,032,382 free_n=4,489 free_bytes=5,284,602 sites=112 overflow=0 bad=0`（top−base=14,316,984，与相位探针差 9 tryte 取点口径）。洞大小分布：

| 桶（tryte） | 洞数 | 字节 | 说明 |
|---|---:|---:|---|
| <729 | 2,426 | 940,320 | 小洞 |
| 729–6,560 | 2,018 | 3,664,296 | 中洞主体 |
| 6,561–19,682 | 42 | 426,870 | |
| 19,683–78,731 | 1 | 32,895 | |
| 78,732–184,319 | 2 | 220,221 | 含最大洞 121,536 |
| ≥184,320 | 0 | 0 | 大段请求无可用洞 |

相位/brk 上推点（`[PH]`）：
- brk：base 16,777,216 → parse 31,006,459（Δ14,229,243）；lower/concat/preasm 持平；**postasm 31,094,191（再 +87,732）**；release/prewrite/end 持平。峰值在 postasm。
- 阈值 ≥65,536 的大请求共 **11 站 / 86 事件 / 40 次 brk 增长 / 合计 10,988,154 tryte**；全部增长集中在 5 个站点（其余 6 站 grew=0）：

| 站点 | 事件 | 请求范围 | grew_n | grew_sum | 备注 |
|---|---:|---:|---:|---:|---|
| `tok_push` | 67 | 184,320 | 31 | 5,714,478 | token 段分配；总洞中无 ≥184,320 洞 |
| `pp_putc` | 6 | 65,536–2,097,152 | 6 | 2,424,897 | 预处理输出增长 |
| `main` | 1 | 1,460,651 | 1 | 1,460,673 | 源拼接主缓冲 |
| `pp_readfile` | 1 | 1,222,181 | 1 | 1,222,200 | 源读取 |
| `pp_new_macro` | 1 | 165,888 | 1 | 165,906 | 宏表增长 |

- 不增长但值得注意的请求：`relabel_fns_order` 230,625、`rec_block_end_keep` 66,996–87,642×5 + 73,728×1、`arena_take_block` 83,447、`tvo_import` 73,728、`rec_block_append_fblocks` 73,728（本期都落入既有洞，margin_min 正）。
- postasm 内的 +87,732 来自 <65,536 的小/中型分配（阈值 64K 探针不逐条列出）；与基线 postasm delta +63,180 同量级，未出现新的大请求悬崖。
- 结论：碎片总量较 5.24M 基线仅 +49K（+0.94%），比例稳定在 ~36.9%；大请求仍由 `tok_push`/PP/源缓冲主导，97% 以上洞在 6,561 tryte 以下、无 ≥184,320 洞，brk 上推是首次适配遇到大请求的既有形状，未见新增离群站点。官方 `selfhost_heap` 峰值 14,277,951=28.405%（B6）为准；探针读数含插桩形状差，不与官方绝对值混比。

## A2 C2 步数增量归因与词法查找变体（只读 scratch）

口径：A1 C2 基线日志 `tmp/w52_probe/phase_arena_c2.log`（2026-12-24 19:36，树在 `05c0d91`；毒化开 **58,194,356,291** 步）；B6 当前树（`c063bf0`/`e5723b4` 源码同）毒化开 **60,661,127,924** 步（`tmp/w52_probe/b6_phase_arena_c2.log`）。总差 **+2,466,771,633 步（+4.2389%）**。

拆因（`tmp/w52_probe/a2_probe.py`；当前编译器 stage 编 `05c0d91` 旧源；产物 `sha16 36cfb935fd64cf9f`）：
| 项 | 步数 | 相对基线 | 占总差 |
|---|---:|---:|---:|
| 基线（旧编译器×旧源，`05c0d91`） | 58,194,356,291 | — | — |
| 当前编译器×旧源（`current` stage × `a2/base/cc/cc.c`） | 58,443,395,438 | **+249,039,147（+0.4279%）** | **10.10%** |
| 当前编译器×当前源（B6 实测） | 60,661,127,924 | **+2,466,771,633（+4.2389%）** | 100% |
| 被编译源码增长（当前×当前 − 当前×旧） | 差 +2,217,732,486 | **+3.8109%** | **89.90%** |

→ **主因是被编译源增长（+2.218e9，占 89.9%）**；编译器实现变化的净开销仅 +0.249e9（+0.428%，占 10.1%）。源码增长账：`05c0d91`→HEAD `cc/cc.c` 22,481→22,548 行（+67；bytes +1,918）+ 新增被 unity include 的 `cc/lex_kernel.h` 333 行 + `cc/diag_kernel.h` 68 行 → 有效源 **+468 行 / +12,579 B（+1.03% 源字节）**，但编译工作按行/函数/AST 增长带来 +3.81% 步数（新增/改写的函数与头文件代码被完整 parse/降级/发射，包含关键字/运算符表与转义/诊断逻辑）。

词法热路径变体（只改 scratch `cc/lex_kernel.h` 的 `lex_is_keyword`；输入均为当前 `cc/cc.c`；四者产物 `1283319 B`、`sha16 f9706c125d62e5a3` 逐字节相同）：

| 变体 | `lex_is_keyword` 实现 | 步数 | 相对当前省 | 占当前 | 占 +4.24% 总差 |
|---|---|---:|---:|---:|---:|
| `current`（B6 实测） | 82 词线性 `strcmp` | 60,661,127,924 | — | — | — |
| `fc` | 首字符不等直接跳过 `strcmp` | 60,336,342,588 | −324,785,336 | −0.5354% | 13.17% |
| `bkt` | `switch(s[0])` 首字符分桶（19 桶，仅桶内 `strcmp`） | 60,143,666,224 | −517,461,700 | −0.8530% | 20.98% |
| `bktlen` | `bkt` + 82 项长度表预筛（先算标识符长度） | 60,118,727,892 | −542,400,032 | −0.8941% | 21.99% |

→ 首字符分桶是主要可回收项（约 0.517e9 步 / −0.85%），长度预筛只再多省 ~0.025e9（−0.041%）；即便最优变体仍比基线高 +1.924e9（+3.31%），所以 **`lex_is_keyword` 线性扫描不是 +4.24% 的主因**；它是有价值的可选优化（约 0.5e9 步），若采纳应放在后续词法片且避免新增 `fixed_char_buf`（长度表用非 `char` 元素类型，如 `int`/`unsigned`；本 scratch 的 `unsigned char LEX_KW_LEN[82]` 仅为测量）。另：`lex_match_punct` 逐表项 `strlen` 为原 B4 已修正的 O(n²) 之外现有形状；C 词法与 C++ 共享表都可受益，但需单独片/实测。

## A3 W5.3 quirk 迁移设计

### 现状（已核）

- `cc/lex_kernel.h` `LEX_PUNCT_CPP[]` 顺序：`...`, `::`, `->`, `++`, `--`, `<<`, `>>`, `<=`, `>=`, `==`, `!=`, `&&`, `||`, `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`。
  因 `<<`/`>>` 在 `<<=`/`>>=` 之前，C++ 词法层把 `<<=` 切成 `<<` + `=`、把 `>>=` 切成 `>>` + `=`。
- `cpp/c/cpp_lexer.c` 顶部注释仍写「PUNCTS 最长前缀（&& 先于 &，<<= 先于 <<）」，与实现及冻结快照不一致（B4 保快照未改注释）。
- 144 例冻结快照 = `cpp/tests/*.cpp` 130 份 + `tests/cpp_cport_lexer.py` PROBES 14 项；保存在 `tests/golden/frontend-frozen.json` 的 `lexer_sha256`。
- 原始 `<<=`/`>>=` 扫描：
  - 130 份语料：无 `<<=`/`>>=` 原文；
  - 14 项探针：`shift-assign`（`int main(void) { int x = 1; x >>= 1; return x; }`）是唯一受影响条目；
  - `punct-prefix` 的 `<<<=` 不受影响：`<<=` 要求前三字符 `< < =`，该串前三字符是 `< < <`，仍走 `<<` + `<=`（前两 token 不变）。
- 影响条目：**仅 1/144**（`shift-assign`）；其余 143 例不变。
- **实测验证（只读 scratch，`tmp/w52_probe/a3_test.py` / `a3_snapshot_diff.json`）**：只在 scratch 副本中重排 `LEX_PUNCT_CPP` 并构建 tricpp，对 `frontend-frozen.json` 的 144 条 `lexer_sha256` 逐例比对 → `cases=144, changed=[shift-assign: 3f958a40dc7b37fa → 5804b67ee2ea40bf], missing=0, unchanged=143`。当前（旧序）`tricpp selftest-lex` 实测：`x >>= 1` 输出 `PUNCT >>` + `PUNCT =`；`1 <<<= 2` 输出 `PUNCT <<` + `PUNCT <=`（改序后仍相同）。

### 迁移方案（须单独裁决，禁静默重冻）

1. **先裁决**：W5.3 quirk 修正属语义边界变更（修正后 `>>=` 成为单一 token，且可能解锁 C++ parser 的 `>>=` 路径）；先记录 `docs/arch/w52-execution-plan.md` 的待迁移项为已批准，再动表。
2. **共享表与注释同笔**：
   - `cc/lex_kernel.h`：将 `<<=`、`>>=` 移到 `<<`、`>>` 之前（可放在 `...`, `::`, `->` 后或表首；保证二者先于 2 字符前缀；C 表不动）；
   - `cpp/c/cpp_lexer.c` 顶部注释改为真实口径（例如「PUNCTS 最长前缀（`&&` 先于 `&`，`<<=`/`>>=` 先于 `<<`/`>>`）」）；
   - 添加单测：直接调用 `lex_match_punct("x>>=1",4,CPP)` 返回 `>>=`，`">>=="` → `>>=` 后剩余；`<<<=` 仍返回 `<<`；C 方言不变。
3. **快照迁移**：
   - 迁移前保存旧 `tests/golden/frontend-frozen.json` 快照与 144 用例列表；用旧/新两版 `selftest-lex` 对 144 例全跑，生成逐例 diff；
   - 预期 143 例 SHA 不变、`shift-assign` 1 例变化；若出现其他变化必须停下查明（不得批量覆盖）；
   - 只更新 `lexer_sha256.shift-assign` 一条，其他条目保持原值；记录旧 hash → 新 hash、命令与日志；
   - `parse_ok`/`sema_dump_sha256`/`capacity_sha256`/`scale_sha256` 不因探针而变；若其他 C++ 测试/生成源含 `>>=`，必须逐个列出并跑语义/双轨。
4. **C++ parser/sema/IR 复核**：
   - `cpp_parser_stmt2.c` `OP_ASSIGN[]` 已含 `<<=`/`>>=`，quirk 修正后 `x >>= 1` 将真正进入复合赋值解析路径；
   - 检查 C 文本路径（`cpp_lower_expr.c`）和 HIR 直出路径（`cpp_ir_expr.c`）对 `<<=`/`>>=` 的支持：`ir_compound_sub` 已定义 `<<`→`-111`/`>>`→`-112`，但 `ir_bin_op` 对普通变量语句位置 `e->s` 可能未含移位（须实测）；若直出路径不支持，必须给出明确诊断（不得静默错编），并按 W5.3 支持范围决定补支持或保留诚实拒绝；
   - 新增语义测试：C++ 文本/IR 两条路径 `x >>= k`、`x <<= k` 在 TriRV 三值移位语义下的期望值（按 ×3^k 口径，不用宿主二进制移位直觉），以及 `x += (y >>= 1)` 等语句/表达式组合。
5. **验收**：`cpp_cport_lexer` 144/0（新快照）、`w52_lex_kernel` 更新断言与 `--red`、`cpp_ir_dual`、`x2_default_direct`、`hir_dual`（C 模式不受影响）、`diffid`、golden 重冻（仅被影响条目）、`selfhost_std_lock`；不静默重冻、不改其他方言/Token 布局。

## B1 fixed_char_buf 182/182 零余量处理方案

### 状态与约束

- `tests/unsafe_block_lock.py` 当前实测：`unbounded_strfmt` 30/31、`fixed_char_buf` **182/182**、`raw_ptr_cast` 138/140，合计 350/353；`BASE-A2` 硬上限 353 不抬，fixed_char_buf 上限 182 不抬。
- 182 分布：`cc/cc.c` 127、`cc/type.c` 1、`cpp/c/*.c` 54（`cpp_mangle.c` 9、`cpp_parser_tmpl.c` 6、`cpp_sema_special.c` 5、`cpp_sema_tmpl2.c` 5、其他 1–3 项）。
- 零余量意味着 W5.3 新代码不能新增任何 `char name[整数]` 形式（除非同笔消除等量或使用非计数写法）。

### 方案（不改 cc.c 的 A/B 阶段只设计；S1/W5.3 前置片实施）

**首选：真实复用/删除，预计可释放 17 个计数（保守高置信候选，实施时逐项验证）：**

| 文件 | 候选 | 预计减少 | 说明/风险 |
|---|---|---:|---|
| `cpp/c/cpp_mangle.c` | 删除未使用的 `static char M_BUF[512]` | 1 | 全文无引用，纯死声明 |
| `cpp/c/cpp_mangle.c` | `enc_type_r`/`enc_components` 的 `piece[280]` 改为直接向 `out` 尾追加格式化 | 2 | 两处互不相交；需验 cap/strncat 边界与 golden 字节 |
| `cpp/c/cpp_sema_tmpl2.c` | `subst_expr_r` 两个互斥分支的 `want[256]` 合并为一个函数顶局部 | 1 | 两分支只读本地、顺序执行；递归重入安全（栈局部） |
| `cpp/c/cpp_sema_special.c` | `sema_build_init_plan` 两处互斥 if 的 `msg[512]` 合并 | 1 | 分支内 `sema_error` 硬退或只做错误输出 |
| `cpp/c/cpp_parser_tmpl.c` | `p_templatedef` 的 `tmp[256]` 与 `cls_short[256]` 合并 | 1 | 互斥分支、均已 `return` 结束 |
| `cpp/c/cpp_parser_tmpl.c` | `p_ext_class_member` 的错误 `eb[512]` 复用 `flat_tvars[512]` | 1 | 比较失败后才覆写，随即 `parse_err` 退出 |
| `cpp/c/cpp_sema_dump.c` | `ty_s` 两个 switch 分支的 `in[220]` 合并为函数顶局部 | 1 | 递归函数每次调用仍需一个局部；仅 2→1 |
| `cc/cc.c` | `pp_process` 四个指令分支的 `name[256]` 合并为一个局部 | 3 | 分支互斥、均在同次循环内使用完；需防 goto skip 生命周期 |
| `cc/cc.c` | `parse_program` 三个互斥分支的 `pbuf[256]` 合并 | 2 | `if(prt)`/`else if(ps)`/`else` 三选一 |
| `cc/cc.c` | `parse_program` 两处 `anbuf[32]` 合并 | 1 | 参数解析循环内两个分支，逐参 strdup |
| `cc/cc.c` | `parse_decl` 两个 `buf[256]` 合并 | 1 | 星号循环与维度循环顺序使用 |
| `cc/cc.c` | `asm_line` 两处 `rr[32]` 合并 | 1 | 两个独立 `if(par)` 分支 |
| `cc/cc.c` | `main` 两处 `b[2048]`（dump asm / argv[3] asm）合并 | 1 | 两个独立分支；合并会改变栈帧布局但无行为差异 |
| **合计** | | **17** | 实际数量以改后 `unsafe_block_lock` 扫描为准 |

**基线处理口径**：因用户要求「不得抬 353 阈值」，建议：
- `BASELINE["fixed_char_buf"]` 暂保持 **182**（硬上限），仅实际计数降至 **165**，形成 17 格 W5.3 余量；`TOTAL_BASELINE=353` 不变。
- 注意这与 `unsafe-surface.md` 维护规则「消除即同步下调基线」存在张力；若按规则下调基线，则无余量，W5.3 只能靠**净零**（新增一个必须同笔删/并一个）或 **`sizeof`/命名常量写法**。建议在 S1 开工前请用户确认采用「硬上限保持 182/353、实际下降供 W5.3 使用」还是「基线同步下降、W5.3 净零」；无论哪种都不抬 353。
- `sizeof(*p)` 类写法仅用于**真实类型派生容量**（如按对象大小定缓冲），不得把任意魔数长度改成伪 sizeof 规避扫描；若 W5.3 确需新缓冲，优先复用既有输出/诊断缓冲或在同笔做等价消除。
- 实施验收：`unsafe_block_lock`（含 `--red`）、`cpp_ir_dual`、`x2_default_direct`、`cpp_cport_*` 相关、`diffid`、`hir_general_c`（源码条目变化按规则处理）、`selfhost_heap` 实测；不动 Token/诊断默认文本；改 `cc/cc.c` 必须在 S1 放行后，A/B 阶段不动。

## B2 tricpp 退役清单

### 现状盘点（只读）

- 宿主构建：`tests/_build_cache.build_cport()` 用宿主 cc 编 `cpp/c/*.c` + `cc/type.c/arena.c/hir.c` 为 `tricpp-<key>`（缓存键含 `cpp/c/**/*.c/.h` + shared）。
- Guest 构建：`tests/selfhost_build.build_tricpp()` 把 `cpp/c/*.c` + `cc/type.c/arena.c/hir.c` amalgam 为 `allcpp.c`，宿主 `trirv_cc` 编成 `tricpp.trv`；`tests/selfhost_l2*.py`、`tests/selfhost_build.py`、`tests/selfhost_compile.py` 等依赖。
- 入口：`cpp/c/tricpp.c` 168 行：`--version/--help`、`selftest-units/types/build/parse/lex/check-dump/check`、`[--text] input.cpp output(.c|.hir)`；`TRV_DIAG_COL` 在 main 读取并 `cpp_lex_set_col`；默认直出 HIR，`TRV_CPP_IR=0`/`--text` 走 C 文本 `lower_tu_run`。
- C 文本管线：`cpp/c/cpp_lower_*.c` 12 文件 3,151 行；但 HIR 路径仍有 32 个跨模块调用点复用其中助手（准确扫描）：
  - `cpp_lower_emit.c`: `lo_alloc/lo_strdup/lo_printf/l_bug/l_flat/l_has_call` 等；
  - `cpp_lower_meta.c`: `l_class_order/l_root_of/l_is_ancestor/l_slot_impl_owner/l_dc_reset/l_dc_needs_owner/l_body_first/l_ends_return` 等；
  - `cpp_lower_stmt.c`: `l_decl_local/l_store_*/l_dtor_*/l_ret_seq_next` 等；
  - `cpp_lower_ctor.c`: `l_ctor_names_build/l_ctor_fname/l_base_path` 等；
  - `cpp_lower_vtbl.c`: `l_extra_vts`；`cpp_lower_call.c`: `l_form_is_ptr`；`cpp_lower_eh.c`: `l_eh_reset_tu`；`cpp_lower_tu.c`: `l_ctor_prelude/l_ctor_prelude_table`；
  - `cpp_selftest.c`（`selftest-units` 15 断言）还引用 `cpp_lower_emit.c` 的 `l_type_c/l_render_ret/l_decl_param`（须随共享助手一并迁出或改走新助手；不能直接删 `cpp_lower_emit.c`）；
  - 纯 C 文本生成函数（`l_expr/l_stmt/l_call/l_switch_stmt/l_emit_* /lower_tu_run/l_emit_globals/...`）无 HIR 路径调用，可在共享助手迁出后删除。
- 外部调用面：`tricpp` 名字出现在 60+ 测试/工具；重点：`cpp_ir_dual.py`（29 处）、`x2_default_direct.py`（24）、`t2b3_vroot.py`（16）、`cpp_mode0_golden.py`（16）、`cpp_ir_gate_negative.py`（14）、`routeb_golden.py`、`cpp_cport_lower/lexer/parse/sema/...`、`selfhost_build/l2/l2_tcc/compile`、`tools/diffid.py`（输入含 `cpp/c/*.c`）、`hir_general_c.py`（128 份含 `cpp/c/*.c`）、`tests/hir_agginit.py`（目标显式列 `cpp/c/cpp_lower_eh_stmt.c`/`cpp_lower_stmt.c`/`cpp_lower_switch.c`）、`tests/hir_variadic_def.py`（目标列 `cpp/c/cpp_lower_emit.c`）、`tools/prod_handwritten_scan.py`（perl 模式名/文本涉及 `l_emit_*` 等，仅文档/扫描）、`unsafe_block_lock.py`（扫描 `cpp/c/*.c`）、`selfhost_std_lock.py`。

### 退役顺序（每步独立 commit，失败可回滚）

1. **冻结与基线登记**：记录当前 `cpp_ir_dual` 2438/0、`x2_default_direct`、`cpp_cport_lower` 77、`routeb_golden` 20/0、`frontend-frozen.json` 全哈希、`cpp/c` 文件清单/行数、`SELFHOST-GAP-MATRIX.md`；确认 W5.3 前期单入口（B3）已过双轨锁。
2. **抽出共享助手**：把 HIR 路径实际调用的 `cpp_lower_*` 函数迁到中性模块（如 `cpp_frontend_shared.c/.h` 或现有 `cpp_sema_*`/`cpp_ir.h`），保持函数体与调用序逐字不变；每迁一组跑 `cpp_ir_dual`/`x2`/`cpp_cport_*`/`hir_dual`。这一步不改行为，不改 golden。
3. **单入口与别名**：按 B3 先做宿主单入口/兼容别名，保留 `tricpp` 命令行语义；不删除任何 cfront 文件，确保 `TRV_CPP_IR_TRICPP/CC` 注入钩子与 selftest 路径可用。
4. **HIR-only 口径与双轨锁改绑（需用户批准）**：`cpp_ir_dual` 验证 mode0≡mode1；删除 cfront 前必须把其 oracle 迁到冻结 golden/HIR-only 锁（不可直接删锁）；`cpp_mode0_golden`/`routeb_golden`/`cpp_cport_lower` 等 mode0 测试改绑定或退休，逐项登记旧 hash。
5. **删壳与 C 文本管线**：删 `cpp/c/tricpp.c` 独立 main（迁入统一驱动）、`lower_tu_run`、`cpp_lower_expr.c`、`cpp_lower_stmt.c`（纯文本部分）、`cpp_lower_switch.c`、`cpp_lower_eh*.c`（文本部分）、`cpp_lower_globals.c`、`cpp_lower_vtbl.c`（非共享部分）、`cpp_lower_tu.c`（保留 prelude 助手迁出）、`cpp_lower_call.c`/`meta.c`/`ctor.c`（仅共享助手段保留后迁走）。每删一文件同步更新 `tests/_build_cache.py`、`selfhost_build.py`、`selfhost_l2_tcc.py`、`selfhost_compile.py`、`tools/three_col_module_probe.py`、`tools/gate_diff.sh`、`tests/hir_general_c.py`、`tools/diffid.py`、`unsafe_block_lock` 基线、`clang_format_files.txt`（若在）、README/架构页。
6. **同步矩阵与门禁**：重生成 `cpp/c/SELFHOST-GAP-MATRIX.md`（`tests/selfhost_compile.py`）；跑 `selfhost_std_lock`（更新 CORE_SOURCES）、`unsafe_block_lock`、`selfhost_build`/`selfhost_l2`、`hir_dual`、`cpp_ir_dual`（改绑后）、`x2_default_direct`、`diffid`、golden、`selfhost_heap`（实测，33% 硬停）；全量由里程碑/pre-push 批准后跑一次。

### 回滚点

- 阶段 1–3 为**无损阶段**（只增/迁助手、加别名）：回滚任一 commit 即可，双轨锁保持绿；
- 阶段 4–5 删除前必须保留可恢复 commit/tag；golden/旧 mode0 哈希先归档不覆盖；任何 `cpp_ir_dual`/golden/diffid 失败立即回退该删除批，不继续后续删除；`tricpp` 兼容别名最后删除，保证测试脚本有回滚路径。
- `SELFHOST-GAP-MATRIX.md` 为生成物，回滚代码后重生成即可。

## B3 W5.3 单入口 C/C++ 分派设计

### 选定形态

按 ADR-59 两种合流形态，W5.3 选 **「`tricpp` 成为 `trirv_cc` 的 C++ 模式」**（而非立即共享全部 lexer/parser/sema）；共享词法/诊断内核已由 W5.2 落地，parser/sema 的深度合并留 SPLIT-CC/后续。

### 入口与分派契约

- 规范入口：`trirv_cc`（宿主规范路径 `cc/bin/trirv_cc`）。语言选择优先级：
  1. `--hir`：一律 HIR 消费模式（保持现有唯一入口语义，不因后缀改判）；
  2. 显式 `--lang=c` / `--lang=c++`（或 `-x c/c++`）；
  3. 输入后缀：`.c`→C，`.cpp/.cc/.cxx/.C`→C++；无后缀/冲突明确报错（不猜）。
- C 模式：现有 C 前端→HIR→TRIRV 后端，命令行/诊断/产物**零变化**；`hir_dual` 保持 765/0。
- C++ 模式：走现有 `cpp_*` 前端；默认 Typed-HIR 直出（`TRV_CPP_IR` 未设或 `=1`），`TRV_CPP_IR=0`/`--text` 在 cfront 未删前保留 C 文本路径；输出 `.hir`/`.c` 规则与 `tricpp` 逐字节/退出码一致；`cpp_ir_dual` 保持 2438/0。
- 兼容别名：`tricpp` 在过渡期保留为同一驱动的 argv[0]/子命令别名（支持 `--version`/`--help`/`selftest-*`/`[--text] in.cpp out`），退出码/stderr 文案不变；`TRV_CPP_IR_TRICPP`/`TRV_CPP_IR_CC` 环境覆盖继续生效（测试可注入旧产物）。

### 分阶段实现（避免破坏 dual 与堆硬线）

- **P0 门面（宿主）**：新增薄驱动入口（独立小源文件或抽 `cc_driver`/`cpp_driver_main`），按上述契约分派到现有 C/C++ 前端入口；宿主 C++ 模式可先同进程调用或最小子进程转发，行为与 `tricpp` 逐字节一致；`tricpp` 别名转发到同一入口。**不改** `cc/cc.c` 主体语义、`Token`、`cpp_lexer` 冻结快照；`hir_dual`/`cpp_ir_dual` 全绿后才进下一步。
- **P1 源码入口统一（宿主 in-process）**：抽 `cc_main` 与 `cpp_frontend_main` 为库式入口，按需合并链接；先做符号冲突审计（`nm`/链接测试）和 golden 字节比对；`TRV_CPP_IR` 与诊断默认输出保持原样；`--lang` 参数解析只有一处。
- **P2 Guest 单入口判定（硬约束）**：当前 C 自编译源码约 27k 预处理行（heap 14,277,951=28.405%），`cpp/c` 全文 15,052 行；直接把双前端塞进一个 guest 自编译镜像按现口径粗估 >33% 硬停（估约 22M/43%，须实测，不作为事实）。因此：
  - 短期 guest 由同一份驱动源码按 `TRV_FRONTEND_C/CPP` 编出两个镜像（入口代码同源、构建目标不同），保持 `tricpp.trv` 与 `trirv_cc` 自举链；
  - 真正单 guest 二进制必须等流式/Phase 化或 SPLIT-CC 把每字节驻留压下来并实测 ≤33% 才合；未达标不得硬合，不得改 33% 红线。
- **P3 删 cfront 与退役别名**：按 B2 顺序，先抽出共享助手、双轨锁改绑批准，再删 C 文本路径与独立 `tricpp` 壳；最后改所有调用方（60+ 测试/工具）从 `tricpp` 到 `trirv_cc --lang=c++`（或保留薄别名一个发布周期）。

### 不破 dual 的硬验收

- 每个阶段：`hir_dual` 765/0；`cpp_ir_dual` 2438/0（或经批准改绑后的 oracle 全绿）；`x2_default_direct`；`cpp_cport_*`；`diffid` 成立；`selfhost_build`/L2/L3；`selfhost_heap` 实测（33% 停）；`unsafe_block_lock`（不新增计数）；`selfhost_std_lock`。
- 默认诊断/产物零偏移：C 模式文本/字节不变；C++ 模式 selftest/lexer TSV/产物与旧 `tricpp` 逐字节相同（mode0/mode1 两轨）；`CPPIR fns=<F> nodes=<N>`/`HIRCONS fns=<F> nodes=<N>` 行、负例非零退出且不留产物的行为不变。
- `hir_dual` 依赖 `cc/bin/trirv_cc` 规范路径与 `build_host_cc()` 宿主构建，统一驱动必须保持二进制内容绑定/缓存键；`cpp_ir_dual` 依赖 `TRV_CPP_IR_TRICPP`/`TRV_CPP_IR_CC` 注入与 `tricpp` 模式 0/1 命令行；P0 别名不得改变二者调用面，P1/P3 改绑须走独立审批并保留冻结 oracle。
- 失败回滚：P0/P1 每步独立 commit，保留旧 `tricpp` 入口；P2 未过堆线不落地为单镜像；`--lang`/后缀分派解析只有一个入口，避免 C/C++ 两份 shell 各自解析参数。

## W5.3 推荐开工顺序（S1）

1. B1 先行片（仅抽/删可复用 char 缓冲，配红锁/实测）；
2. A3 lexer quirk 修正 + 快照迁移（先裁决）；
3. B3 P0/P1 单入口与别名，双轨回归；
4. B2 共享助手抽取 + cfront 退役清单执行（双轨改绑经批准）；
5. W5.3/M5 终验（全量、L3、堆）。

## S1 已拍板决策（2026-12-25，原开工前决策清单）

1. **A3 quirk 修正**：是否按本页方案单独裁决修正 `<<=`/`>>=` 最长前缀（改 `LEX_PUNCT_CPP[]` 顺序 + 修 `cpp_lexer.c` 顶部注释 + 只迁移 144 快照中的 `shift-assign` 1 条，其余 143 条保持不变）；以及修正后解锁的 C++ `>>=`/`<<=` parser 路径是否同步补 IR 直出支持或保留诚实拒收。
2. **B1 余量口径**：是否采用「真实复用/删除 17 个候选、硬上限保持 182/353 不抬、实际计数降到 165 形成余量」；若按 `unsafe-surface.md` 原规则「消除即下调基线」，则 W5.3 只能净零/用 `sizeof` 等价写法，不产生余量。
3. **B3 单入口路径**：先落地宿主单入口 + `tricpp` 兼容别名（不破 dual），guest 单入口推迟到流式/SPLIT-CC 且必须实测 ≤33% 堆红线；不强行把双前端合入 guest 镜像。
4. **B2 cfront 退役双轨锁**：删除 C 文本管线前，`cpp_ir_dual` / mode0 golden 的 oracle 改绑与退役需单独批准，不在 S1 静默删锁。
