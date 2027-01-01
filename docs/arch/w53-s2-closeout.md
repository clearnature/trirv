# W5.3 / S2 收口：S1.1 形状悬崖改形 + 共享自编译 master（2026-12-25）

状态：**S2.0c `4abe692`（fast 289/0，501.3s）与 S2.1 `0934606`（fast 290/0，525.1s）已随 4 笔 `0c31635..53bb3f3` 推送至 `origin/cpp-frontend`（全量 313/0，664.5s warm cache，日志 `tmp/push-full-20261225-124010.log`）；本页与 docs/ledger 为推送后 S2.2 docs-only 回填（plain push，不触发第二轮全量）**。
本页汇总 S2.0 归因/诊断/改形、S2.1 eager 约束核查、共享 master + 宿侧 telemetry 实现、影子校准与验收读数；
下一步建议见 §七。前置：G1–G4 只读报告在 `docs/arch/w53-g{1,2,3,4}-*.md`，S1 收口在 [`w53-closeout.md`](w53-closeout.md)。

## 一、S2.0：S1.1 源码形状悬崖

### 1.1 单 hunk 回退（`tmp/s17_attr/hunk_bisect.json`）

固定 B6 编译器 × S1.7 源，逐组回退 S1.7 的 5 组源码 hunk（75e9 步，毒化默认开）：

| 变体 | 回退组 | 步数 | 相对 S1.7 源 | 占 S1.1 源效应（3,583,274,416） |
|---|---|---:|---:|---:|
| 基准 | S1.7 源 | 64,354,224,389 | — | — |
| 1A | `pp_process` `name[256]` hoist | 64,344,753,203 | −9,471,186 | 0.26% |
| 1B | `parse_decl` `buf[256]` hoist | 64,346,642,554 | −7,581,835 | 0.21% |
| 1C | `top_fn_begin` `anbuf/pbuf` hoist | 64,349,903,042 | −4,321,347 | 0.12% |
| **1D** | **`asm_line` `rr[32]` hoist** | **60,789,159,373** | **−3,565,065,016** | **99.49%**（3,565,065,016 / 3,583,274,416 = 99.4918%） |
| 1E | `main` `b[2048]` hoist | 64,347,613,830 | −6,610,559 | 0.18% |

结论：单 hunk 1D 独占 S1.1 源效应 **99.49%**（3,565,065,016 / 3,583,274,416 = 99.4918%；其余 4 hunks 合计 18,209,400 = 0.51%），不是多处叠加。

### 1.2 机制：汇编弛豫定点轮数 6→8

- 主机诊断（`tmp/s17_attr/diag/`，B6 源码加一条 stderr 诊断）对 S10/S11/h1d/cand1 输入编译：

| 输入 | outer | rounds | idx | NRLX | NLAB | NREC |
|---|---:|---:|---:|---:|---:|---:|
| S10 | 0 | 6 | 296,653 | 1516 | 23,037 | 306,913 |
| S11 | 0 | **8** | 297,157 | **1520** | 23,037 | 307,404 |
| h1d（回退 1D） | 0 | 6 | 297,004 | 1517 | 23,037 | 307,263 |
| cand1（原地解析） | 0 | 6 | 296,942 | 1517 | 23,039 | 307,203 |

- 机制闭环：1D hoist 使 `asm_line` 生成代码多 **145 槽**（S10/S11/h1d 的 `asm_line` 槽数 20,034 / 20,179 / 20,034；输出 1,283,787 / 1,285,803 / 1,285,191 B；标签数不变 23,037）→ 新增 4 个 RELAX 标记 → `assemble_all` 计数轮 6→8；每轮全量扫描 30.7 万 records × 2.3 万标签。
- profile 佐证（`-DTRV_PROFILE`，S11−S10）：`strcmp` +827m、`sym_parse_lbl` +697m、`lt_at` +637m、`lh_get` +507m、`rlx_pos` +203m、`lh_put` +164m、`assemble_all` +39m、`rlx_find` +35m、`rlx_decide_pass` +20m；`malloc/free` 仅 +7m/+9m。HIR 路径四树 1061/1061 走 IR、0 回退。
- 判定：多轮弛豫定点代价被源码形状触发的悬崖，不是与 hunk 位置无关的编译器自身超线性 bug；熔断线 #6 未触发。长期可把 `assemble_all` 弛豫代价优化另立性能项（不混入本批）。

