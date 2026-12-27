# RFC 草案：lcc 式生命周期 Arena + 细粒度 slab/freearenas（G4 只读设计）

状态：**deferred（独立 RFC 草案；2026-12-27 G4-0 两轮实测 NO-GO——堆 −0.0862 点 / frag_gap −2.47% /
C2 +0.7276e9，T2.3 三项全不达标；实测与 A1 剖面见 [`g4-0-prototype-report.md`](g4-0-prototype-report.md)，
重启条件与前置清单见蓝图 §5「2026-12-27 状态更新」）**｜日期：2026-12-25（实测更新 12-27）｜来源线：W4.1d/W5.3 后内存治本立项材料
依据：A1 实测（`tmp/w52_probe/`：`frag_gap=5,284,602`、洞 4,489、≥99% 洞 <6,561 tryte；`tok_push` 占 brk 增长 52.0% / 31 次 grew 5,714,478 tryte；`pp_putc` 22.1% / 6 次 2,424,897 tryte）；`docs/arch/w41d-object-lifecycle.md`；`docs/arch/w41d-phase-arena-result.md`；`cc/arena.c/.h`；`cc/cc.c` 相关站点。

## 1. 输入特征与根因

- 官方堆峰值 14,296,383 tryte = 28.441%（S1.7，33% 硬停余 4.559 点 / 2.29M）；解析段决定几乎全部高水位。
- 5.28M 空闲洞中 98.99% <6,561 tryte；但 brk 上推主要来自大请求（无够大的整洞）：
  - `tok_push`：31 次 grew、合计 5,714,478 tryte（184,320/次 = 4096×45）；token 段被 `tok_release` 逐段 free，但释放后无法满足下一次 184,320 连续请求，且相对峰值的瞬时总线未下降；
  - `pp_putc`：6 次 grew、合计 2,424,897 tryte（`realloc` 2× 倍增的 4096 起点，旧块变洞/搬移，最终 PP_OUT ~1.45M 连续）；
  - `tok_push` + `pp_putc` = brk 增长 74.1%。
- 现有 `Arena`（`cc/arena.c/.h`）已有：块链 `chain`、当前块 `cur`、复用链 `spare`、`arena_mark/rewind/reset/compact`、毒化默认开（`arena_poison_mode=1`，显式关 `TRV_ARENA_POISON=0`/`--no-arena-poison`）、`ArenaSet` 的 persistent/scoped 两池。限制：
  - 仅整池 reset/rewind 回收，无单对象/slab 释放与复用（除整块 spare）；
  - 块按分配序链，非地址序，**没有相邻块合并**；
  - 大对象（token 段/PP_OUT）走 `malloc/realloc`，未进 Arena；`realloc` 增长被 w41d 生命周期表明确排除在 bump 池外；
  - 当前 `ArenaBlock` 头后对齐 data，请求大块时块容量即需要值，造成大洞才可复用。

## 2. 三组生命周期切分（P_LONG / P_FUNC / TEMP）

| 池组 | 生命周期/边界 | 归属对象（按现有生命周期表归并） | reset/回收口径 |
|---|---|---|---|
| **P_LONG** | 全 TU/编译进程 | `SYM.FNS` 符号表（chunk-vector 化后）、类型/类型节点（`CX.types` 已 arena）、intern 字符串/字符串段（`STRSEG/STRLEN`）、全局声明/初值、`OCC_TXT/LEN/K`、`FNRETS/FNEYS` 等跨 write 存活表 | 进程尾 `arena_set_destroy`/回收；mid-run 不 reset |
| **P_FUNC** | 单函数（parse→lower→emit） | 现有函数级 AST `ext_alloc`/`FN_EXT_CHUNK`（纳入统一 FUNC 池）；**目标：token 段 slab 与流式 PP 文本块**（见 §3，需配合逐函数流式）；函数级 HIR/临时节点 | 函数发射完成后 `arena_fn_end()` reset/回收复用；毒化开：重置区刷 0xDD；全局符号引用只能放 P_LONG |
| **TEMP / Phase** | 明确相位边界 | `P_LABEL`（`reloc_resolve(1)` 后 reset）、`P_WRITE_TEMP`（`write_trv2` 返回后 reset）、`P_RLX`（`assemble_all` 后）、`P_HIR_LONG`/`P_CONCAT_TEMP`（concat 后）、宏/诊断 scratch 等 | 沿用 `w41d-object-lifecycle.md` 的硬顺序；不把 realloc 增长对象硬塞进 bump |

**核心原则**：能跨函数存活的指针只放 P_LONG；P_FUNC 里的对象不得被 P_LONG 存储指针引用（否则 reset 悬垂，由毒化模式暴露）。

## 3. `tok_push` 与 `pp_putc` 的接口草图

### 3.1 Token slab 池（`tok_push`/`tok_at`/`tok_release`）

现状：`LEX.SEG[512]` 每段 `malloc(4096×sizeof(Token))=184,320`；`tok_push` 懒扩、`tok_release` 逐段 `free`。A1 实测 31 次 grown 5.71M；大请求无法复用碎片洞。

