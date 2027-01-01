# G2 只读盘点：重套件重复度与共享自编译/宿侧 telemetry 接口设计

日期：2026-12-25｜范围：只读盘点 + 设计草案，不改源码、不提交。
依据：S0/S1.7 全量日志 `tmp/push-full-20261225-093158.log`（312/0，1576.1s）、`tests/selfhost_l3.py`、`tests/selfhost_heap.py`、`tests/w41_streaming_memory.py`、`tests/w41d_phase_arena.py`、`tests/cc_deep_heavy.py`、`tests/run_all_tests.py`、`vm/c/vm.c`、`cc/arena.c`。

## 1. 全量实测时间账

| 项 | 读数 |
|---|---:|
| 全量总墙钟（312 套） | **1576.1s** |
| 并行批（jobs=4，含 4 个 EXCLUSIVE 之外的 310 套） | **998.98s**（= 1576.1 − 577.12） |
| EXCLUSIVE 串行尾：`w41_streaming_memory` + `w41d_phase_arena` | **577.12s**（496.97 + 80.15） |
| 312 套单套时间之和 | **3738.4s** |
| 非 EXCLUSIVE 310 套时间之和 | **3161.3s**（/4 理论下限 790s；实测并行段 999s，差为负载不均/长尾） |
| 三套自编译套件单套时间之和 | **1596.85s**（L3 562.45 + heap 537.43 + streaming 496.97） |

采样确认：`selfhost_l3` 与 `selfhost_heap` **不是独占串行**，S1.7 中二者在 08:47 同时起跑、08:57 前后结束（并发）；`run_all_tests.py` 的 `EXCLUSIVE` 只含 `w41_streaming_memory.py` 与 `w41d_phase_arena.py`。上一版「三套独占串行合计 1575s」与实际时间账矛盾（三套之和已大于总墙钟）；正确口径为：**只有 streaming + w41d 共 577.12s 在串行尾，L3 与 heap 在并行批内**。

## 2. 各套输入/flag/产物/VM 调用逐项对照

宿主 VM：`vm/bin/trirv_vm` 为原生 C Mach-O arm64（2026-12-14 12:34 构建；`tests/run_all_tests.py` 的常规构建命令 `clang/gcc/cc -O2 -I <root> -o vm/bin/trirv_vm vm/c/vm.c -lm`；本次全量未触发重建）。`vm/c/vm.c` 默认执行引擎为 **computed goto**（`TRIRV_SWITCH` 未定义时启用 `goto *dispatch[in->op]`，行 2035–2117）；`TRIRV_LOADFAST/ARITHFAST/NOPRUN` 只在 `tmp/probe/trirv_vm_fast` 构建开启，重套件用 `vm/bin/trirv_vm`。Python VM（`vm.py`）仍被若干轻量 e2e/差分套件使用（如 `e2e.py`、`three_way.py`、`fuzz.py` 等），但四个重套件与自编译链全部是原生 `trirv_vm`。宿主 VM 已在 `v->brk_ptr`（行 2350 初始化；行 1678–1680 的 `SYS_brk` 处理）跟踪 guest `brk`，`heap_base` / `mmap_ptr` 为常量。

