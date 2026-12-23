# TriRV 内存表统一视图登记（Day1–2 只读盘点，2026-12-24）

状态：**只读盘点；不改 `cc/cc.c`**。范围：`cc/cc.c` 自编译（C 前端 + HIR + 汇编 + TRV2 写出）
的常驻内存表、生命周期阶段、T_peak 同时 live 贡献、碎片空洞窗口。**统一视图 ≠ 统一物理 arena**：
按生命周期分阶段读（lex/parse → hir/lower → postasm → writer），不把表塞进单一 arena。

## 0. 基线固定（已核实，修正一处）

| 项 | 哈希 / 值 | 备注 |
|---|---|---|
| **W4.1b 代码落点** | **`ffc3be3`**（初版 `4774957`） | **不是 `f4f62d7`**；`f4f62d7` 是 W4.1b 全量收口文档/账本提交 |
| W4.1b 全量收口文档 | `f4f62d7`（296/296 PASS，1085.6 s） | `ffc3be3` 后仅文档/账本（Day1 c7c9027 再补正） |
| W4.1c-1 | `caa4442` | OFF_CHK32 + 标签哈希 0.75；heap 14,803,911=29.45% |
| **当前 HEAD（W4.1c-2/3）** | **`ddb1548`**（已推 `origin/cpp-frontend`） | atom 名块池 + 3-tryte base-243 索引 |
| 当前源码 | 22,558 行 / 1,225,745 B / sha16 `dc706e54ffc2dacb` | W4.1c-4 试验已按统一视图裁决撤回，未落盘 |
| 当前 heap | **14,240,493 / 50,266,112 = 28.33%**（`--tag w41c23`） | 距 ≤28% 还差 165,982 tryte / 0.33 点 |
| 隔离全量 @ddb1548 | **298/298 PASS，2782.6 s**（`tmp/w24/s31_w41c23_full.log`） | 并发压测下 W4.1 首跑 TIMEOUT 串行重试 548.98s PASS；末表 TIMEOUT 0 |
| 相位探针 | `--tag w41c23`，`tmp/w24/s31_w41c23_phase.log` | 下表 T_peak 口径 |
| 标签哈希 0.75 isolated 对照 | 0.7 变体 `tmp/s29_label07_probe`，`--tag w41c_lh07`：**14,232,303 = 28.3%** | 当前 0.75 为 14,240,493 → 0.75 峰值 **+8,190 tryte / +0.016 点（负收益 −8,190 / −0.016 点）**；live 省 294,912 未转为峰值收益 |

## 1. 相位读数与 T_peak 同时 live（不是独立峰值相加）

| 相位 | brk（绝对） | 占用（brk−base） | freesum | 估算 live=占用−freesum | maxhole | 说明 |
|---|---:|---:|---:|---:|---:|---|
| parse | 30,927,079 | 14,149,863 | 1,079,289 | 13,070,574 | 284,346 | 源串+token 段+正在建表；brk 高水位起点 |
| lower / concat | 30,927,079 | 14,149,863 | 5,410,926 / 6,295,995 | 8,738,937 / 7,853,868 | 471,528 / 484,686 | 源/token 已释放；大空洞≠低 brk |
| postasm（相位峰值） | 30,990,259 | **14,213,043** | 5,235,390 | **8,977,653** | **125,001** | 距 concat +63,180；大空洞已被 PG/标签表吃掉 |
| end | 30,990,259 | 14,213,043 | 5,474,556 | 8,738,487 | 132,741 | OFF_CHK32 后 `chk` 83,538 不再顶高 |
| **官方 selfhost_heap** | — | **14,240,493 = 28.33%** | — | — | — | 与相位探针 +27,450 仪器/路径差，同百分比 |

**核心事实**：T_peak postasm 的 live 仅 ~8.98M，但高水位 14.213M——**high_water − live =
~5.24M 是空洞/历史高水位差**，正是 W4.1b `REC_SLABS` 提前释放反升 30.08% 的机理；不能用点相加。

**Node/AST 扫描口径**：`\bNode\s*\*` 在 `cc/cc.c`（22,558 行版本）命中 **473 行 / 482 处**。AST 节点不单列为常驻大表：按函数构建、HIR 下降/流式释放，`EXT_POOL`/AST 主体在 postasm T_peak 前已释放；不要把 473 行指针引用误当同时 live 表项。

## 2. 内存表登记（生命周期 × 分配/释放 × 增长 × T_peak 同时 live）