### 1.3 改形与验收（提交 `4abe692`）

- 删 `asm_line` 顶部 `char rr[32];`，两处 `imm(rs1)` 改原地临时截断 `par`/`rp`，恢复原串；无新 `char[]`、无新指针强转。
- `cc/cc.c` 行数 22,550；`fixed_char_buf` 165→**164**（`BASE-A2` 硬上限 182/353 未动；实际合计 **332/353**）。
- 同步：`tests/selfhost_std_lock.py` 的 `TY_STRCHR_EXCL` 行锚改为 `rp=strchr(par+1,`（2 命中/1 调用）；`selfhost_std_lock` **219/0**；`tests/golden/hir_general_c_sha.json` 重冻（仅 `S:cc/cc.c` 变化，239/0）；`docs/progress-ledger.json` 追加 S2.0c 条目（ratchet `15/0/8/0/15`）。
- 定向：`cc_relax_fixpoint` 80/0、`cc_trampo` 15/0、`cc_host_matrix` 15/0。
- 验收：
  - `selfhost_heap --tag s2c`：**17/0**，峰值 **14,307,777 / 50,266,112 = 28.464%**（S1.7 14,296,383；+11,394 / +0.023 点 / +0.08% < +0.5%；33% 未触发）。
  - C2（`TRV_PA_SELF_COMPILE=1`）：**26/0**；毒化关 **59,824,995,006** 步 / 开 **60,244,002,746** 步（delta +419,007,740 / +0.700% / **1.00700×**；70e9 余 9,755,997,254；两遍产物逐字节相同；较 S1.7 毒化开 63,834,174,470 降 3,590,171,724 / −5.625%）。
  - `diffid`：输入 54 / 基线接受 53（拒 `declit_whitebox.c`）/ 目标文件相同 53、不同 0 / 最终链接 4/4 / ASan/UBSan 0；自编译输入 1,284,919 B sha256 `064dc0cece639094…`。
  - `unsafe_block_lock`：**31/0**（`unbounded_strfmt` 30/31、`fixed_char_buf` 164/182、`raw_ptr_cast` 138/140、合计 332/353；`--red` 33/0）。
  - pre-commit fast：**289/0，501.3s**。

### 2.4 长期观察项：`DIAG_ASM rounds` 纳入后续验收

S1.1 悬崖（`asm_line` `rr[32]` hoist 使 RELAX 标记 +4 → `assemble_all` 计数轮 6→8）证明编译步数存在源码形状阈值；后续 **G4-0 / SPLIT-CC / 任何前端重构**的验收除 heap、C2、diffid 外，必须顺手记录 `DIAG_ASM rounds`（当前 cand1/lazy/S2.0c 基线为 6）。出现无法解释的轮数增多（如 6→8）按硬熔断 #6 停手定位，不得仅以 heap/C2 未越线视为通过。

## 二、S2.1a：eager 约束只读核查

`docs/`、`tests/`、`tools/`、`.githooks/` 检索结论：**没有每次全量必跑 eager 的硬绑定**（`hard-gates.md` G-ALLOC-CLIFF/W4.1 只记判据 E 与 `w41_streaming_memory.py`；`DECISIONS.md` 无 W4.1/eager ADR）。旧强制 eager 是 W5.1b-3 测试适配 `363556e`，理由已写在 `docs/arch/w5.1-token-segment-recon.md` §5 与 `PUSH-SEGMENT-51/52`。因此按 D4「无硬绑定」分支：**默认改锚 lazy 共享 master，`TRV_W41_EAGER=1` 保留 eager opt-in**；判据 E 阈值 ≤3^13 与峰值 ≤45% 均不变。

## 三、S2.1 共享 master 实现

