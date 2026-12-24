# W4.1d 对象级生命周期表（B-2，只读盘点，2026-12-24）

状态：**只读盘点；不改 `cc/cc.c`**。基线 `ee313b7`（代码仍 `ddb1548`，22,558 行，sha16 `dc706e54ffc2dacb`）。
目的：动 Phase Arena 前先把「谁活到哪一刻、能不能整池 reset、是否早释放、是否 realloc 增长」钉死。
行号/尺寸已逐站点对回 `cc/cc.c` 实测。配套：[`architecture-blueprint-2026-12-24.md`](architecture-blueprint-2026-12-24.md)、
[`w41d-hole-match-recon.md`](w41d-hole-match-recon.md)、[`memory-table-registry.md`](memory-table-registry.md)。

## 0. 口径先定

- **27,450 官方−相位差是测量偏差，不是可回收内存**：官方短路径 `selfhost_heap=14,240,493`，相位探针
  `postasm/end=14,213,043`；长路径 14,255,487（比短路径 +14,994）→ 路径长度不是原因，是探针 wrapper/CNT
  使读数偏低。不进池大小，以官方短路径为硬闸门。
- **4.46M 未归因 live**：T_peak live≈8.98M，已明确小计≈4.52M。Top-N 口径 = **未归因 4.46M 的 ≥90%**；
  未列项不得当 0。
- **73,746 请求时刻** `maxhole=70,614`（125,001 是更晚的 postasm 读数）；前邻 `SYM.FNS` 73,746 活块，
  后邻 atom 名块 2,205，再后 44,730 洞；差 3,132。
- **官方 postasm 增量 89,460 = 2×18,450（`rlx_mark2` 两个 realloc）+ 4×13,140（`lt_at` 四个块）**，逐项相加
  分毫不差（ddb1548 基线的读数恒等式推论，未经逐请求官方插桩证实）。
- **V0（仅 B-3）低阈值相位探针复核**（`--big 4000`）：探针布局下 postasm brk 增量 50,040 = 2×18,450 + 1×13,140
  （`rlx_mark2` ×2、`lt_at` ×1）；`lab=23182/…/32/32` 两表各 32 块，`NRLX=1,220 / CAPRLX=2,048`，`pg=408` 块。
  **V0 官方布局下 postasm 只涨 18,450**（一次 RLX realloc），64 个 `lt_at` 块、`chk`(83,583)、`stream`(65,536)
  全部落洞 → **P_LABEL / P_WRITE_TEMP 在 V0 官方布局里的可回收量是 0**。

## 1. 对象生命周期表

| 对象 / 站点（`cc/cc.c` 行） | 分配/增长 | 首→末使用 | 早释放 | reset 点 | 池 | 备注 |
|---|---|---|---|---|---|---|
| `SYM.FNS`（`grow` 2451；调用 17810/17821） | realloc 2×，2048×36=73,728 | parse→进程尾 | 否 | 不 reset | **P_LONG** | 73,746 请求前邻；容量策略不在首刀 |
| `CG.FBLOCKS`（`rec_block_end_keep` 8605/8611） | realloc 2×，2048×36 | parse→concat（8643） | 否 | concat 后 | **P_HIR_LONG** | **不是 postasm**；首刀不碰 |
| `CG.BLOCKS`（平移 8626–8639） | realloc | parse→concat | 否 | concat 后 | P_HIR_LONG | 与 FBLOCKS 同寿命 |
| `CG.REC_SLABS`（`rec_push` 8553/8566） | malloc 729×9=6,561/片 | parse→concat | 部分（`rec_reset` 8573） | concat 后 | P_HIR_LONG | 流式复用，不整池 reset |
| `CG.RECF_SLABS`（`rec_view_slab` 8530） | malloc 6,561/片 | concat→编码 | **是**（`rec_view_drop_step` 8548 逐片） | 编码后 | P_CONCAT_TEMP | 逐片归还给 PG 复用，不能 bump |
| `LT_BLK[2][243]`（`lt_at` 19234/19238） | malloc 729×18=13,122/块 | 计数轮→**`reloc_resolve(1)`** | 否 | **reloc 后、write 前** | **P_LABEL** | `find_label` 19342→`lt_at(0,·)`；write_trv2 不引用 |
| `ASM.RLX_IDX/LV/TRAMPO`（`rlx_mark2` 188–208） | **realloc 2×** 192/196/199 | `rlx_decide_pass`→编码轮（20534–21532） | 否 | assemble_all 返回后 | **P_RLX** | realloc 增长 → 不进首刀 |
| `PG_BLK`（`pg_alloc` 20370/20374） | calloc 729×4=2,916/块 | 编码轮→write | 否 | write 后 | **P_WRITE_LONG** | `PGW` 被 write_trv2 消费，不能 postasm reset |
| `write_trv2 chk`（21662） | malloc `(n/32+2)×9`，自举≈83.5K | write 内 | **否（从不 free）** | write 后 | **P_WRITE_TEMP** | 固定大小、无 realloc |
| `write_trv2 stream`（21774/21788） | malloc 65,536 | 流写出 | **是**（流写完即 free，段表写出前） | write 后 | **P_WRITE_TEMP** | B3 改 32K 仅省 12,960 |
| token 段（`tok_push` 616/622） | malloc 4096×45=184,320 | lex/parse | **是**（`tok_release` 599 逐段） | — | **不进 bump** | 早释放是降堆关键 |
| AST `Node` 负载（`ext_alloc` 2412） | 函数级 `Arena`（`FN_EXT_CHUNK` 7274） | parse→函数 lower | **是**（20229 destroy） | 函数结束 | **P_FN_ARENA（已有）** | 不并入单一 P_PARSE |
| `PP.PMACROS`（677/1612）+ 宏串（`pp_strdup` 695） | 数组 realloc；串 malloc | 预处理→parse | `#undef` 逐个（711） | `pp_reset`（1658） | **P_PARSE_TEMP 候选** | 只有「宏串」合格；数组是 realloc |
| `PP.PP_OUT`（683/698/1649） | realloc 2×（4096 起，主文件终态 2,097,152） | 预处理→`main` 拼接（**22196 `free(bufs[i])`**） | **是**（拼接后立即释放） | 拼接后 | **P_PP_TEMP（已释放）** | realloc 增长，不进 bump；`LEX.P` 指入的是拼接副本 `src`（1,454,161，parse 期保活），**不是** PP_OUT |
| `OCC_TXT/LEN/K`(8082)、`STRSEG/STRLEN`(8075)、`FNRETS/FNEYS`(8067) | GROW/realloc | parse→postasm/write | 否 | 进程尾 | **P_LONG** | 跨 write |
| `CX.types`（`type_ctx_new` 22112） | Arena 块 | 全程 | 否 | 进程尾 | **P_LONG** | 早释放仅 −0.093 点，不动 |
| `LINK.TVO_OUT`(19187)/`PEND_UNDEF_*`(8025) | GROW | link→concat | 部分（22383） | concat 前 | P_LINK_TEMP | 已有释放 |