| # | 表/字段 | 生命周期阶段 | 分配点/策略 | 释放点 | 增长/块 | 当前量（W4.1c-2/3） | T_peak 同时 live 贡献 | 空洞窗口/备注 |
|---:|---|---|---|---|---|---:|---:|---|
| 1 | `LEX.SEG` token 段 | lex/parse | `tok_push` malloc 4096×45=184,320/段 | `tok_release`/parse 尾 | 固定段 4096；max512 | `NTOK`~?；`seg_live_peak=2` | **0**（T_peak 前已释放） | parse 峰值 368,640；W5.1 已落地，W4.1c-4 token 非 T_peak 主因 |
| 2 | 源/PP 缓冲 | lex/parse 前 | `pp_readfile`/`main` 拼接（1,225,747） | parse 返回后 `free(src)`；PP T1 预释放 | 整块 | 释放后 0 | **0** | parse 早期峰值源+PP；W5.1b T1 已解 |
| 3 | `CG.RAW_TXT` | parse/lower | `raw_add` GROW | `cg_out_release`/rec_reset | 倍增指针表 | selfcompile `NRAW=0` | 0 | 非自举热点 |
| 4 | `EXT_POOL` / AST EXT | parse/hir | `SYM.EXT_POOL` 分配，AST 节点 | `ast_release`/函数下降结束 | 按节点 | live=peak 135,990 | **135,990** | 同时 live；AST 主体按函数流式释放 |
| 5 | `TypeCtx` Arena | parse/hir 全程 | `type_ctx_new(NULL)` persistent/scratch Arena | 当前无 `type_ctx_free` 调用（只读变体早释放实测 −46,611） | Arena 块（默认 38,880） | 早释放差 46,611 | ~46,000（≤差量） | 非峰值主因；不并入统一物理 arena |
| 6 | `CG.ATOM_H` | parse/hir | `atom_rehash` 块 729×9=6,561 | **concat 前 `atom_hash_clear()`** | cap 6561→…→33,211（1.5×/0.8） | cap 33,211；concat 后 0 | **0**（T_peak 前已释放） | 解析/下降期 live 298,899；释放洞供拼接 |
| 7 | `CG.ATOM_NAME` 索引 | parse/hir → postasm | `atom_name_grow` 块 729×3=2,187 | `atom_table_free`（encode 后） | 固定块 729 | cap 26,973×3=80,919 | **80,919** | 9-tryte 指针→3-tryte base-243 已省 161,838 |
| 8 | `CG.ATOM_TXT` 名块池 | parse/hir → postasm | `atom_name_add` malloc 8192/块 | `atom_table_free` | 固定 8192 字符块 | ~28 块（≈229k，块数待扩展探针） | **~229,000（估）** | 替代 26k×strdup；块尾 padding 小空洞 |
| 9 | `LT_BLK[0/1]` 标签表 | 汇编计数/编码 | `lt_at` malloc 729×18=13,122/块 | 进程尾/未提前释放 | 固定 729；max243 块 | 各32块=419,904 | **839,808**（两张表） | 13,122 级块填洞；表1快照仍在 live |
| 10 | `LBL_H` / `PL_H` | 汇编计数/编码 | `lh_build` 243槽×9=2,187/块 | `PL_H` settle 后清；LBL_H 进程尾 | 负载 0.75，cap 32,768→ | `LBL_H cap32768`；`PL_H` 0 | **294,912**（LBL_H）；计数期双表 589,824 | 0.75 阈值省 294,912 live；**isolated 峰值实测为负收益 +8,190（见 §4）** |
| 11 | `LBL_SEQ_FN/ATOM` | parse/hir | `lblseq_grow` 729×9×2=13,122/块 | concat 前数组释放 | 固定729 | lower 21,870 slots；concat 0 | **0**（T_peak 前已释放） | 早释放减少拼接竞争 |
| 12 | `FBLOCKS` 函数记录块 | parse/hir | `rec_block_end_keep` malloc nrec×9 | concat 逐块拷完即 free | 精确 nrec（无增长） | 1,112 块，307,786 条≈2.77M | **0**（concat 已消费释放） | lower 同时 live ~2.77M；strdup 等洞 |
| 13 | `REC_SLABS` 当前流（14块） | parse/hir | `rec_push` GROW + malloc 729×9 | concat 替换/释放 | 固定 6,561/块 | 14 块≈92k | 0 | 流式复用，不占 T_peak |
| 14 | `RECF_SLABS` 视图 | concat → encode | `rec_view_slab` malloc 729×9=6,561/片 | 编码逐片 `rec_view_drop_step` + `rec_view_free` | 固定 729；423 片 | 423 片≈2.78M（concat） | 尾部残片≈6.6k | T3 逐片回收；postasm 不是全量 2.78M |
| 15 | `BLOCKS`/块表 | concat | `rec_block_append` realloc | concat/`cg_out_release` | 2× | ~1,112 RecBlock | 0 | 小 |
| 16 | `PG_BLK`（prog） | postasm 写出前 | `pg_alloc` 逐块 calloc 729×9=6,561 | 进程尾（write 后） | 固定729；max729块 | **408 块**（`pg=408`） | **≈2,684,232**（含块头） | 最大 postasm 同时 live；峰值从 concat 14.15M 顶到 14.21M 的主因之一 |
| 17 | `write_trv2 chk` | end 写出 | `malloc(sizeof(long long)*(n/OFF_CHK+2))`，OFF_CHK32 | 函数内 free | 检查点 n/32 | 请求≈83,538 | 0 | T_peak 后分配；fix 后不顶 brk（W4.1c-1） |
| 18 | `OCC_TXT/LEN/K` | parse → assembly | `strings_collect` GROW 3 数组，cap 4096×9 | 进程尾（OCC_K 仍被汇编读） | 指数增长（64→…→4096） | NOCC 3,106 / cap4,096→110,592 | **110,592** | 容量 slack≈26.8k；非主项 |
| 19 | `STRSEG` / `STRLEN` | parse → writer | `strings_layout` 逐串 malloc+数组 GROW | 进程尾 | 倍增，cap≈4096 | NSTR 3,630；数组≈73.7k + 串体 | **~74k + 串体** | 同时 live；串小分配块头多（~3.6k 串） |
| 20 | `FNRETS/FNVARGS/FNEYS/FNRET_ADT` | parse → postasm | `fnret_add` GROW 四数组 | 进程尾 | 2×（约2048 cap） | 1,108 项 ×4×9≈约73.7k cap | **~74k（估）** | 容量 slack≈34k；小项 |
| 21 | `SYM.EXT_POOL`/符号表容器 | parse → postasm | GROW/EXT 池 | 部分释放/尾 | 倍增 | ext135,990；glob106/fn1112 | **~136k+符号表** | 未细分到 Type/SYM 字段（扩展探针补） |
| 22 | `LINK.TVO_OUT/PEND_UNDEF/ALIAS` | parse/link | tvo_import/GROW | concat 前释放 TVO 数组；PEND 释放 | 2× | 0（析构前） | 0 | W5.1b T2 已释放 |
| 23 | 分配器空闲块/碎片 | 全程 | `cc/libc.c` 首次适配+合并；块头 18/块 | free 合并/入链 | — | freesum 5.24M；maxhole125,001 | — | **frag_gap≈5.24M**；大请求 `rec_block_end_keep` 73,746 曾 `margin -3,132` 顶高 |