| 文件 | 改动 |
|---|---|
| `vm/c/vm.c` | host-only telemetry（默认关；`TRV_VM_TELEMETRY=<path>`）：只读 `v->brk_ptr`/`SYS_BRK`，跟踪 `peak`，负相位哨兵 `brk(-1/-2/-3)` 记录 parsed/lowered/compiled；默认路径零语义变化；重建 `vm/bin/trirv_vm` |
| `tests/_selfhost_master.py`（新） | 一次 `stage1`/`stage2` + 宿侧 telemetry 的内容寻址共享 master（`tmp/selfhost_master/<key>/result.json`，flock 串行、进程并行复用）；变体 `lazy`/`eager`；锚点/哨兵/telemetry/固定点校验与 `--red` 可用纯函数 |
| `tests/selfhost_l3.py` | stage0/stage1/stage2/libs 改取共享 master；保留样例/拒绝/电池/探针 oracle/固定点/hermetic 全部语义 |
| `tests/selfhost_heap.py` | 改吃共享 master telemetry；保留 17 项断言与 `stage_sources` 落位自检；峰值改读 host `peak` |
| `tests/w41_streaming_memory.py` | 默认 lazy 共享 master；`TRV_W41_EAGER=1` opt-in eager；保留 E/B/C/D 断言并新增固定点检查；`--red` 覆盖锚点/注入/telemetry/固定点/阈值 |
| `tests/w53_master_lock.py`（新） | fast 锁：锚点/eager opt-in + 真实小探针 VM telemetry 默认零行为变化 + 变异自证（`--red` 不跑 VM） |
| `tests/run_all_tests.py` | 更新三套描述并注册 `w53_master_lock.py`（slow=False）；full 313 套 / fast 290 套 |

- 相位哨兵只插入 scratch stage 源码（不写仓库源码）：`brk(-1)` 在解析结束/能力闸门之前，`brk(-2)` 降低完成后、`brk(-3)` `write_trv2` 之后。
- 无新增固定 `char[]`、无新指针强转；`cc/cc.c` / `cc/hir.*` / HIR 私有编码均未触碰（S2.1 不改编译器源码，无需新 golden/ledger 指纹条目）。
- 断言保留：L3 的固定点逐字节、样例/电池、oracle 与拒绝；heap 的 base/单调/容量/80% 预算/分类自证；streaming 的细块结构/E/B/D；w41d 不变。

## 四、影子校准与路径形状

### 4.1 同路径旧/新插桩对照（`tmp/shadow/`，同一 VM 二进制、同 libs、同输出路径长度）

| 阶段编译器 | 探针形式 | parsed | lowered | compiled | peak/final | 步数 | 产物 |
|---|---|---:|---:|---:|---:|---:|---|
| 旧 heap 插桩 | 3× guest `fprintf(TRVHEAP)` | 31,009,267 | — | 31,044,295 | 31,044,295 | 60,250,492,518 | 与 stage1 同 1,284,919 B |
| 新 master 插桩 | 3× 无分配 `brk(-1/-2/-3)` + 宿侧 telemetry | 31,009,267 | 31,009,267 | 31,044,295 | 31,044,295 | 60,250,486,935 | 与 stage1 同 1,284,919 B |

两者 heap 读数**逐字节相同**（`base=16,777,216`；usage 14,267,079 = 28.383%），产物相同；仅步数差 5,583（旧 3 条 `fprintf` 的额外 guest 指令，0.0093%）。**结论：宿侧 telemetry + 无分配哨兵不改变堆峰值与产物。**

### 4.2 相对 S2.0c 旧读数的漂移及解释

- S2.0c 旧 heap（短路径 scratch：`tmp/selfhost_heap_s2c/...`）：parsed 31,010,437，compiled 31,084,993，占用 14,307,777 = 28.464%。
- 同源同编译器、换长路径（`tmp/s17_attr/s21proto/master/...`：输出与 3 个 `-l` 路径更长）：parsed 31,009,267，compiled 31,044,295，占用 14,267,079 = 28.383%；差 **−40,698**（−0.284% / −0.081 点）。
- 归因：编译器的 `-l`/输出路径经 guest `strdup` 进入堆分配序列；路径长度改变早期小分配块布局，经首次适配/空洞复用改变后续大请求的 brk 高水位——属于已知 **堆台阶形状敏感**（G-ALLOC-CLIFF；同源布局微差可带来数十 KB 级峰值漂移）。不是探针或 telemetry 改变行为（§4.1 同路径读数完全一致）。
- 判据：`stage2 ≡ stage1` 在 lazy/eager 均逐字节成立；漂移已解释、方向/量级与形状敏感一致；33% 硬停与「较 S1.7 >+0.8 点」均未触发。