草案（不改 Token 45-tryte 布局；先做可回收 slab，再评估函数级窗口）：

```c
/* 进入 P_FUNC 或 P_TOKEN_TEMP；slab 比整段小，可命中 <6,561/中洞 */
#define TOK_SLAB_TOKS 729              /* 3^6，32,805 tryte/块；比 184,320 易落洞 */
typedef struct TokSlab { Token t[TOK_SLAB_TOKS]; } TokSlab;
/* slab 由 SlabPool 分配；LEX 保存 slab 索引而不是 malloc 指针 */
typedef struct LexState2 {
    TokSlab *slabs;                    /* slab 池当前页表（由 P_TOKEN_TEMP 管理） */
    int nslab, cap;
    /* 逻辑 token 下标 i: slab=i/TOK_SLAB_TOKS, off=i%TOK_SLAB_TOKS */
} LexState2;
/* 现有 tok_at 计算改为先取 slab 页再取 off；TOK_SAVE/RESTORE 仍只存整数下标，无指针悬垂 */
void tok_slab_get(LexState2*, int token_idx);
void tok_slab_put_range(LexState2*, int up_to);  /* tok_release 的替代：把前缀 slab 退回 pool */
```
- 若希望保留 `TOK_SEG_SIZE=4096` 的测试/锁口径：可用 6 个 729-slab 组成一个逻辑段映射，或把 `TOK_SEG_SIZE` 改 729 作为一次显式锁变更（`selfhost_std_lock`/`w51` 锁同步、附旧/新读数）。**需单独 RFC 决定**，不在本草案直接改常量。
- 目标收益机制：每次请求由 184,320 降为 ≤32,805（可落入 6,561–19,682/更大洞或复用链），`tok_release` 归还 slab 到 pool 复用链（不归还 libc），`freearenas` 合并相邻空闲页；可把 31 次大 grew 转为有限页增长。**收益未实测，须按配对变体验收。**

### 3.2 预处理输出 sink（`pp_putc`）

现状：`pp_putc(char **out,int *n,int *cap,char c)` 用 `realloc` 倍增；大量局部 `sub/exp/body` 也用它；最终 `PP.PP_OUT` 在 `main` 拼接后释放。`realloc` 旧块 → 洞、峰值期双份。

草案：引入固定 slab 的可链式 sink（无 `realloc`，无倍增浪费；内容接口保持按字节追加）：

```c
#define PP_SLAB_BYTES 2187            /* 3^7，小到易填中洞；可由实测调 */
typedef struct PpSlab { struct PpSlab *next; int u; char b[PP_SLAB_BYTES]; } PpSlab;
typedef struct PpSink { PpSlab *head, *tail; int len; Arena *pool; } PpSink;
void pp_sink_init(PpSink*, Arena*);
void pp_putc(PpSink*, char c);         /* 当前 slab 满则向 pool 取新块；不 realloc */
void pp_sink_concat_into(PpSink*, char *dst); /* 最终一次性拷贝到精确大小缓冲 */
void pp_sink_release(PpSink*);         /* slab 归还 pool（或 FUNCTION 结束整池 reset） */
```
- **阶段 1（低风险，不要求流式）**：保留 `pp_file` 返回连续 `char*` 的现状，但内部用 `PpSink` 收集，最后一次按精确 `len` 分配并拷贝；消除 `realloc` 倍增造成的旧块洞与搬移峰值（当前 2.42M brk 增长可对照实测）。局部 `sub/exp/body` 也统一 sink/池。
- **阶段 2（真正 P_FUNC）**：改为 `PpSink` 链直接交给 lexer 消费（pull/chunk 模式），消费完的 slab 归还 P_FUNC 池或立即复用；不再造 1.45M 连续 PP_OUT；需与逐函数流式 parser/lexer 接口联动（W5.5/SPLIT-CC 前置），单独 RFC。
- 约束：`pp_putc` 调用点约数十处且分散在多函数，先加兼容宏/薄包装保留签名或统一替换；`PP` 结构体字段 `PP_OUT/out_n/PP_CAP` 在 `trv` 输出与测试中出现，需逐点迁移；产物字节必须 `diffid` 0、`cpp_*`/C golden 全同；诊断文本零变化。

## 4. `freearenas` 回收链 + 相邻块合并（可行性评估）

lcc（Hanson 1988）式思想：大块 arena 分配 + 池级回收链 + 统一释放（`freearenas`）；在 C 中可用「页 + 固定 slab + 位图/空闲链」实现，无需逐对象 malloc。可行性：

- **现有 `Arena` 可扩展**：`chain`/`spare` 已有整块复用，但没有按 slab 释放和按地址合并。建议新增 **SlabPool 层**（不推翻 `Arena`）：
  - `page = malloc(PAGE_BYTES)` 连续页，切成 N 个等长 slab；页连续保证 slab 地址相邻；
  - `slab_put` 释放后按页内位图/空闲链回收；`slab_reclaim(keep)` 是一页页归还（freearenas 等价）：整页空闲则**合并**（相邻空闲页从页链摘除并合为一页/还给页级 free-list）；页内相邻 slab 空闲可合为一个更大空闲段，供较大 slab class 复用；
  - 支持 2–3 个 slab 尺寸类（如 729/2,187 tryte 及对齐元数据），避免大请求退化为单页独占；
  - 页/块统一在 `Arena` 所有者中，`arena_check` 扩展或新增 `slab_pool_check`（空链/计数/无重复释放）。