- **T_peak 同时 live 已知小计**（§2 明确值相加，不含未列 ~4.6M）：PG 2,684,232 + 标签表 839,808 +
  LBL_H 294,912 + atom 索引/池 ~310k + OCC 110,592 + EXT 135,990 + STR/FNRET ~148k ≈ **4.52M**；
  live 总量 ~8.98M，**未细分 ~4.46M**（Type/字符串/符号/名称/分配器头等）待 §5 探针扩展填列。
- **未单列/待细化字段**：`TypeCtx` held、`ATOM_TXT` 块数、`FNRET*` 容量、`STRSEG` 串体字数、
  `SYM`/`Type` 常驻、分配器块头；不是不存在，是当前 CNT 未输出，不能把「未列」当 0。

## 3. 空洞窗口与 W4.1b 反例（为什么点相加不可靠）

- parse 高水位 14,149,863；lower 释放源/token/AST 后 freesum 从 1.08M 升到 5.41M（maxhole 471k），
  但 **brk 不回退**；concat 又释放 FBLOCKS、当前流换成 RECF，freesum 6.30M/maxhole 484,686。
- postasm 分配 PG 408 块 + 标签表 + LBL_H 后 maxhole 降到 **125,001**；`rec_block_end_keep` 73,728
  请求因当时洞不足（margin −3,132）直接推进 brk +73,746（大请求站点表）；**释放更早/更晚不单调**。
- W4.1b 实证：concat 开头先释放 `CG.REC_SLABS` 空块 → 峰值 15,118,155=30.08%（反升）；
  拼接前 `atom_hash_clear()` → 最终 14,984,109=29.81%。**同一释放操作，时机不同符号相反**。