### 4.3 共享 master 实测（`tmp/shadow/master_{lazy,eager}.json`）

| 变体 | key | fixed | stage1 = stage2 sha256 | 输出 B | parsed / lowered | compiled = peak = final | usage = peak−base | 占容量 | growth = compiled−lowered | 步数 | vm_wall / walls |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **lazy（默认）** | `406c491253427cc4081f80ba` | true | `064dc0cece639094…` | 1,284,919 | 31,008,439 / 31,008,439 | 31,025,953 | **14,248,737** | **28.3466%** | 17,514 | 60,252,405,964 | 531.43s / 535.35s |
| **eager（opt-in）** | `4769e59a786c948aa3807fa7` | true | `064dc0cece639094…` | 1,284,919 | 35,820,064 / 35,820,064 | 35,820,064 | **19,042,848** | **37.8841%** | 0 | 60,027,737,599 | 527.77s / 531.71s |

- 两变体固定点均成立且 sha 与 S2.0c 自编译产物相同（`064dc0cece6390940a2f07b6e2777e609440600e810e0800075fe07573cfa136`，1,284,919 B）；
  基准 `base=16,777,216`。
- 默认 lazy 峰值 14,248,737 = **28.3466%**：较 S1.7 14,296,383（28.4414%）**−47,646 / −0.333% / −0.0948 点**；
  较 S2.0c 旧探针 14,307,777（28.4641%）**−59,040 / −0.413% / −0.1175 点**；较 proto 长路径 14,267,079（28.3831%）**−18,342**。
  三次同源测量差异均来自路径形状（§4.1–4.2），不是探针/telemetry 行为变化；无 +0.8% 跳升，远低于 33% 硬停。
- **eager 口径与红线（D4）**：eager 峰值 **37.8841%**（19,042,848）**超过 33% 硬停 4.88 点 / 2,339,080 tryte**、较 lazy +4,794,111（+33.65% / +9.54 点）；但 eager 仅由 `TRV_W41_EAGER=1` 显式 opt-in 进入观测模式，**不参与生产/默认/全量门禁路径**（生产默认 lazy 28.3466% <33%）。这是一项显式观测值，不违反红线；文档明确禁止将其当作生产安全读数。
- **判据 E 改锚 lazy 的正式证据**：lazy 28.3466% vs eager 37.8841%；输出同 sha `064dc0ce…`（语义等价）；步数 eager **60,027,737,599** vs lazy **60,252,405,964**（**−224,668,365 / −0.37%**）；eager 在解析前预读 token 段，峰值已在 parsed 点到达，lowering/写产物不再抬 brk（compiled−lowered=0 ≤3^13）。旧 eager 锚定口径仅由 opt-in 保留。

### 4.4 D3 缓存键与哨兵边界确认（只读）

- **缓存键**（`tests/_selfhost_master.py::key_of`）覆盖：`INSTRUMENT_VERSION`、`variant`（`TRV_W41_EAGER` 经 `variant_from_env` 映射，默认 lazy、`=1` eager）、`STEPS`（`TRV_L3_STAGE2_STEPS`）、入口相对路径、`_bc.unity_deps(entry)` 全部依赖的路径+内容（含 `cc/cc.c` 与头/arena/type/hir/lex/diag）、三个运行库源与 extra flags 内容、宿主 `_bc.build_host_cc()` 二进制字节（含 `TRV_CC_HOST_FLAGS` 构建结果）、`vm/bin/trirv_vm` 二进制字节（VM 源码/构建变化即换键）。确认：VM 二进制 / cc 源及依赖 / 编译旗标 / `TRV_W41_EAGER` 均在键内。
- **哨兵边界**：`brk(-1/-2/-3)` 仅由 `_selfhost_master.instrument_source` 插入 scratch stage 源码（`tmp/selfhost_master/<key>/src/cc.c`）；仓库 `cc/`、`cpp/`、`vm/` 无哨兵调用。`vm/c/vm.c` 只在宿主环境 `TRV_VM_TELEMETRY` 非空（`trv_tele_on=1`）时识别负 `a0` 相位哨兵；默认 VM 下负 `a0` 仍走原 `else ret=brk_ptr` 语义。宿主机 `trirv_cc`/libc/`cc_host` 从不执行 guest 代码，故绝不触达该路径。确认通过。

