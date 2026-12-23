# heap_phase_probe「阶段 × 路径 × 表」三元组与轻量 trace / 离线重放器设计（2026-12-24，只读设计）

状态：**Day1–2 只读设计；不改 `tools/heap_phase_probe.py`、不影响产线 `cc/cc.c`**。
配套：[`memory-table-registry.md`](memory-table-registry.md)。实现排在 W4.1c 之后（独立 W4.1d）。

## 一、概念定盘：Phase Arena（按生命周期分阶段，不是统一物理 arena）

- **统一视图 ≠ 统一物理 arena**：把 lex/parse、hir/lower、postasm、writer 的表塞进一个物理 arena
  会制造新的跨阶段碎片；正确模型是 **按生命周期的 Phase Arena** 记录、按阶段分析，不合并物理分配。
- **核心量是三元素**：`live_bytes`（当前活字节）、`high_water_bytes`（brk 高水位/历史峰值）、
  `frag_gap = high_water_bytes - live_bytes`。W4.1b 实证 `REC_SLABS` 提前释放反升 30.08%、
  `atom_hash_clear` 拼接前释放降到 29.81%——同为释放，符号相反，说明 **live 与 high water 分离**。
- **纸面模型给不出 ±10%**：W4.1c 机会不能靠静态相加判组合；必须先拿 **alloc/realloc/free 时间线
  trace**，用 **离线 Python 重放器**在已验证的分配器模型上回演不同 W4.1c 组合/顺序。

## 二、维度与采集口径

| 维度 | 取值 | 说明 |
|---|---|---|
| phase | `lex_pp` / `parse` / `lower` / `concat` / `assemble` / `postasm` / `write` / `release` | 与 Phase Arena 生命周期一致；锚点复用现有 9 相位并细分 lex/PP |
| path | `P0_parser_pp` / `P1_legacy_eval` / `P2_hir_lower_emit` / `P3_asm_labels` / `P4_writer` / `P5_type_sym` / `P6_alloc_meta` / `P9_shared` | legacy 仅在 `TRV_HIR_EXPR=0`/回退函数；共享结构标 `shared`，不硬拆伪归因 |
| table | `memory-table-registry.md` 的表编号（atom_h/atom_name/atom_txt/lt/lh/rec/fblocks/recf/pg/occ/str/fnret/tok/src/ext/…） | 站点→表由 probe 生成静态映射；未知归 `other` |
| 指标 | 每 `(phase,path,table)`：`live_bytes`；全局每 phase：`high_water_bytes`、`live_total`、`frag_gap` | `frag_gap = high_water − live_total`（含 free 洞/allocator 头/未列）；表级另记 `peak_live` |

**不把 `frag_gap` 摊到单表**：它由历史高水位/碎片形状决定；表行只记 own `live_bytes`/`alloc/free` 计数，
全局行记三元组。这样避免“点相加”。

## 三、instrumentation 设计（只读设计，不改工具）

1. **注入位置**：仍由 `tools/heap_phase_probe.py` 在仓库内 scratch 副本插入（不碰源码）；
   `#define malloc/calloc/realloc/free` 改带 `(line,file,tid,pid)` 的 probe wrapper；用 registry 的
   函数/行区间生成静态 `ph_site_meta()`（编译期常量表，无运行时解析；未登记站点归 `other/shared`）。
2. **live 记账**：wrapper 维护 `ph_live[path][table]` 与全局 `ph_live_total`。
   - alloc: `+need`（或实际块字节，二者分列；先记 `need` = 2 字头+round 9，复用现有 `ph_need`）；
   - realloc: 旧尺寸从 guest 分配器块头读取（probe scratch 内读 `((int*)p)[-2]`，与 `cc/libc.c`
     同口径；若 header 不可读则回退 shadow 小表），扣旧加新；
   - free: 先读块头尺寸，扣 `live`，再交还真实 free；
   - 不改变 guest 分配器/块头/产物；fail-closed：尺寸读不出时计数 `unknown`，不伪造 0。
3. **Phase anchor**：在每个现有 `[PH]` 行前注入 `ph_phase_set(id)`；每次 anchor 输出全局三元组
   `[PHX] phase=… live=… high_water=… frag_gap=…` 与所有非零 `(path,table)` live 矩阵行
   `[PHX] T phase=… path=… table=… live=… peak_live=… nalloc=… nfree=…`。
4. **轻量 trace**（默认关，`TRV_PHASE_TRACE=1` 才采）：
   - 仅记录 alloc/realloc/free：`seq, phase, op, ptr, req/old/new, tid, pid`；用固定 ring（如 64K
     条）或分段落文件到仓库 `tmp/`；默认只做聚合计数+三元组，零逐事件开销。
   - 设采样/跳过上限与溢出计数（`trace_overflow=N`），不得让 probe 改变被测峰值；先在同输入下
     `trace off/on` 对拍 brk 曲线一致才采信。
   - 开销按 G-ALLOC-CLIFF 纪律记录：仅在 probe scratch 启用，性能开销不入产线指标；若启用后
     阶段耗时/步数漂移 >5%，缩 ring / 只采表内站点。

## 四、离线 Python 重放器（W4.1d；Day1–2 不实现）

- **输入**：trace 文件 + phase anchors + 初始 base/容量；**模型**：`cc/libc.c` 的地址升序首次适配、
  2 字头、`need=((n+8)/9+2)*9`（或当前口径）、切分/合并、brk 顶推进；精确复刻当前 allocator。
- **校验**：默认轨迹重放出的每相位 `brk/maxhole/freesum/live/frag_gap` 必须与实测 `heap_phase_probe`
  一致（允许块头口径明确差分）；**未通过校验不用于决策**。
- **组合回演**：支持事件变换（提前/延后 free、改变释放顺序、统一表尺寸改动例如 3-tryte 槽/
  块池、Phase Arena 按阶段回收）；输出候选前后的 `high_water_bytes`、`frag_gap`、各 phase/table
  live；把 W4.1c 各机会的“点相加”替换为“在 trace 上的顺序回演”。
- **边界**：重放器不是预测神器；只对已采 trace 的输入/同形状源码外推；新表/新分配点需重采。
  重放器实现在 W4.1c 之后/独立 W4.1d（本轮只落设计，不改工具）。

## 五、与 W4.1c / W5.2 的关系

- Day1–2 先用 `memory-table-registry.md` 定表与 T_peak 同时 live；W4.1d 在 W4.1c 之后补齐
  trace/重放，回答“W5.2 首片加 N 行会抬高多少 high_water”。
- 不把统一视图当大重构：Phase Arena 只影响**分析/记账口径**；不动 `cc/libc.c` 分配器，不做
  跨表统一物理分配。S28 enum-VLA 视图不一致归 W5.3/Phase2 后，不塞进 W5.2。
