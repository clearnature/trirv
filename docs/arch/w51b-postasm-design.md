# W5.1b-2 postasm 内存治理设计（2026-12-22，只读设计稿）

状态：**只读设计，未实现**。输入：[`w51b-postasm-other-breakdown.md`](w51b-postasm-other-breakdown.md)
（126 站全覆盖、untagged=0）、[`w5.1b-postasm-inventory.md`](w5.1b-postasm-inventory.md)、
[`w5-merge-wall-measurement.md`](w5-merge-wall-measurement.md)。基线 `cc/cc.c` 21,880 行 / sha16
`9aaa59760007124b`；variant377（376,983 token / 1,528,169 B）实测。

## 1. 目标与缺口（实测口径）

| 相位 | brk delta | 占 50,266,112 | 说明 |
|---|---:|---:|---|
| parse / lower | 19,655,253 | 39.10% | 当前最低峰；parse 到 lower 不增长 |
| concat | 21,201,318 | 42.18% | `rec_concat_blocks` 新分配 459 个 6,579 洞前的整程序视图 |
| **postasm** | **23,269,860** | **46.29%** | `pg_alloc` 437×6,579 时最高；之后 release 不回退 brk |

- 目标 ≤40% = **20,106,445**：需从峰值降 **3,163,415**（6.29 点），相对 parse/lower 仅剩 **451,192** 余量。
- 用户允许的退路 ≤44% = **22,117,089**：需降 **1,152,771**（2.29 点）；本设计目标仍按 ≤40%，
  若实测不足再按裁决条件记录 ≤44% 的理由。
- 关键限制：`REC_SLAB` / `PG_SLOTS` / `LT_SLOTS` / `PG_MAXC` = 729 由 W4.1 锁与
  `selfhost_std_lock` 钉住；不修改这些常量（不重开 W4.1 设计）。

## 2. 选定的靶子（按收益/风险排序）

### T1 预处理宏状态在解析前释放（早释放，预计 ~0.93M）

- 依据：未列活块中 `PP` = **932,130**（`pp_putc` L699 宏体 184×4,122=758,448 +
  `PP.PMACROS` 数组 165,906 + `pp_strdup` 7,776；宏在 `pp_file` 阶段全部产生）。
- 改动：全部文件预处理的 `bufs` 拼成 `src` 之后、`lex(src)`/`parse_program()` 之前，
  释放 `PP.PMACROS[i].name/body/params`、`PP.PMACROS`，复位 `PP` 计数/字段；不改变
  预处理输出字节与诊断文本（诊断所需已进入 `src`）。
- 机制：释放发生在 parse 之前，连续宏块归还空闲表，lexer/AST 分配可复用；
  估计压低 parse/lower 高水位 **0.8–0.93M**（按实际复用率验收）。

### T2 TVO 导入行缓冲与 `FBLOCKS` 表在拼接前释放（预计 ~0.87M 可用洞）

- 依据：TVO 导入组 **725,715**（`tvo_relabel` 430,686 + `tvo_import` `src_line` 195,264 +
  `LINK.TVO_OUT` 指针表 73,746 + 其余 26,019）+ `CG.FBLOCKS` 数组 147,474。
- 改动：在 `main` 的 `for(i<NTVO) out_emit_line(LINK.TVO_OUT[i])` 循环结束（所有导入行
  已转成记录）后、`rec_concat_blocks()` 之前：
  1. 释放 `LINK.TVO_OUT[i]` 与 `LINK.TVO_OUT`，清零 `NTVO=0`（TRVO 导出路径不进此段/或保留）；
  2. `rec_block_append_fblocks` 已把 FBLOCKS 搬入 BLOCKS 后，释放 `CG.FBLOCKS` 数组并置 NULL。
- 机制：这两组分配产生于拼接之前，释放出连续大块（TVO 行 5,301 个 + 单块 `src_line` 数组等），
  `rec_concat_blocks` 的 459 个 6,579 请求可优先复用；预计减少 concat 增量 **0.4–0.87M**。
  必须确认 TRV2 路径与 `--trvo` 导出路径互斥后生效；不改变任何记录内容。

### T3 记录 slab 在最终编码时逐片释放，并让 `prog` 按块懒分配（核心，预计 ~2.07M）

- 依据：已列 `RECF_SLABS` 3,023,910（459×6,579）与 `prog` 2,875,032（437×6,579）在
  `pg_alloc` 处同时全额驻留；postasm 增量 +2,068,542 主要来自 `pg_alloc` 一次性分配全部
  437 块（`RECF_SLAB` 与 `PG_SLOTS` 的块大小恰同为 729 槽 = 6,579 tryte）。