## 五、S2.1 验收读数

| 项 | 读数 | 证据 |
|---|---|---|
| `w53_master_lock.py`（fast） | **16/0**；`--red` **11/0**（锚点/eager opt-in/真实小探针 VM telemetry 默认零行为变化/telemetry/固定点/阈值变异） | 本轮实跑 |
| `selfhost_l3.py` | **rc=0**：固定点 PASS（stage2≡stage1 + 样例/电池一致）；stage1 电池 **29/0**、stage2 电池 **29/0**、oracle **23/0**（跳过 3 目标专属）、样例 exit16、拒绝负例 PASS；hermetic 默认关未跑；缓存命中 run **17.67s** | `tmp/shadow/l3_cached.log` |
| `selfhost_heap.py` | **17/0**：峰值 **14,248,737 / 50,266,112 = 28.3466%**（base=16,777,216；parsed=31,008,439；compiled=final=peak=31,025,953；缓存命中 **0.16s**） | `tmp/shadow/heap_cached.log` |
| `w41_streaming_memory.py`（默认 lazy） | **18/0**：growth=17,514 ≤ 1,594,323；峰值 14,248,737 = **28.3466%** ≤45%；固定点 PASS；缓存命中 **0.16s** | `tmp/shadow/streaming_lazy_cached.log` |
| `w41_streaming_memory.py`（`TRV_W41_EAGER=1`） | **18/0**：growth=0 ≤ 1,594,323；峰值 19,042,848 = **37.8841%** ≤45%；固定点 PASS；缓存命中 **0.17s** | `tmp/shadow/streaming_eager.log` |
| `w41_streaming_memory.py --red` | lazy/eager 各 **12/0**（锚点/哨兵/eager 注入移位/理由注释/telemetry/固定点/堆阈值变异） | 本轮实跑 |
| `selfhost_std_lock.py` | **219/0**（L 账本指纹/棘轮/堆红线/能红自证；L15 细块视图） | `tmp/shadow/std_lock.log` |
| `unsafe_block_lock.py` / `--red` | **31/0 / 33/0**；`unbounded_strfmt` 30/31、`fixed_char_buf` **164/182**、`raw_ptr_cast` 138/140、合计 **332/353** | 本轮实跑 |
| `test_script_paths.py` / `--red` | **18/0 / 19/0**（受控脚本 403 个；新增脚本已钉临时目录、无系统 /tmp 字面量） | 本轮实跑 |
| `cc_host_matrix.py` | **15/0** | 本轮实跑 |
| `diffid.py`（`s2c_cc_host` / `s2c_cc_asan`） | **rc=0**：输入 54 / 基线接受 53（拒 `declit_whitebox.c`）/ 目标文件相同 53、不同 0 / 最终链接 4/4 / ASan+UBSan 0 | `tmp/shadow/diffid.log` |
| C2（毒化关/开） | **沿用 S2.0c 实测 26/0**：59,824,995,006 / 60,244,002,746 步（delta +419,007,740 / 1.00700×；cc.c 未变，本轮未重跑 19 分钟 C2） | `tmp/s17_attr/s2c_c2.log` |
| pre-commit fast（代码提交） | **290/0，525.1s**（新增 `w53_master_lock.py` **16/0**，0.23s；`C 三向差分` 254.91s 为最长套件） | `tmp/shadow/s21_commit.log` |
| 全量门禁（313 套，D2） | **313/0 PASS，664.5s**（0 FAIL/XFAIL/XPASS/TIMEOUT/MISS）；并行批 ~584.2s + EXCLUSIVE 尾 streaming 0.16s + w41d 80.11s；warm cache（master 触发 0 次、三套缓存命中等待 0） | `tmp/push-full-20261225-124010.log` |

## 六、硬熔断线核对

