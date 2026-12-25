# G4-0 scratch go/no-go：`tok_push` 729-token slab + `PpSink` 阶段 1（2026-12-25）

状态：**scratch 变体树 `tmp/g4_0/`（不进主线）完成实现与配对实测；用户 2026-12-25 判定：G4-0 当前合并补丁为 no-go as-is（+878M C2 换 −1.04% frag_gap 不划算，严禁按此形态合入主线）；G4-0b 拆解结果（2026-12-25）已出：z/a/b 均未达 T2.3 门槛 → **G4 Arena 正式 deferred**，详见 `w53-g4-0b-result.md`；本页 §5 保留原始测量条件判定**。
依据：[`w53-g4-arena-rfc-draft.md`](w53-g4-arena-rfc-draft.md)、[`w53-s2-closeout.md`](w53-s2-closeout.md)。主树 `cc/cc.c` 未改。

## 1. 变体实现（`tmp/g4_0/cc/cc.c`，基线 `cc/cc.c` +113 行）

1. **`tok_push`/`tok_at`/`tok_release` 729-token slab 池**：`TOK_SEG_SIZE` 4096→**729**（3^6，guest 每 slab 32,805 tryte），`LEX.SEG[512]` 索引不变（本输入 272,235 token → 374 段 < 512）；`TOK_SPARE_MAX=4` 空闲 slab 复用链，`tok_release` 不再逐段 libc `free` 而是回收进 spare（满才 free），parse 末随 live 段一起清理。`tok_selftest` 的 4096 边界硬编码在 scratch 中未改（G4-1 须按批准口径同步）。
2. **`pp_putc` `PpSink` 阶段 1（先覆盖 `PP.PP_OUT`）**：`PP_SLAB_BYTES=2187`（3^7）slab 链结构 `PpSlab`（`next/u/unsigned char *b`，无固定 `char[]`）；`pp_putc`/`pp_reserve`/`pp_put_raw`/`pp_subst` 对 `out==&PP.PP_OUT` 走 sink（含 `##` 尾插入/删除的 sink 路径）；`pp_file` 改为把所有源文件预处理输出累积入 sink，main 在拼接阶段一次性按精确 `total` 建连续 `src`、随后释放全部 slab。局部 `sub/exp/body` 小缓冲仍走旧 `pp_putc` 增长路径（G4-1/G4-2 继续收口）。
3. 语义冒烟：宿主编译 variant 对 `cc/cc.c` 产物与基线宿主编译逐字节相同（1,284,919 B）；`w53_hir_oracle`/dir 无关；diffid 见 §4。

## 2. 配对实测总表（基线 = 当前 S2.1 lazy 源；variant = `tmp/g4_0`）

| 指标 | 基线 | variant | 差 | 判定 |
|---|---:|---:|---:|---|
| 源行数 `cc/cc.c` | 22,550 | 22,663 | +113 | — |
| 自编译输出指令数 | 296,942 | 298,020 | +1,078 | — |
| 自编译输出大小 | 1,284,919 B | 1,289,287 B | +4,368 | — |
| 输出 sha256 | `064dc0ce…` | `d9802af0e6bcf68f…` | 源变 | — |
| 固定点 `stage1==stage2` | true | **true** | — | PASS（`c2_out.trv == c2_stage.trv`） |
| `selfhost_heap` 峰值 | 14,248,737 = **28.3466%** | 14,253,759 = **28.3566%** | +5,022 / +0.035% / +0.010 点 | 路径/源码形状噪声内（配对相位探针 −28,863，见 §3） |
| `heap_phase_probe` postasm brk（usage） | 31,072,384（14,295,168=28.4390%） | 31,043,521（14,266,305=28.3816%） | **−28,863 / −0.0574 点** | 改善 |
| parsed 相位 | 31,008,439 | 30,943,243 | **−65,196** | parse 段降 |
| **heap peak − parsed（官方 master 口径）** | — | — | **+5,022 − (−65,196) = +70,218** | 官方 compiled/peak 终点相对 parsed 的变化；不是相位探针 postasm 行 |
| **postasm − parsed（相位探针口径）** | 63,945 | 100,278 | **+36,333** | `heap_phase_probe` postasm 行；源码 +113 行 → +1,078 指令/+85 标签 |
| `frag_gap`（postasm `freesum`） | 5,251,572 | 5,197,176 | **−54,396（−1.036%）** | 有降幅 |
| `frag_gap`（end `freesum`） | 5,451,768 | 5,397,075 | **−54,693（−1.003%）** | 有降幅 |
| postasm `maxhole` | 117,549 | 97,956 | −19,593（−16.7%） | 最大洞变小（碎片更细） |
| ≥64KB 大请求：站点 / 事件 / grew_n / grew_sum | 11 / 86 / **40** / **10,988,631** | 9 / 13 / **4** / **2,930,445** | **−73.3% grew_sum**；`tok_push`/`pp_putc` 退出榜单 | 目标大请求源消除 |
| C2（毒化开，自编译 variant 源） | 60,244,002,746 步（S2.0c） | **61,121,978,716 步** | **+877,975,970（+1.4574%）**；70e9 余 8,878,021,284 | ≤9.756e9 预算内（耗 9.0%） |
| `diffid`（variant host vs variant ASan vs 基线） | — | rc=0：输入 54 / 接受 53 / 相同 53 不同 0 / 链接 4/4 / ASan 0 | 自编译输入 1,284,919 B sha `064dc0ce…` 与基线同 | **0 分歧** |
| `DIAG_ASM rounds`（宿主诊断 × 4 组合） | 6（base×base；idx 296,942/NRLX 1517/NLAB 23039/NREC 307203） | 6（base×var 与 var×var 同值；idx 298,020/NRLX 1536/NLAB 23124/NREC 308233） | **6→6，无新增轮** | PASS |
| `unsafe_block_lock` 计数（**`cc/cc.c` 单文件子集**） | unbounded 14 / fixed 118 / raw 83 | unbounded 14 / **fixed 118** / raw 87（+4） | fixed 不变；raw +4 为 scratch 新 cast；**全仓 BASE-A2 基线为 unbounded 30 / fixed 164 / raw 138、合计 332/353**（该行不是全仓读数） | fixed ≤182；raw 须在 G4-1 前清理 |