| 套件 | 全量耗时 | 独立 VM 自编译 cc/cc.c 次数 | stage/输入/命令 | 探针与断言 | 独立开关 |
|---|---:|---:|---|---|---|
| `selfhost_l3.py` | 562.45s | **1**（`build_self_guest`：stage1 → stage2） | `build_stage0` 用 `gcc -O2 -std=gnu11` 建宿主 `trirv_cc_stage0` + libc/musl/rt；宿主编译器把 `cc/cc.c` 编成 `self.trv`（stage1）；VM：`-m 75e9 stage1 -- cc/cc.c out.trv -l ... -I cpp/c/port -I cc` | stage2 与 stage1 逐字节一致（固定点）；stage1/stage2 电池各 29 项（小 VM 运行 + 3 个 probe）；拒绝负例；探针 oracle 23/0 | stage2 可 `TRV_L3_STAGE2=0` 关（默认开）；hermetic 默认关 |
| `selfhost_heap.py` | 537.43s | **1**（插桩 stage 编译原样 `cc/cc.c`） | 源码复制到 scratch，插入 3 句 `fprintf("%d")`（base/parsed/compiled）；`build_host_cc()` 把插桩源码编成 `stage1_heap.trv` + libs；VM：`-m 75e9 stage -- cc/cc.c out.trv -l ... -I cpp/c/port -I cc`；毒化默认开 | 从 stderr 读 3 行 `TRVHEAP`：base==VM heap_base、base≤parsed≤compiled、占用<容量、峰值<80%（14,296,383/28.441%）；输出 TRV2 头 | `ENFORCE_BUDGET` 固定 True；插桩在 scratch，不在仓库源码 |
| `w41_streaming_memory.py` | 496.97s | **1**（插桩+eager stage 编译原样 `cc/cc.c`） | 源码复制到 scratch，插入 base/lowered/compiled 三句 `TRVHEAP` **外加** `lex_more(-1)` 紧跟 `LEX.IPOS=0` 强制 eager（W5.1 默认 lazy）；`build_host_cc()` 编 stage + libs；VM 命令同上，毒化默认开 | 静态细块视图锚点（PG_SLOTS/LT_SLOTS=729 等）；从 stderr 读 TRVHEAP：growth=compiled−lowered ≤ 3^13=1,594,323；峰值 ≤ 45% 容量；负例/判定自证 | **eager 注入是独立口径**：为保 W4.1 判据 E 的原 eager 基线；默认路径 lazy 的峰值由 `selfhost_heap` 守；`--red` 不跑 VM |
| `w41d_phase_arena.py` | 80.15s | **0**（默认）；C2 选跑时 **2**（毒化关/开） | `build_host_cc()` + libs；对生成的 `pa_probe.c`（300 函数）VM 毒化关/开各编一次 + 3 个运行库对象 C1 各编两遍毒化关/开；**默认不编 `cc/cc.c`**；`TRV_PA_SELF_COMPILE=1` 才加 2 遍 `cc/cc.c` 自编译（S1.7 手跑 63.4e9/63.8e9 步，约 19 分钟） | A 结构 6 项（P_LABEL/P_WRITE_TEMP/排除对象/无新符号/毒化默认开）；B 行为 8 项（探针源毒化关/开、开销比≤1.25×、产物/运行退出码）；C1 9 项；C2 3 项 | C2 仅在 `TRV_PA_SELF_COMPILE=1`；默认门禁不含完整自编译毒化对比 |
| `cc_deep_heavy.py` | 261.93s | **0**（编译对象是 `chain1500.c`，不是 cc.c） | 宿主 `build_host_cc()` + libs；宿主把 `cc/cc.c` 编成 guest `stage1.trv`；VM `-m 40e9 stage1 -- chain1500.c out`；另 host 编对照 | host/guest 编译 chain1500 产物逐字节相同 + 非空 | 不同输入，**不应**并入 cc.c 自编译共享 master |
| `cpp strict oracle` | 126.77s | 0 | C++ 严格 oracle 4 分片（宿主/C++ 前端路径） | 与本讨论无关 | — |
| `hir_general_c` (W1.6) | 112.89s | 0 | 宿主 C 前端两轨编译 128 份（含 cc/*.c、cpp/c/*.c） | 非 VM 自编译 | — |

### 2.1 同源同旗标核对结论

三套 `L3 / heap / streaming` 的**被编译输入**均为同一份 `cc/cc.c`，VM 命令共同项：
`-m 75000000000`、`-- cc/cc.c out.trv`、`-I cpp/c/port -I cc`、`-l libc.trvo -l musl.trvo -l rt.trvo`、**默认毒化开**（均未传 `--no-arena-poison`）。
差异只在**stage 编译器的 scratch 源码变体**：
1. L3：未插桩，由 `gcc -O2 -std=gnu11` 独立构建宿主 stage0（未用 `build_host_cc` 缓存）；
2. heap：`build_host_cc()` 构建，源码 +3 处 `fprintf TRVHEAP(base/parsed/compiled)`；
3. streaming：`build_host_cc()` 构建，源码 +3 处 `fprintf TRVHEAP(base/lowered/compiled)` + `lex_more(-1)` eager 注入。

因此**不是同一 stage 的二进制度量**：插桩本身可能改变 stage 编译器源码体积/堆形状与输出步数；三套的读数是各自变体自编译的读数，不能直接互相当控制组。共享前必须先做「同源同旗标」对齐与同步验证（见 §4）。

## 3. 可合并与不可合并的断言（按用户 G2 补强）

| 断言 | 是否可来自同一共享 lazy master | 说明/风险 |
|---|---|---|
| L3 固定点 `stage2 ≡ stage1` 逐字节 | 可（但 stage 变体需校准） | 用未插桩 stage1 为参照；共享 master 的 stage 输出必须仍等于未插桩 stage1 字节；不得因为 guest 探针改写输出 |
| L3 stage1/stage2 电池 29/0×2 + oracle 23/0 | 可共用固定点产物，小 VM 检查保留 | 小规模运行，不是重复自编译；仍是同一断言粒度 |
| heap base/parsed/compiled + peak<80% + 14,296,383 读数 | **有条件** | 必须证明新 telemetry 方式读出的 `base/parsed/compiled/peak` 与现行插桩口径一致（至少绝对相等，或经用户批准的新基准）；不能静默改读数 |
| streaming 判据 E（growth ≤3^13，eager 锚定）+ peak≤45% + 静态锚点 | **默认不能与 lazy master 同一运行** | `eager` 注入改变词法时序/堆形状（W5.1 默认 lazy）；必须作为独立 eager 变体运行，或先经用户批准把判据 E 改锚到默认 lazy 路径并记录新基线；不可悄悄把 eager 注入删掉 |
| w41d phase arena 默认 A/B/C1 | 保持独立（可与共享 master 并行） | 编的是 `pa_probe.c` 和 3 个运行库，非 cc.c；毒化关/开对比必须独立运行 |
| w41d C2 两遍 cc.c 自编译 | 保持独立选跑，可复用共享 master 的毒化开/关数据？ | C2 需要毒化关+开两遍产物逐字节相同；共享 lazy master 只跑毒化开；毒化关可另跑或 master 支持双模式；不要把「默认门禁不跑 C2」偷换成默认覆盖 |
| `cc_deep_heavy` chain1500 | 保持独立 | 不同输入 |

## 4. 共享 master / 宿侧 telemetry 接口草图（只出设计，不改代码）

### 4.1 目标与原则

- 一次 **host 构建 stage1 + 一次 VM 自编译 `cc/cc.c`**，提供 L3 固定点、heap 峰值、streaming 峰值/相位（eager 变体单列）以及可复用的 stage/产物；
- 遥测采集在**宿主 VM 侧**（out-of-band dump）读取 `v->brk_ptr` / `SYS_brk` 事件，不在 guest 分配器路径插入 `fprintf`/`malloc`；不改变 guest 堆分配序列、不污染 `14,296,383` 读数、不破坏 `stage2≡stage1`；
- 缓存按内容寻址落 `tmp/`（规则：不放系统 `/tmp`）；断言粒度逐条迁移，不移除旧红锁。

### 4.2 宿侧 VM telemetry 接口

现有 `vm/c/vm.c` 已经：
- 初始化 `v->heap_base=1<<24; v->brk_ptr=v->heap_base; v->mmap_ptr=MEMSZ-(1<<16);`（2350）；
- 在 `SYS_brk`（1678–1680）区分 `a0==0`（查询）/有效范围（设置 `brk_ptr`）/其他（返回当前 `brk_ptr`）。

建议扩展（仅 native VM host 构建，默认关闭、零行为变化；guest 二进制/指令格式不变）：
```
vm/bin/trirv_vm --telemetry=<path> -m <steps> <stage.trv> -- <src> <out> -I ... -l ...
```
- `--telemetry` 由 host VM 解析（不传给 guest）；打开后 VM 在以下时刻写 JSONL/CSV 到 `<path>`：
  - 启动：`base = brk_ptr`、`heap_top = mmap_ptr - heap_base`；
  - 每次 `SYS_brk` 设置新 `brk_ptr` 时更新 `peak = max(peak, brk_ptr)`（只读 `v->brk_ptr`，零 guest 分配）；
  - 退出/halt 时：`final = brk_ptr`、`steps`、`halted`、`output_sha256`（可选）；
  - 相位标记：约定 `SYS_brk` 的 `a0` 为保留负哨兵（如 `-1=parsed`, `-2=lowered`）时，VM 不改 `brk_ptr`，仅记录 `{phase, brk_ptr, step}`；未开 telemetry 的 VM 仍走现有「其他值返回当前 brk_ptr」路径，guest 语义零变化。
- 相位哨兵在**scratch stage 源码**锚点处只需调用现有 `brk`（无 `fprintf`/无 stdio/无 malloc），比现有 3×`fprintf` 更接近零分配；若不希望任何 guest 源码插桩，则峰值/最终值可由宿主 `SYS_brk` 统计无插桩获得，但 `parsed/lowered` 两个相位边界在 TRV2 无符号/行表下无法由宿主定位——须接受相位哨兵或扩展 TRV2 调试元数据（后者单独 RFC）。**推荐先做相位哨兵 + 对照验证**。

### 4.3 共享模块与断言归属

```
tests/_selfhost_master.py (new, host-side only)
  key = sha256(cc/cc.c + unity deps + host cc binary + vm binary + libs + flags + variant)
  run_master(variant="lazy"|"eager"|"poison_off", markers=True) -> {
      stage1_path, stage1_sha, stage2_path, stage2_sha,
      steps, halted, exit,
      telemetry: {base, parsed, lowered, final, peak, brk_events?},
      elapsed
  }
```
- 默认 `variant="lazy"`：host `build_host_cc` 建未插桩 stage1（或带 2 个无分配 `brk(-1/-2)` 相位哨兵的 stage），先做字节对照：`stage2_sha == uninstrumented_stage1_sha`；
- `harness` 仍按原套件分别运行/打印 PASS，不合并断言名字；各套件从 `_selfhost_master` 取同一缓存结果：
  - `selfhost_l3.py`：固定点 + battery（小 VM）+ oracle；
  - `selfhost_heap.py`：telemetry `base/parsed/final(=compiled)/peak` + 原预算分类自证；
  - `w41_streaming_memory.py`：静态锚点 + `variant="eager"` 的 `lowered/compiled/peak`（若用户批准 E 改锚默认 lazy，则可共享 lazy 结果并把新阈值写进门禁）；
  - `w41d_phase_arena.py`：默认 A/B/C1 不变；C2 选跑仍在主门外。
- 校准门（上线前必跑）：同一天对照旧插桩口径与宿侧 telemetry：`base/parsed/lowered/compiled/peak` 与 `stage2` 字节必须一致（允许的差为 0；若只因哨兵源码变体产生差，先定位再决定是否作为新基准，必须用户批准）；`selfhost_std_lock`/账本堆读数同步。
- 缓存失效：源码/头文件/VM/host cc/libs/flag 任一变化重跑；所有临时物在仓库 `tmp/` 内；不引入 guest 额外固定 `char[]`。

### 4.4 墙钟估算（基于本次 312 套实测）

- 现状：非独占并行段 999s（310 套工作量 3161s /4 理论 790s）+ 独占串行尾 577s。
- **步骤 A（只共享 lazy master 给 L3+heap，streaming eager 保留独立独占）**：去掉 heap 的重复自编译 ~537s 工作量，并行段工作量 3161→2624s（理想 656s，按当前并行实际 999s 同比例约 830s），尾段仍 577s，总约 **1400–1450s**——收益有限（~100–170s）。
- **步骤 B（三套都进同一共享运行，需先解决 eager 口径）**：若保持 E 为 eager，则必须额外跑 eager（不能真正一次运行）；若用户批准把 E 重锚默认 lazy 或明确 lazy/eager 双断言分列，则总工作量 3738→2704s、非独占 2127s（按比例并行约 670s）+ 尾段仅 `w41d` 80s ≈ **750–850s**（保守口径 **800–900s**，与报告估计一致）。**结论：800–900s 的前提是 streaming 判据 E 与 lazy master 合并的方案获批；否则仅共享 L3+heap 只能到 ~1400s。**
- 注意新增宿侧 telemetry/标记的额外耗时未实测；上面为工作量模型，不作为完成声明。

## 5. 需要用户裁决的两点

1. streaming 判据 E 的 eager 锚定：是保留独立 eager 变体（全量只能到 ~1400s）还是批准改锚到默认 lazy 路径（可共享一次运行、目标 800–900s；属于断言口径变更，需登记旧/新阈值与理由）？
2. 宿侧 telemetry 的相位哨兵（scratch stage 源码插入 `brk(-1/-2)` 无分配调用）是否接受作为「零 guest 分配」实现；若要求绝对零源码改动，则相位 `parsed/lowered` 需另立 TRV2 调试元数据 RFC，短期只能共享 peak/final 断言。