1. **堆**：共享 master lazy 实测 **14,248,737 = 28.3466%**，<33.00%；较 S1.7（28.4414%）**−0.0948 点**（无 >+0.8 点跳升）。漂移已由 §4.1 同路径旧/新探针逐字节相同 + §4.2 路径形状解释。**未触发**。
2. **diffid / 影子校准**：`diffid` rc=0（54/53/53 同/0 异/4-4/ASan 0）；lazy/eager `stage2 sha == stage1 sha`（`064dc0ce…`）；heap 峰值漂移已解释（非探针/telemetry 引起）。**未触发**。
3. **C2**：`cc/cc.c` 未改（sha16 仍 `cd12b75093eab7fb`）；S2.0c C2 毒化开 **60,244,002,746** 步 <70e9（余 9.756e9）、开/关比 **1.00700×** ≤1.25×。本轮未重跑（VM telemetry 默认关、小探针验证默认零行为变化、新旧插桩同路径产物/堆相同）。**未触发**。
4. **BASE-A2 / fixed_char_buf**：`fixed_char_buf` 实计 **164 ≤ 182**；合计 **332/353**；未新增固定 `char[]`/raw cast/`unbounded_strfmt`。**未触发**。
5. **HIR 契约**：S2.1 未触碰 `cc/hir.h`、`cc/hir.c`、HIR 私有编码/节点。**未触发**。
6. **编译器自身超线性 bug**：S2.0b 已判定为 `asm_line` hunk 触发的弛豫轮数悬崖（6→8），非独立超线性病理；S2.0c 已消除。**未触发**。

## 七、全量门禁估计与下一步建议

### 7.1 全量墙钟估计（基于 S1.7 实测 + 本轮共享 master 实测）

- S1.7 全量 312 套：**1576.1s** = 并行批 998.98s（含 L3 562.45s、heap 537.43s 及 308 个其它套件，合计 3161.3s）
  + EXCLUSIVE 串行尾 577.12s（streaming 496.97s + w41d 80.15s）。
- 新口径：L3/heap/streaming 共用一次 master；实测 master 构建+自编译 **535.35s**（vm_wall 531.43s）+ 缓存命中
  L3 **17.67s**、heap **0.16s**、streaming lazy **0.16s**（eager 0.17s）。非 EXCLUSIVE 套件工作量约
  3161.3 − 562.45 − 537.43 + 535.35 + 17.67 + 0.16 ≈ **2614.6s**；4 路并行理论下界 ~654s（master 占 1 路
  535s，其余 3 路处理 ~2061s 至少 ~687s）；按 S1.7 并行效率 ~1.26 折算并行段约 **830s**（估 750–850s），
  再加 EXCLUSIVE 尾 streaming 缓存命中 ~1s + w41d ~80s ≈ **81s** → 合计约 **830–910s**（313 套；较 S1.7
  1560s 级约降 40–45%）。**这是冷缓存估计，不是全量实测**。
- **D2 实跑（2026-12-25 12:40:10）**：`TRV_GATE_FULL=1 git push origin cpp-frontend` 的 pre-push 全量 **313/0，664.5s**（0 FAIL/XFAIL/XPASS/TIMEOUT/MISS；日志 `tmp/push-full-20261225-124010.log`）；并行批约 **584.2s**（664.5 − streaming 0.16 − w41d 80.11），EXCLUSIVE 尾 streaming **0.16s**（缓存命中）+ w41d **80.11s**。重套件：cc_deep 重子例 **239.65s**、cpp strict oracle **128.41s**、W1.6 一般C **103.77s**、L3 **23.73s**、自举堆峰值 **0.19s**、S2.1 master 锁 **0.19s**。共享 master 实际触发 **0 次**（`tmp/selfhost_master/*/result.json` mtime 保持 12:09；三套均缓存命中、等待 0s）——因此实测比冷缓存估计 830–910s 快，差值即热缓存省下的 master 构建+自编译（535.35s 工作量的一部分）；fresh worktree 冷缓存首次全量仍预计 830–910s。推送成功：`8420037..53bb3f3`（4 笔 `0c31635/4abe692/0934606/53bb3f3`）。
- 注意新增 `w53_master_lock.py` 使全量 313 套、fast 290 套；fast 实际耗时 525.1s（代码提交 pre-commit）。

### 7.2 下一步建议（G4-0 / G3 两条独立工作线）