## 2. 允许的 reset 点（硬顺序）

```text
pp_reset                         → P_PARSE_TEMP（仅宏串；PMACROS 数组/PP_OUT 是 realloc，留 libc）
concat 完成                      → P_HIR_LONG / P_CONCAT_TEMP（FBLOCKS/BLOCKS/RECF 已消费）
assemble_all 返回                → P_RLX（write_trv2 / reloc_resolve 均不引用 RLX；首刀不做）
reloc_resolve(1) 完成            → P_LABEL（find_label→lt_at 的最后一个读者）
write_trv2 返回                  → P_WRITE_TEMP（chk/stream）
进程尾                           → P_LONG（符号/类型/字符串/PG）
```

**禁止**：`rec_block_end_keep`/FBLOCKS 进 P_POSTASM；`lt_at` 在 `assemble_all` 后 reset；token 段进 bump arena；
AST 并入单一 P_PARSE；`rlx_mark2`/`PP_OUT`/`PMACROS`/`FBLOCKS`/`SYM.FNS` 等一切 realloc 增长对象直接进 bump。
自主追加 P_HIR 时同样适用上一句（**不含 FBLOCKS 及一切 realloc 增长对象**）。

## 3. slab 初值 = B-2 实测水位（不拍脑袋）

| 池 | 自举真实水位 | 初值口径 |
|---|---|---|
| P_LABEL | NLAB=23,150 → 每表 32 块、两表 64 块 × 13,122 = **839,808** | 块长沿用 729 项；块长是变量，B-5 用 what-if 取实测最优后定 |
| P_WRITE_TEMP | chk≈83.5K + stream 65,536 = **≈149K**（两个独立请求） | 不设大主 slab：单块 >149K 的请求比两个请求更易撞洞 |
| P_RLX（未做） | CAPRLX 终态 2048：18,432 + 18,432 + 2,048 = **38,912** | 做之前先定「精确容量或单独 growable」方案 |
| P_PARSE_TEMP | 宏串总量未测（PMacro 317 tryte/个，仅作量级参考） | B-6 先探针后定 |

## 4. B-3 原语口径（已核实）

- `cc/cc.c:23` 是 `#include "arena.c"`：**Arena 原语已在自举单元内**，不新写第二套。
  `arena_reset` 留首块（`cur=chain, off=0`）、其余块进复用链、不归还 libc——正合「Phase Arena」语义。
- 只补 **毒化** 包装（B-3 初版默认关；**2026-12-24 用户裁决改为默认开**，显式关 = `TRV_ARENA_POISON=0` / `--no-arena-poison`；DEF-W41D-PA-02 后开销 1.04×）：`arena_rewind`/`arena_reset` 把作废区刷 `0xDD`
  （221 < 243，tryte 可表示）。测试开、产线关；`0 崩溃` 才算过。