## 4. 机会清单/已落地/第 6 行 legacy 同台比较

> 已落地项按实测入账；**标签哈希 0.75 单独实测（对照 0.7 变体 `tmp/s29_label07_probe`，`--tag w41c_lh07`）**：14,232,303 = 28.3%；当前 0.75 为 14,240,493 → 0.75 相对 0.7 峰值 **+8,190 tryte / +0.016 点（收益 −8,190 / −0.016 点）**。
> 先前 Day1 估算「1.76–1.96 点」是 **W4.1c-2/3 落地前**的静态外推，已被实测替换，不可再当现值。

| # | 项 | 状态 | 实测/预估释放 | 对 ≤28% 的贡献 | 关键约束/备注 |
|---:|---|---|---:|---|---|
| 1 | W4.1c-1：OFF_CHK32 + 标签哈希0.75 | **已落地 caa4442** | **180,225 tryte / 0.359 点**（合计；OFF_CHK32 ≈ **188,415 / 0.375 点**；标签哈希 0.75 单独 = **−8,190 / −0.016 点**） | 29.81→29.45% | 标签哈希 live 省 294,912 但峰值负收益；W4.1c-1 实测收益来自 OFF_CHK32 |
| 2 | W4.1c-2/3：atom 名块池 + 3-tryte 索引 | **已落地 ddb1548** | **563,418 tryte / 1.121 点** | 29.45→**28.33%** | 红锁5/0；分母2420→2423；diffid0、L3 PASS |
| 3 | token 段备选 0.18 | **未实测/未做** | 估 0（T_peak postasm）；parse 段最多~0.1-0.2 | 对 T_peak 不能补 0.33 | W5.1 已判「段更细总量不变不可行」；token T_peak=0；**非主项/非充分** |
| 4 | W4.1c-4 哈希槽 3-tryte 压缩（本轮盘点发现） | **未落地（试验已撤回）** | 估 atom H 199,266 + LBL_H/PL_H 196,608~393,216 live | 可能补 0.33~0.8 | 未实现/测试前不可当方案；W4.1c 已暂停 |
| 5 | W4.1d Phase Arena / trace 离线重放 | 设计（本页 §5） | 不直接释放；用于找 0.33 点可回收顺序 | 无直接点 | 重放器实现在 W4.1c 后；不造统一物理 arena |
| **6** | **legacy 删除（Phase 2/3 存根变体）** | **Day1 评估：不单独执行** | **484,236 tryte / 0.963 点**（29.81→28.85%） | 可过 28% 线 | **0.96 > 0.32+0.36+0.18=0.86**；被 13 边界/双轨 oracle/parser 重写阻断；**留 W5.3/Phase2 后，不标死为不做** |

**合计（已落地 #1+#2）**：180,225+563,418=**743,643 tryte / 1.480 点**（32.44→28.33% 中 W4.1b
2.63 点 + W4.1c 1.48 点）；距 ≤28% 还差 **165,982 / 0.33 点**。**不含 token 的主项 1.48 点不能达
≤28%（28.33%）**；加 token 估 0.18 仍理论 28.15%（未实测，T_peak=0），**token 非充分**；标签 0.75 isolated 为 −8,190/−0.016 点；W4.1c-4/legacy/W4.1d 需三选一。

## 5. 下一步（待用户裁决后实施；Day1–2 只读）

- 五表是否强耦合：**强耦合（碎片/高水位主导）**——T_peak live 仅8.98M vs 高水位14.21M，
  PG+标签表+atom pool 同时 live 约4.5M，其余在历史高水位/自由链；释放时机决定回收效果。
- W4.1c 不含 token 是否达 ≤28%：**不能**（已落地1.48点→28.33%；需0.33点，而 token 估0.18且
  T_peak=0）；标签哈希 0.75 isolated 实测为 **−8,190 tryte / −0.016 点（负收益）**，进一步确认不达。
- 二选一建议：**优先 W4.1d Phase Arena/离线重放器**寻找不触碰语义的0.33点（postasm 73.7k 顶高
  可证碎片可回收），**硬卡 28.00%**；legacy 0.963 保留为 W5.3 清理批保险，不作 W5.2 前置
  （13边界/双轨 oracle/parser 重写与 diffid 冻结）。若 W4.1d 仍不足，再按用户裁决启用 legacy
  保险或 W5.2 分片（≤30 行/片，每片 heap 实测）。