1. **G4-0（优先，只读/scratch 原型的 go/no-go）**：按 `docs/arch/w53-g4-arena-rfc-draft.md` §5，在 scratch 变体树
   实现 token slab（先对齐 `TOK_SLAB_TOKS=729` 或逻辑段映射方案）与 `PpSink` 阶段 1，只做配对变体实测：
   `selfhost_heap`（同源配对，目标不升且记录下降）、`w41_streaming_memory`（lazy 默认 + eager opt-in 双口径）、
   `diffid` 0、C2 步数增量（当前 60.244e9，70e9 仅余 9.756e9；G4 新增源码每行会抬 C2，须在 G4-0 就记录斜率与上限）以及 **`DIAG_ASM rounds`**（不得增多）。
   不先动主线源码；G4-0 通过后再按独立 RFC 分 G4-1/G4-2。注意本 RFC 的 `fixed_char_buf`/`& | ^`/毒化开/关比红线
   与 33% 硬停仍适用，收益未被实测前不承诺 28% 以下。
2. **G3（cfront `cpp_lower_*.c` 退役，先文档/测试冻结，不删文件）**：按 `w53-g3-cpp-lower-unblock.md` §3，
   先执行序 1–2：保留 `w53_hir_oracle` 348 条 HIR-only 冻结真值面；把 `--text`/`TRV_CPP_IR=0`/`lower_tu_run`
   入口文档明确为 legacy，不再扩功能；随后逐项迁移 `cpp_cport_*`/`cpp_ir_dual`/`cpp_byvalue_guard`/`selfhost_l2*`
   的 mode0 对照臂后再删 12 文件。G3 不计入 C2（C++ 前端文件非 C 自举源码），可与 G4-0 只读原型并行评审，
   但删除动作必须等测试改绑/批准；每步验收同样记录 `DIAG_ASM rounds`（不得无法解释增多）。
3. **S2.2 收口状态**：S2.0c/S2.1（`4abe692`/`0934606`）与 S2.2 初版 docs（`53bb3f3`）共 4 笔已按 D2 通过全量 313/0（664.5s）并推送
   `origin/cpp-frontend=53bb3f3`；本页 D3/D4 补充、`docs/progress-ledger.json`、`hard-gates.md`、RFC、`w5.1-token-segment-recon.md`
   为推送后的 docs-only 回填（plain push，不触发第二轮全量）。下一波按 D5（G4-0）与 D6（G3）在本次回填后启动。

## 八、T4 全量推送回填（2026-12-25）

- 推送范围：本地 7 笔 `0c2a05b..3196924`（G3-S1、G4-0 报告、G3-S2/S3/S4/S4b、T1-T3 文档）；`TRV_GATE_FULL=1 git push origin cpp-frontend` 成功：`0c91f74..3196924`，推送时 `HEAD==origin=3196924`。
- 全量：**314/0 PASS，658.9s**（0 FAIL/XFAIL/XPASS/TIMEOUT/MISS；日志 `tmp/push-full-20261225-145944.log`）；并行批约 **578.0s** + EXCLUSIVE streaming **0.18s** + w41d **80.74s**。
- 共享 master：**触发 0 次**（`tmp/selfhost_master/406c491253427cc4081f80ba/result.json` mtime 仍 12:09:58，三套均缓存命中、等待 0）——热缓存实测 658.9s 与冷缓存估计 830–910s 的差值仍由 master 构建缺失解释；冷缓存当时仍待 fresh worktree 触发（T5 非阻塞；**后于 2026-12-25 实测完成：308/0，1017.2s，见 [`w53-t5-cold-cache-result.md`](w53-t5-cold-cache-result.md)**）。
- 重套件：`cc_deep` 重子例 **247.70s**、`cpp strict oracle` **148.50s**、W1.6 `hir_general_c` **106.18s**、w41d **80.74s**、`selfhost_l3` **21.68s**、`w53_hir_oracle` 4.15s、`selfhost_heap` **0.15s**、`w53_master_lock` **0.19s**、`w53_g3_entry_lock` **0.18s**。
- 同批验收：T1.3 `hir_general_c` **215/0**（105 条 golden，实际 239−12×2=215，非 237）；`diffid` 输入 42/接受 41/相同 41/不同 0/链接 4/4/ASan 0；fast 291/0 438.5s；T2 G4-0b 判定 deferred（a/b 均未达门槛）；T3 三处口径修正已随 `3196924` 推入并在 G4-0b 页补 D4 脚注；T1.4 仅输出分类矩阵 `w53-g3-t14-prematrix.md`，删除待批准。
- 本页与 `docs/progress-ledger.json` 后续由推送后的 docs-only 回填提交 plain push（不触发第二轮全量）。