## 3. 关键读数解释

- **大请求结构**：基线 `tok_push` 67 次×184,320（31 次 grew 合计 5,714,478）与 `pp_putc` 6 次（6 次 grew 合计 2,424,897）全部消失；variant 大请求只剩 `main`（1,464,525）、`pp_readfile`（1,226,247）、`pp_new_macro`（165,906）、`rec_block_end_keep`（73,746）4 次 grew。
- **frag_gap / 峰值**：frag_gap 降 54,396（−1.04%），postasm brk 降 28,863；但 variant 源码 +113 行带来 +1,078 指令/+85 标签。**口径拆分**：官方 `selfhost_heap` 峰值变化 +5,022 减去 parsed 变化（−65,196）= **+70,218**（即官方 compiled/peak−parsed 变化）；相位探针 `postasm−parsed` 则是 63,945→100,278 = **+36,333**（两者不同终点，不能混用）。parse 降 65,196 被汇编段（+36,333 相位探针口径；官方终点 +70,218）抵消，故官方峰值 +5,022（+0.010 点，且官方绝对比较未做同路径形状对齐；路径形状敏感见 S2 收口 §4.2）。**结论：实现本身降 parse/大请求，源码体量抬汇编段，heap 峰值基本持平。**
- **C2 增量**：+0.878e9（+1.46%），在 70e9 帽下余 8.878e9；若 G4-1 继续加代码会消耗剩余预算，须控制新增行/函数并逐版记录 C2 斜率。
- **DIAG_ASM**：四组合 rounds 均 6（NRLX +19 为源码形状变化未跨轮阈值），无 6→8 类悬崖；本项作为 G4-1/SPLIT-CC/前端重构的常规观察项。

## 4. 验收命令与证据（`tmp/g4_0/logs/`）

- `variant_heap.log`：`selfhost_heap --src-root tmp/g4_0 --tag g4v` → **17/0**，固定点 true，峰值 14,253,759=28.3566%（`tmp/selfhost_master/bc03a002bc77f5558a39e0fb/result.json`）。
- `base_phase.log` / `variant_phase.log`：`tools/heap_phase_probe.py --steps 75000000000 --big 65536`（基线 `--tag g4base`；variant `--src-root tmp/g4_0 --tag g4v`）。
- `c2_variant.log`：variant stage0 自编译 `tmp/g4_0/cc/cc.c` 毒化开 → 61,121,978,716 步（`c2_out.trv == c2_stage.trv`，1,289,287 B sha `d9802af0e6bcf68f…`）。
- `diffid_variant.log`：`tools/diffid.py tmp/g4_0/cc_host tmp/g4_0/cc_asan --base tmp/build_cache/trirv_cc-0be799e726e4e2fde0c8` → rc=0。
- DIAG 诊断源码/二进制：`tmp/g4_0/diag/{base,var}_cc.c` 与运行日志 `tmp/g4_0/diag/run_*.err`。

## 5. 判定与后续（go/no-go）

- **硬熔断 #7**：C2 增量 +0.878b **未超**预算 9.756b；frag_gap −54,396 **有降幅**；未触发停手条件。
- **go/no-go 判定（原始测量；用户后续裁决为 no-go as-is，见页首）**：conditional GO（弱通过）——大请求 grew_sum **−73.3%**、frag_gap **−1.04%**、diffid 0、rounds 6→6、C2 在预算内；但 heap 官方峰值仅持平（+0.010 点，同路径未对齐；源码体量抬汇编段），且 scratch 源码 raw_ptr_cast +4、`PpSink` 仅覆盖 `PP.PP_OUT`。**本轮不把 scratch 改动合入主线**。
- **G4-1 准入条件**：
  1. 先清理 4 处新 raw_ptr_cast（改用无强转布局/flexible 或等价），保持 `fixed_char_buf ≤182`、`BASE-A2` 不抬；
  2. 做**同路径形状**配对 `selfhost_heap`（或校正输入路径长度效应）确认峰值不升；
  3. 补全 `PpSink` 到局部 `sub/exp/body` 后再测一次 frag_gap/C2（或明确只收 token slab 的独立 RFC）；
  4. 每步带 `DIAG_ASM rounds` 与 C2 斜率（预算余 8.878e9）；未过不再推进。
- 恢复点：主线 `cc/cc.c` 未动；spec 变体仅在 `tmp/g4_0/`（ignored scratch）。