- 约束：新代码 **0 个新指针强转**（`BASE-A2`：`raw_ptr_cast` 140 / 合计 353，只减不增）；
  `void *` 返回直接赋值即可。

## 5. 落地前写死的收益估计（B-7 对表用）

| 刀 | 估计（tryte / 点） | 依据 |
|---|---|---|
| B-4 P_WRITE_TEMP | **0 ± 噪声** | 官方布局 chk/stream 落洞（grew 0）；仅在 B2 类布局有收益 |
| B-5 P_LABEL | **0 ~ −52,560（−0.105 点 → 28.23%）** | 上限 = 官方 postasm 四次落洞失败的 `lt_at` 请求；块长不变则 ≈0（每块多 35 tryte 头） |
| B-6 P_PARSE_TEMP | **0 ± 噪声（量级 ≤ 数万）** | 宏串总量小；未测 |
| 合计 | **0 ~ −52,560** | **按设计不达 28.00%**：余项 = FBLOCKS 73,746（规则禁碰）+ RLX 36,900（realloc，不在首刀）+ 2,776 |

噪声带取 **±3,000 tryte**（此前实测账本与里程碑门禁读数有 ~1,773 的 brk 布局时序差）。
**停手线**：任一刀实测使 `selfhost_heap` 高于 14,243,493（基线 +3,000）即判反升，回滚该刀并交只读诊断。

### 5.1 配对实测（2026-12-24，`tmp/w41d/`，变体树 + 官方 `selfhost_heap.py --src-root`）

| 变体 | 内容 | 官方堆峰值 | 对上一行 | 说明 |
|---|---|---:|---:|---|
| ddb1548 | 基线 | 14,240,493 | — | 28.33% |
| V0 | 仅 B-3（毒化 setter + `--arena-poison`，毒化关） | **14,180,922** | **−59,571** | 毒化关时不改任何分配行为——这 −0.118 点**全是源码 +40 行引起的堆台阶位移**。±3,000 噪声带对改源码体量的刀不成立，只有「同代码减这一刀」的配对测量算数 |
| V1 | V0 + P_LABEL（块长 = 1 个标签块） | **14,171,931** | −8,991 | postasm 增量 18,450→**0**（原落不了洞的那次 RLX realloc 有洞可落），解析完成点 +9,459；台阶噪声量级，与「≈0」估计一致 |
| V4 | V1 + P_WRITE_TEMP | 无读数 | — | VM 自编译在 75e9 步帽耗尽（`halted=0`、无产物）。当时记为「疑似并发截断」，**判错**：B-7 复核（结果文档 §3.1）表明自编译步数由被编译源码的形状决定，V4 / 落地源码需 76.79e9 步 > 75e9 默认帽；与并发无关，也不是 P_WRITE_TEMP 的缺陷 |

**判定**：B-4/B-5 实测 ≈0，对照估计上限 −52,560 属「实测远低于估计」→ **按纪律不切 B-6**，先交只读诊断
（见 [`w41d-phase-arena-result.md`](w41d-phase-arena-result.md)）。两刀作为 Phase Arena 原语在真实对象上的
**验证切片**保留：结构锁 + VM 毒化开/关行为锁 + 自编译逐字节相同（`tests/w41d_phase_arena.py`）。

## 6. 待补测（不阻塞首刀）

1. 未归因 4.46M 的 Top-N（Type/SYM/字符串/分配器头），至少覆盖未归因的 90%。
2. `rlx_decide_pass` 时点的 `maxhole` 与 RLX 三表终态（V0 探针：`NRLX=1,220 / CAPRLX=2,048`；精确容量可省约一半）。
3. `PP` 宏串总量与 `#undef` 实际命中数（B-6 的池初值；B-6 未启动）。
4. ddb1548 旧基线布局下逐请求复核 §0 的 89,460 恒等式（V0 布局已复核为 2×18,450 + 1×13,140 = 50,040）。

## 7. 结论

- 首刀 **P_WRITE_TEMP + P_LABEL** 生命周期成立：`lt_at` 的最后读者是 `reloc_resolve(1)`，`chk/stream` 的最后
  读者是 `write_trv2`；两处 reset 点之后主流程无引用。
- `rec_block_end_keep`/FBLOCKS 留在 P_HIR_LONG，首刀不碰；token 段/AST/RECF 明确排除。
- `P_RLX`、`PP_OUT`、`PMACROS`、`SYM.FNS` 都是 realloc 增长，不进 bump；要做先改增长模型。
- B 轨首刀堆收益**实测 ≈0**（见 §5.1）；A-6 的可删面经调用图分类只有 **5 函数 / 406 行**、`eval_*` 全部共享，
  「−0.963 点」未实测（见 A 轨 `w41d-legacy-plan.md`）→ **≤28.00% 目前没有已证实的杠杆**，需裁决。