## 九、T1.4 单轨 HIR 与 legacy 退役（2026-12-25，已推送）

- 决策：用户批准全范围 T1.4 并显式豁免边界 #4；C++ v1 收口为单轨 Typed-HIR + `-fno-exceptions`，
  ADR 见 [`adr-no-exceptions-single-hir.md`](adr-no-exceptions-single-hir.md)，完整结果见
  [`w53-t14-result.md`](w53-t14-result.md)。
- 删除 12 个 `cpp/c/cpp_lower_*.c`（2,519 物理行 = 2,514 历史 legacy + 5 行 T1.1 包装）与
  `cpp_lower_legacy.h`（70 行）；`tricpp` 旧 `--text` / `TRV_CPP_IR=0` 改为明确报错退出 2，
  `_build_cache.compile_env_key` 单值化；`w53_g3_entry_lock` 翻转永久防回流锁（10/0，`--red` 5/0）。
- EH：17 个语料源码归档 `tests/archive/eh/`，6 个内联合成 EH + 2 个 EH 硬报错归档 JSON，活跃门禁
  改确定性拒收 `带异常处理的 TU`；`params_65` 归档 `tests/archive/capacity/` 并拒收。两个回退形状
  `mb_ref_addr_upcast`/`mb_virt_call_recv` 纯 `cpp/c` 门禁修复（exit 2/20）。
- 归档 (b) 类 14 项及依赖工具、`_g3_legacy.py` 到 `tests/archive/legacy/`；活跃套件 314→308
  （fast 291→286，−6 full/−5 fast）。
- 验证：删除前 fast 287/0 452.2s（含临时纳入的 selfhost_l2）；删除后定向
  `selfhost_build`/`selfhost_l2`/`selfhost_l2_tcc`/`w53_hir_oracle`/`hir_survey_tool`/`std_lock`
  /`unsafe_block_lock`（31/0）/`diffid`（rc0：42/41/41同0异/4-4/ASan0）通过；删除后 fast **286/0，445.6s**（日志
  `tmp/t14_postdelete_fast.log`；完整结果见 `w53-t14-result.md`）。收尾后在 `f68c537` 上跑唯一一次全量
  **308/0，593.9s**（日志 `tmp/t14_full_gate_308.log`；`selfhost_l3` 21.80s）并 `git push` `27dfacb..f68c537`，
  `HEAD==origin/cpp-frontend=f68c537`。

## 十、T5 冷缓存并发实测回填（2026-12-25）

- 在隔离 detached worktree（`81d7c11`：T1.4 已推 + `trirv-cxx` argv[0] 薄别名）空缓存执行全量：
  **308/0 PASS，1017.2s**（0 FAIL/XFAIL/XPASS/TIMEOUT/MISS；日志 `tmp/t5_cold_full.log`）；worktree 已移除。
- 并发证据：`selfhost_l3` 与 `selfhost_heap` 同秒启动、共享唯一 master key `f3fa125c…`；
  `selfhost_heap` 485.26s、`selfhost_l3` 508.05s（master `walls=485.39s`、`vm_wall=481.65s`），
  `w41_streaming_memory` 随后 0.18s、`w41d_phase_arena` 80.30s；master 固定点 `064dc0ce…`（1,284,919 B）、
  峰值 14,248,737 = 28.3466%、步数 60,252,405,964 与 S2.1 一致。
- 完整报告见 [`w53-t5-cold-cache-result.md`](w53-t5-cold-cache-result.md)；暖缓存全量 593.9s 不替代此冷缓存读数。
  T5 缺口关闭；SPLIT-CC / M4-1b `cc_host` / Tier 0–2 仍待后续实现。