- **安全/规范**：
  - 不新增 `fixed_char_buf`（全部 `void*`/typed arrays/size_t；不用 `char x[N]` 静态/局部缓冲）；不新增 `raw_ptr_cast`（`BASE-A2`）；不使用 `& | ^`（标准锁 E；用算术/比较/`%`）；
  - 毒化：`slab_put` 在 poison on 时只刷实际用过的字节；整页归还前刷/校验；不可回到「刷块尾」的 DEF-W41D-PA-02 9× 开销；验收含毒化开/关比 ≤1.25×；
  - `stage_sources`/C23 子集/`selfhost_std_lock` L 检查（固定表、行数、账本）需同步。
- **收益/限制**：
  - 直接目标：降低 `tok_push`/`pp_putc` 大请求的 brk 增长与 5.28M 洞碎片；`freearenas` 合并让 hole 变大供大块使用；
  - 不保证降到 28% 以下；按纪律 **不做 28.00% 微调**，以 33% 硬停和配对实测为准；RSS/堆峰值可能因 +源码行数引入步数/堆台阶（参考 W4.1d：+40 行即造成 ~59K 堆位移）→ 必须变体树配对测量（同源改动的净差），不能拿绝对值横比；
  - **C2 代价**：新增源码会被 guest 自编译，增加 C2 步数（当前 63.83e9，距 70e9 仅 6.17e9；每 +1 行约 +4.7e6 步量级，需控制行数并把 C2 归因/上限纳入验收）；这是 G4 必须排到 C2 归因之后/并行的原因。

## 5. 分阶段路线（独立 RFC，非 W5.3 收口内）

1. **G4-0 只读原型/测量**：在 scratch 变体树（不改主线）实现 SlabPool + token slab/PP sink 阶段 1，测 `selfhost_heap`（配对同源）、`w41_streaming_memory`（eager 口径不变）、A1 剖面（洞/大请求站点）、`C2` 步数增量、`diffid` 0；出 go/no-go。
2. **G4-1 Token slab 池**：替换 `tok_push/tok_release` 的 malloc/free，保持 `Token` 布局与外部行为；保留旧 `TOK_SEG_SIZE` 测试口径或按 RFC 变更锁；加结构/毒化锁。
3. **G4-2 PP sink 阶段 1**：`pp_putc` 消除 realloc 倍增（最终精确拷贝）；覆盖局部 buffer；保留 `PP.PP_OUT` 兼容接口直到阶段 2。
4. **G4-3 逐函数流式 + P_FUNC**：lexer/pp 按函数块消费、函数发射后 reset；P_LONG 承接全局声明/符号/类型；需与 SPLIT-CC/流式路线排序（用户按 G1 结果拍板）。
5. **G4-4 freearenas/合并 + 池级 `compact`**：整页归还/相邻合并/词法锁与账本；仅在前三步证明收益后落地。

## 6. 验收矩阵（提案，供拍板）

- 行为：`diffid` 输入/接受/目标/链接/ASan 全同；`hir_dual`、`cpp_ir_dual`、`w53_hir_oracle`、`cpp_cport_*` 全绿；C2 自编译产物逐字节相同；
- 堆/内存：配对变体 `selfhost_heap` 不升（目标下降）、`w41_streaming_memory` E 与峰值通过、`arena_unit`/`w41d_phase_arena` 毒化开/关通过、`a1_block_profile`/`heap_phase_probe` 记录 `frag_gap`/洞数/大请求 grew 变化；
- 锁/规范：`selfhost_std_lock`（C23 子集、行数、账本）、`unsafe_block_lock`（不加 fixed_char_buf/raw_cast，不抬 353）、`BASE-A2` ≤333 或另批批准收紧、C2 ≤70e9、堆 ≤33%；
- 回归：`cpp_lower` 退役不混入本 RFC；如同时推进需各自独立 RFC/commit。

## 7. 未决问题（待用户拍板）

1. 是否将 `tok_push`/`pp_putc` 作为独立 RFC 的第一批（G4-1/G4-2）并在 SPLIT-CC 前/并行启动？
2. 是否接受 P_FUNC 需要逐函数流式/parser 改动（G4-3）作为第三阶段，而非仅靠 slab 池就宣称"函数级"？
3. `TOK_SEG_SIZE` 4096→729 锁变更与 `w41_streaming_memory` eager 口径是否允许纳入设计（否则 token slab 以逻辑段映射实现，复杂度上升）？
4. 收益目标：按「配对不升 + 记录洞/大请求变化」，还是设定具体峰值目标（例如 ≤27.5%）？本 RFC 草案不预设未经实测的收益数字。