- 改动：
  1. `pg_alloc` 改为增量语义：不再每次 `free` 全部旧块；当 `need>PG_N` 时逐块
     `calloc(PG_SLOTS)` 追加（保留现有 `need>PG_MAXC` 上限与安全检查；`pg_zero` 仅在外层
     重跑复用旧槽时清零）。`assemble_all` 在最终编码循环按需确保 `idx+1` 所在块已分配。
  2. 最终编码循环（`ASM.ASM_FINAL` 且布局已 settled、`ASM.RELAX_HIT==0` 的编码轮）每处理
     完一条记录，若 `i%REC_SLAB == REC_SLAB-1`，调用显式释放助手归还
     `CG.RECF_SLABS[i/REC_SLAB]` 并置 NULL；`rec_view_free` 跳过 NULL。
  3. 释放的 6,579 块立即成为 `pg_alloc` 下一次追加的可用洞；459 片 ≥ 437 块，理论上
     `prog` 不再顶高 brk（首块可先用 T1/T2 产生的洞或 1 次分配）。
- 安全前提：`rlx_decide_pass` 在同一布局/标签表上已判定并清零 `RELAX_HIT` 后才进入编码；
  编码轮若再次出现 `RELAX_HIT` 会导致已归还记录不可重读——实现时必须把该条件变成
  硬断言/回退路径（若编码轮产生新标记则不得提前释放；或在释放前确认无标记），并在
  全量/变体上验证不会触发；不能以「通常不会」代替检查。
- 锁影响：`CG.RECF_SLABS[` 只许在 L14 名单函数内出现；若新增 `rec_view_drop` 助手，需
  同笔更新 `tests/selfhost_std_lock.py` 的 `RECF_VIEW_OWNERS` 并加结构红自证；`PG_BLK`
  的访问仍在 `pg_alloc`/`pg_zero` 体内，不改 W4.1 常量。

### T4 兜底（仅在 T1–T3 实测仍差于 40% 时启用，预计合计 ≤0.77M）

- `LT_N[1]` 上轮标签表 40×13,140=**525,600**：定点收敛且编码不再需要 `prev_label` 时释放
  表 1，并把 `LT_N[1]=0`（涉及 `LT_BLK/LT_N`，需扩展 L15 owner 表并锁自证）。
- 未定义引用表（`PEND_UNDEF_NAME/FN` 数组 73,764 + 名字串 170,676=**244,440**）：完成
  undefined 检查、进入 `_start` 前释放（不影响产物）。
- 备选不先做：`type_to_string` 1.08M、AST 根 1.51M、函数签名数组 1.99M 分布在大量
  小/散块（多数 <6.5k），对 6,579 的 `prog` 请求复用率不确定且释放/引用风险高，留待
  T1–T3 结果再评估，不在本批一次清空。

## 3. 预估（实现前上界/中位，均须实测校正）

| 项 | 估计降幅（tryte） | 作用点 |
|---|---:|---|
| T1（PP 早释放） | 0.80–0.93M | parse/lower 高水位 |
| T2（TVO+FBLOCKS 早释放） | 0.40–0.87M | concat 增量 |
| T3（记录 slab 回收 + prog 懒分配） | ~2.07M | postasm 增量 |
| **合计** | **3.27–3.87M** | 目标需 3.16M；预计峰值 **~19.4–19.7M = 38.6–39.2%** |

- 若 T3 只回收部分（例如首块/跨轮安全闸导致少量顶高），T1+T2 仍使 concat 峰值约
  19.5–19.9M；若综合实测仍 >40% 且 T4 后仍 >40%，按用户裁决记录「不可达」证据并采用
  ≤44% 调整目标；不得未经实测宣称达到。

## 4. RFC / 契约判断

- **不需要新 RFC**：不改 HIR 1 文本/节点/字段、不改 `cc/hir.c` 校验、不改对象/函数 ABI、
  不改 TRVO/TRV2 产物格式、不改 W4.1 块常量；只改 `cc/cc.c` 内部释放时点、记录视图块回收
  与 `pg` 追加策略。若实施暴露需动 HIR/ABI/跨模块契约 → 停下按 RFC 流程另报。
- 不改 `abi/abi.json`、不改 `cc/hir.h`/`cc/hir.c`、不引入外部依赖。

## 5. W5.1b-3 实施与验收顺序

1. 先写可复现结构/行为锁（如 `tests/w51b_postasm_reclaim.py`）：检查 PP 释放点、TVO/FBLOCKS
   释放点、slab 回收助手/调用点、`--red` 注入；同步 `selfhost_std_lock` L14/L15 owner/红自证。
2. 依次落 T1 → T2 → T3（每步编译自测 + 小输入字节一致；再跑 `heap_phase_probe`/`selfhost_heap`
   对 variant377 同一输入，记录 parse/lower/concat/postasm 四相位 brk 与 freesum）。
3. 若仍差于 40%，再按 T4 逐项加；每次加后复测。最终记录目标（≤40% 或调整 ≤44%）与依据。
4. 必过门：`selfhost_heap`（17/0，且 variant377 ≤40% 或已记录 ≤44%）、`w41_streaming_memory`
   （17/0 + `--red`）、`selfhost_std_lock`、`diffid` 52/52+4/4 ASan0、L3 固定点、`selfhost_build`、
   相关 heap/字节锁；`cc/cc.c` 自编译产物与旧版逐字节一致；不改 `cc.c` 语法子集约束。
5. 停止/上报条件：实现需改 HIR/ABI/产物格式；记录回收在 `RELAX_HIT` 重入下不可安全判定；
   T1–T4 实测仍无法 ≤44%；或任何门禁回归。
